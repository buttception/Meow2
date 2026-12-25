/// @file
/// @brief NavigationScene (NavigationScene.h).

#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Core/Profiling/Profile.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Math/Transform.h>
#include <Meow2/Navigation/NavCrowd.h>
#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Navigation/NavigationScene.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsWorld.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <utility>

namespace Meow2::Navigation
{
namespace
{
/// @brief How many errors errors() keeps.
constexpr std::size_t c_maxErrors = 100;
/// @brief Seconds between looks for changes in the level.
constexpr float c_checkInterval = 1.0F / 6.0F;
/// @brief A moving body within this of where it was, metres, hasn't moved: bodies settle for a while.
constexpr float c_restTolerance = 0.02F;
/// @brief The same place, for moveTo(), metres.
constexpr float c_sameTarget = 0.1F;
/// @brief A followed entity must move this far before its follower looks for a new way, metres.
constexpr float c_followStep = 0.25F;
/// @brief How long a failed order answers Failed before the same one is tried again, seconds.
constexpr float c_retryAfter = 1.0F;
/// @brief Not getting on for this long near the target counts as there (others stand on it), seconds.
constexpr float c_crowdedAfter = 1.0F;
/// @brief Not getting on for this long anywhere else is being stuck, seconds.
constexpr float c_stuckAfter = 5.0F;

/// @brief One collider's part of the level. Plain data.
struct Obstacle
{
    std::uint64_t fingerprint = 0;  ///< navFingerprint() when last looked at.
    Math::Mat4 world{};             ///< Its matrix then.
    bool walkable = true;           ///< NavRole::walkable of its pieces.
    bool placed = false;            ///< Whether its pieces are in the level; not while it moves.
    std::vector<NavPiece> pieces{}; ///< Moved into the level's list while a mesh is built from it, and back.
};

/// @brief One NavAgent at work. Plain data.
struct Agent
{
    entt::entity entity = entt::null;
    std::optional<std::uint32_t> member{}; ///< In the crowd; nothing while it isn't near the mesh.
    std::optional<float> lift{};           ///< How high its origin is above the mesh, metres; from its first place.
    bool crossing = false;                 ///< On a NavLink.
    float arcHeight = 0.0F;                ///< That NavLink's, which may be destroyed before it's across.
    std::optional<Math::Vec3> goal{};      ///< Where to, on the mesh's side.
    bool ordered = false;                  ///< By moveTo(), rather than NavAgent::target.
    NavMoveStatus status = NavMoveStatus::Idle;
    float sinceDone = 0.0F; ///< Seconds since it arrived or failed.
    float still = 0.0F;     ///< Seconds without getting on.
    Math::Vec3 stillAt{};   ///< Where it was when it last got on.
    bool pushing = false;   ///< It was given a velocity, to be stopped.
};

bool nearlySame(const Math::Mat4& a, const Math::Mat4& b)
{
    for (int row = 0; row < 4; ++row)
    {
        for (int column = 0; column < 4; ++column)
        {
            if (std::abs(a.m[row][column] - b.m[row][column]) > c_restTolerance)
            {
                return false;
            }
        }
    }
    return true;
}

float flatDistance(const Math::Vec3& a, const Math::Vec3& b)
{
    return std::hypot(a.x - b.x, a.z - b.z);
}

float distance(const Math::Vec3& a, const Math::Vec3& b)
{
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}

bool sameEnds(const NavConnection& a, const NavConnection& b)
{
    return distance(a.start, b.start) < 1e-3F && distance(a.end, b.end) < 1e-3F && a.radius == b.radius &&
           a.bidirectional == b.bidirectional;
}
} // namespace

/// @brief The mesh, what it was made from, and the agents.
struct NavigationScene::Impl
{
    explicit Impl(NavigationSceneDeps sceneDeps)
        : deps(std::move(sceneDeps))
    {
    }

    NavigationSceneDeps deps;
    bool flat = false;                      ///< The scene was 2D at the last look.
    std::map<EntityId, Obstacle> obstacles; ///< In ID order, so the same level always gives the same mesh.
    NavPiece ground;                        ///< A 2D scene's.
    std::vector<NavConnection> connections;
    std::vector<entt::entity> linkEntities; ///< Whose they are, by index.
    std::unique_ptr<NavMesh> mesh;
    std::unique_ptr<NavCrowd> crowd; ///< Declared after the mesh it walks on, so destroyed before it.
    std::uint32_t crowdGeneration = 0;
    std::uint32_t crowdSize = 0;
    float crowdRadius = 0.0F;
    std::map<EntityId, Agent> agents;
    NavBakeState baked = NavBakeState::None;
    std::uint64_t bakedHash = 0;  ///< The baked file's sourceHash().
    AssetId bakedId;              ///< Which file `bakedHash` is from.
    std::optional<Error> failure; ///< Why the last build() made no mesh.
    bool tried = false;           ///< Whether there was one.
    float sinceCheck = 0.0F;
    Math::Random random{0x4E41564DU};
    std::set<std::string> said;
    std::vector<std::string> errors;

    /// @brief Logs a problem and keeps it, once.
    void report(std::string line)
    {
        if (!said.insert(line).second)
        {
            return;
        }
        MEOW2_LOG_ERROR(deps.log, "{}", line);
        if (errors.size() == c_maxErrors)
        {
            errors.erase(errors.begin());
        }
        errors.push_back(std::move(line));
    }

    [[nodiscard]] std::string nameOf(entt::entity entity) const
    {
        const auto* name = deps.scene.registry().try_get<Scene::NameComponent>(entity);
        return name != nullptr && !name->name.empty() ? std::format("\"{}\"", name->name)
                                                      : std::format("entity {}", entt::to_integral(entity));
    }

    [[nodiscard]] Math::Vec3 toNav(const Math::Vec3& point) const
    {
        return flat ? planeToNav(point) : point;
    }

    [[nodiscard]] Math::Vec3 fromNav(const Math::Vec3& point, float z = 0.0F) const
    {
        return flat ? navToPlane(point, z) : point;
    }

    [[nodiscard]] NavMeshSettings meshSettings() const
    {
        const NavMeshSettings settings = navigationSettings(deps.scene).mesh;
        return flat ? flatSettings(settings) : settings;
    }

    /// @brief The entities with a component, in ID order.
    template <typename T>
    [[nodiscard]] std::map<EntityId, entt::entity> sorted() const
    {
        std::map<EntityId, entt::entity> result;
        const auto& registry = deps.scene.registry();
        for (const entt::entity entity : registry.view<const T>())
        {
            if (const auto* id = registry.try_get<Scene::IdComponent>(entity))
            {
                result.emplace(id->id, entity);
            }
        }
        return result;
    }

    /// @brief Brings the obstacles, the connections and the ground up to date with the scene.
    /// @param atOnce  Moving colliders count where they are.
    /// @param changed Where something changed, before and after.
    void gather(bool atOnce, std::vector<Math::Aabb>& changed)
    {
        MEOW2_PROFILE_ZONE_NAMED("Navigation gather");
        const auto& registry = deps.scene.registry();
        const std::map<EntityId, entt::entity> colliders =
            flat ? sorted<Physics2D::Collider2D>() : sorted<Physics::Collider>();
        const float cellSize = meshSettings().cellSize;
        const auto takeOut = [&changed](Obstacle& obstacle)
        {
            for (const NavPiece& piece : obstacle.pieces)
            {
                changed.push_back(piece.bounds);
            }
            obstacle.pieces.clear();
            obstacle.placed = false;
        };
        for (auto at = obstacles.begin(); at != obstacles.end();)
        {
            const auto found = colliders.find(at->first);
            if (found != colliders.end() && navRoleOf(deps.scene, found->second).blocks)
            {
                ++at;
                continue;
            }
            takeOut(at->second);
            at = obstacles.erase(at);
        }
        for (const auto& [id, entity] : colliders)
        {
            const NavRole role = navRoleOf(deps.scene, entity);
            const auto* world = registry.try_get<Scene::WorldTransform>(entity);
            if (!role.blocks || world == nullptr)
            {
                continue;
            }
            const std::uint64_t fingerprint = navFingerprint(deps.scene, entity, deps.source);
            const auto [found, added] = obstacles.try_emplace(id);
            Obstacle& obstacle = found->second;
            // Bodies settle by tiny steps: those don't count, so its shape stays as it was.
            const bool same = !added && obstacle.walkable == role.walkable &&
                              (obstacle.fingerprint == fingerprint ||
                               (role.moving && obstacle.placed && nearlySame(obstacle.world, world->matrix)));
            if (same && obstacle.placed)
            {
                continue;
            }
            const bool rested = obstacle.fingerprint == fingerprint ||
                                (role.moving && !added && nearlySame(obstacle.world, world->matrix));
            takeOut(obstacle);
            obstacle.fingerprint = fingerprint;
            obstacle.world = world->matrix;
            obstacle.walkable = role.walkable;
            if (added || atOnce || rested)
            {
                obstacle.pieces = navPieces(deps.scene, entity, role.walkable, cellSize, deps.source);
                obstacle.placed = true;
                for (const NavPiece& piece : obstacle.pieces)
                {
                    changed.push_back(piece.bounds);
                }
            }
        }
        gatherLinks(changed);
        if (flat)
        {
            std::vector<NavPiece> walls;
            for (const auto& [id, obstacle] : obstacles)
            {
                for (const NavPiece& piece : obstacle.pieces)
                {
                    walls.push_back({.bounds = piece.bounds});
                }
            }
            NavPiece next = flatGround(walls, connections, navigationSettings(deps.scene).flatMargin);
            if (next.hash != ground.hash)
            {
                changed.push_back(ground.bounds);
                changed.push_back(next.bounds);
                ground = std::move(next);
            }
        }
    }

    /// @brief The connections of the scene's NavLinks.
    void gatherLinks(std::vector<Math::Aabb>& changed)
    {
        const auto& registry = deps.scene.registry();
        std::vector<NavConnection> next;
        linkEntities.clear();
        for (const auto& [id, entity] : sorted<NavLink>())
        {
            const auto* world = registry.try_get<Scene::WorldTransform>(entity);
            if (world == nullptr)
            {
                continue;
            }
            const NavLink& link = registry.get<NavLink>(entity);
            Math::Vec3 end;
            DirectX::XMStoreFloat3(&end, DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&link.end),
                                                                          DirectX::XMLoadFloat4x4(&world->matrix)));
            next.push_back({.start = toNav({world->matrix._41, world->matrix._42, world->matrix._43}),
                            .end = toNav(end),
                            .radius = link.radius,
                            .bidirectional = link.bidirectional,
                            .enabled = link.enabled});
            linkEntities.push_back(entity);
        }
        const auto touch = [&changed](const NavConnection& connection)
        {
            changed.push_back({.center = connection.start, .extents = {0.0F, 0.0F, 0.0F}});
        };
        for (std::size_t i = 0; i < std::max(next.size(), connections.size()); ++i)
        {
            const bool was = i < connections.size();
            const bool is = i < next.size();
            if (was && is && sameEnds(connections[i], next[i]))
            {
                continue;
            }
            if (was)
            {
                touch(connections[i]);
            }
            if (is)
            {
                touch(next[i]);
            }
        }
        connections = std::move(next);
    }

    /// @brief Calls a function with the whole level in one list, without copying its triangles.
    template <typename F>
    auto withLevel(F&& use)
    {
        std::vector<NavPiece> level;
        if (flat)
        {
            level.push_back(std::move(ground));
        }
        for (auto& [id, obstacle] : obstacles)
        {
            std::ranges::move(obstacle.pieces, std::back_inserter(level));
        }
        auto result = use(std::span<const NavPiece>{level});
        std::size_t at = 0;
        if (flat)
        {
            ground = std::move(level[at++]);
        }
        for (auto& [id, obstacle] : obstacles)
        {
            for (NavPiece& piece : obstacle.pieces)
            {
                piece = std::move(level[at++]);
            }
        }
        return result;
    }

    /// @brief Reads the scene's baked file when it isn't the one already read.
    /// @return The mesh in it, when it was read now.
    std::unique_ptr<NavMesh> readBaked()
    {
        const AssetId id = navigationSettings(deps.scene).baked;
        if (!id.isValid() || !deps.readBaked)
        {
            bakedId = {};
            baked = NavBakeState::None;
            return nullptr;
        }
        if (id == bakedId)
        {
            return nullptr;
        }
        bakedId = id;
        const Result<std::vector<std::byte>> bytes = deps.readBaked(id);
        Result<std::unique_ptr<NavMesh>> loaded =
            bytes ? NavMesh::load(*bytes) : Result<std::unique_ptr<NavMesh>>{Unexpected<Error>{bytes.error()}};
        if (!loaded)
        {
            baked = NavBakeState::Unusable;
            MEOW2_LOG_WARN(deps.log, "navigation: the baked mesh can't be used: {}", loaded.error().message);
            return nullptr;
        }
        bakedHash = (*loaded)->sourceHash();
        baked = NavBakeState::Outdated; // until compared
        return std::move(*loaded);
    }

    /// @brief Compares the baked file with the mesh.
    void compareBaked()
    {
        if (mesh != nullptr && (baked == NavBakeState::Current || baked == NavBakeState::Outdated))
        {
            baked = mesh->sourceHash() == bakedHash ? NavBakeState::Current : NavBakeState::Outdated;
        }
    }

    Result<void> build(bool useBaked)
    {
        const Memory::MemTagScope tag{Memory::MemTag::Navigation};
        tried = true;
        failure.reset();
        deps.transforms.update();
        flat = Scene::is2D(deps.scene);
        obstacles.clear();
        connections.clear();
        ground = {};
        dropCrowd();
        mesh.reset();
        std::vector<Math::Aabb> changed;
        gather(true, changed);
        bakedId = {};
        std::unique_ptr<NavMesh> fromFile = readBaked();
        const NavMeshSettings settings = meshSettings();
        if (fromFile != nullptr && useBaked &&
            withLevel([&](std::span<const NavPiece> level) { return navSourceHash(settings, level, connections); }) ==
                bakedHash)
        {
            mesh = std::move(fromFile);
            // Doors may be closed that were open when it was baked: that isn't part of the hash.
            applyEnabled();
            baked = NavBakeState::Current;
            return {};
        }
        Result<std::unique_ptr<NavMesh>> built = withLevel(
            [&](std::span<const NavPiece> level) { return NavMesh::build(settings, level, connections, deps.jobs); });
        if (!built)
        {
            report(std::format("navigation: {}", built.error().message));
            failure = built.error();
            return Unexpected<Error>{built.error()};
        }
        mesh = std::move(*built);
        compareBaked();
        if (useBaked && baked == NavBakeState::Outdated)
        {
            MEOW2_LOG_INFO(deps.log, "navigation: the baked mesh is out of date, so a new one was built");
        }
        return {};
    }

    std::uint32_t refresh(bool atOnce)
    {
        const Memory::MemTagScope tag{Memory::MemTag::Navigation};
        if (mesh == nullptr || flat != Scene::is2D(deps.scene) || mesh->settings() != meshSettings())
        {
            return build(false) ? mesh->tileCount() : 0;
        }
        deps.transforms.update();
        std::vector<Math::Aabb> changed;
        gather(atOnce, changed);
        std::uint32_t built = 0;
        if (!changed.empty())
        {
            const Result<std::uint32_t> rebuilt = withLevel(
                [&](std::span<const NavPiece> level) { return mesh->rebuild(level, connections, changed, deps.jobs); });
            if (rebuilt)
            {
                built = *rebuilt;
            }
            else
            {
                report(std::format("navigation: {}", rebuilt.error().message));
            }
        }
        applyEnabled();
        static_cast<void>(readBaked());
        compareBaked();
        return built;
    }

    /// @brief Opens and closes the links' connections as their components say.
    void applyEnabled()
    {
        const auto& registry = deps.scene.registry();
        for (std::uint32_t i = 0; i < linkEntities.size(); ++i)
        {
            if (const auto* link =
                    registry.valid(linkEntities[i]) ? registry.try_get<NavLink>(linkEntities[i]) : nullptr)
            {
                mesh->setConnectionEnabled(i, link->enabled);
            }
        }
    }

    // ---- Agents ----------------------------------------------------------------------------------------------------

    void dropCrowd()
    {
        crowd.reset();
        crowdSize = 0;
        for (auto& [id, agent] : agents)
        {
            agent.member.reset();
        }
    }

    [[nodiscard]] Agent* agentOf(entt::entity entity)
    {
        const auto* id =
            deps.scene.contains(entity) ? deps.scene.registry().try_get<Scene::IdComponent>(entity) : nullptr;
        const auto found = id != nullptr ? agents.find(id->id) : agents.end();
        return found != agents.end() ? &found->second : nullptr;
    }

    [[nodiscard]] std::optional<Math::Transform> worldOf(entt::entity entity) const
    {
        const auto& registry = deps.scene.registry();
        const auto* world = registry.valid(entity) ? registry.try_get<Scene::WorldTransform>(entity) : nullptr;
        return world != nullptr ? Math::fromMatrix(DirectX::XMLoadFloat4x4(&world->matrix)) : std::nullopt;
    }

    static NavCrowdAgentDesc descOf(const NavAgent& agent, const NavMeshSettings& settings)
    {
        return {.radius = std::max(agent.radius, 0.05F),
                .height = settings.agentHeight,
                .speed = std::max(agent.speed, 0.0F),
                .acceleration = std::max(agent.acceleration, 0.1F),
                .avoid = agent.avoid};
    }

    /// @brief Picks up new NavAgents and drops those that are gone.
    void findAgents()
    {
        const std::map<EntityId, entt::entity> entities = sorted<NavAgent>();
        for (auto at = agents.begin(); at != agents.end();)
        {
            const auto found = entities.find(at->first);
            if (found != entities.end())
            {
                at->second.entity = found->second;
                ++at;
                continue;
            }
            if (at->second.member)
            {
                crowd->remove(*at->second.member);
            }
            at = agents.erase(at);
        }
        float radius = 0.05F;
        for (const auto& [id, entity] : entities)
        {
            agents[id].entity = entity;
            radius = std::max(radius, deps.scene.registry().get<NavAgent>(entity).radius);
        }
        if (agents.empty() || mesh == nullptr)
        {
            return;
        }
        // The crowd has a fixed size, and holds on to the mesh's insides: made again when either changes.
        const auto count = static_cast<std::uint32_t>(agents.size());
        if (crowd == nullptr || crowdGeneration != mesh->generation() || count > crowdSize || radius > crowdRadius)
        {
            dropCrowd();
            const std::uint32_t size = std::max(count + count / 2, 16U);
            Result<std::unique_ptr<NavCrowd>> made = NavCrowd::create(*mesh, size, radius);
            if (!made)
            {
                report(std::format("navigation: {}", made.error().message));
                return;
            }
            crowd = std::move(*made);
            crowdGeneration = mesh->generation();
            crowdSize = size;
            crowdRadius = radius;
        }
        for (auto& [id, agent] : agents)
        {
            if (!agent.member)
            {
                place(agent);
            }
        }
    }

    /// @brief Puts an agent into the crowd where its entity stands.
    void place(Agent& agent)
    {
        const std::optional<Math::Transform> world = worldOf(agent.entity);
        if (!world)
        {
            return;
        }
        Math::Vec3 position = toNav(world->position);
        position.y -= agent.lift.value_or(0.0F);
        const std::optional<Math::Vec3> point = mesh->nearestPoint(position);
        if (!point)
        {
            return;
        }
        agent.member = crowd->add(*point, descOf(deps.scene.registry().get<NavAgent>(agent.entity), mesh->settings()));
        if (!agent.lift)
        {
            agent.lift = flat ? 0.0F : position.y - point->y;
        }
        agent.stillAt = *point;
        agent.still = 0.0F;
        if (agent.member && agent.goal && agent.status == NavMoveStatus::Moving)
        {
            head(agent, *agent.goal);
        }
    }

    /// @brief Sends an agent to a place on the mesh's side.
    void head(Agent& agent, const Math::Vec3& goal)
    {
        agent.goal = goal;
        agent.still = 0.0F;
        agent.sinceDone = 0.0F;
        if (!agent.member)
        {
            report(std::format("navigation: {} isn't standing on the navigation mesh", nameOf(agent.entity)));
            agent.status = NavMoveStatus::Failed;
            return;
        }
        agent.stillAt = crowd->agent(*agent.member).position;
        agent.status = crowd->setTarget(*agent.member, goal) ? NavMoveStatus::Moving : NavMoveStatus::Failed;
        if (agent.status == NavMoveStatus::Failed)
        {
            crowd->clearTarget(*agent.member);
        }
    }

    /// @brief Ends an agent's walk.
    void finish(Agent& agent, NavMoveStatus status)
    {
        agent.status = status;
        agent.sinceDone = 0.0F;
        if (agent.member)
        {
            crowd->clearTarget(*agent.member);
        }
    }

    /// @brief An agent with a target entity goes after it.
    void follow(Agent& agent, const NavAgent& component, float seconds)
    {
        agent.sinceDone += seconds;
        if (agent.ordered)
        {
            return;
        }
        const std::optional<Math::Transform> target = worldOf(component.target);
        if (!target)
        {
            if (agent.goal)
            {
                finish(agent, NavMoveStatus::Idle);
                agent.goal.reset();
            }
            return;
        }
        const Math::Vec3 goal = toNav(target->position);
        if (!agent.goal || distance(*agent.goal, goal) > c_followStep ||
            (agent.status == NavMoveStatus::Failed && agent.sinceDone > c_retryAfter))
        {
            head(agent, goal);
        }
    }

    /// @brief Decides whether an agent is there, or stuck.
    void judge(Agent& agent, const NavAgent& component, const NavCrowdAgent& state, float seconds)
    {
        if (agent.status != NavMoveStatus::Moving || state.connection >= 0)
        {
            agent.still = 0.0F;
            return;
        }
        // The crowd slows down before the end and never quite reaches it.
        const float enough = std::max(component.stoppingDistance, 0.05F);
        if (!state.searching && state.remaining <= enough)
        {
            finish(agent, state.unreachable ? NavMoveStatus::Failed : NavMoveStatus::Arrived);
            return;
        }
        agent.still += seconds;
        if (distance(state.position, agent.stillAt) > 0.1F)
        {
            agent.stillAt = state.position;
            agent.still = 0.0F;
        }
        if (state.unreachable && agent.still > c_crowdedAfter)
        {
            finish(agent, NavMoveStatus::Failed);
        }
        else if (agent.still > c_crowdedAfter && state.remaining <= enough + component.radius * 4.0F)
        {
            finish(agent, NavMoveStatus::Arrived);
        }
        else if (agent.still > c_stuckAfter)
        {
            finish(agent, NavMoveStatus::Failed);
        }
    }

    /// @brief Moves an agent's entity by its transform, its rotation given in the world.
    void moveEntity(entt::entity entity, const Math::Vec3& position, const Math::Quat& rotation)
    {
        auto& registry = deps.scene.registry();
        const auto* local = registry.try_get<Scene::LocalTransform>(entity);
        const std::optional<Math::Transform> world = worldOf(entity);
        if (local == nullptr || !world)
        {
            return;
        }
        Math::Transform next{.position = position, .rotation = rotation, .scale = world->scale};
        if (const auto* parent = registry.try_get<Scene::Parent>(entity))
        {
            if (const auto* parentWorld = registry.try_get<Scene::WorldTransform>(parent->entity))
            {
                // Row vectors: world = local × parentWorld, so local = world × parentWorld⁻¹.
                const DirectX::XMMATRIX inverse =
                    DirectX::XMMatrixInverse(nullptr, DirectX::XMLoadFloat4x4(&parentWorld->matrix));
                next = Math::fromMatrix(DirectX::XMMatrixMultiply(Math::toMatrix(next), inverse)).value_or(next);
            }
        }
        next.scale = local->value.scale;
        deps.transforms.setLocal(entity, next);
    }

    /// @brief A rotation turned about the vertical towards a direction, as far as the agent can turn in a step.
    static Math::Quat turned(const Math::Quat& rotation, const Math::Vec3& velocity, float degreesPerSecond,
                             float seconds)
    {
        if (degreesPerSecond <= 0.0F || std::hypot(velocity.x, velocity.z) < 0.1F)
        {
            return rotation;
        }
        const Math::Vec3 forward = Math::rotate(rotation, {0.0F, 0.0F, 1.0F});
        const float most = Math::toRadians(degreesPerSecond) * seconds;
        const float turn = std::remainder(std::atan2(velocity.x, velocity.z) - std::atan2(forward.x, forward.z),
                                          2.0F * std::numbers::pi_v<float>);
        return Math::normalize(
            Math::combine(rotation, Math::fromAxisAngle({0.0F, 1.0F, 0.0F}, std::clamp(turn, -most, most))));
    }

    /// @brief Moves an agent's entity as the crowd says, by whatever moves it.
    void apply(Agent& agent, const NavAgent& component, const NavCrowdAgent& state, float seconds)
    {
        const std::optional<Math::Transform> world = worldOf(agent.entity);
        const bool crossing = state.connection >= 0;
        if (crossing && !agent.crossing)
        {
            const auto link = static_cast<std::size_t>(state.connection);
            const auto* jump = link < linkEntities.size() && deps.scene.registry().valid(linkEntities[link])
                                   ? deps.scene.registry().try_get<NavLink>(linkEntities[link])
                                   : nullptr;
            agent.arcHeight = jump != nullptr ? jump->arcHeight : 0.0F;
        }
        agent.crossing = crossing;
        const bool walking = agent.status == NavMoveStatus::Moving || crossing;
        if (!world || (!walking && !agent.pushing))
        {
            return; // standing: others (scripts, physics) may move it
        }
        agent.pushing = walking;
        const Math::Vec3 velocity = walking ? state.velocity : Math::Vec3{};
        Math::Vec3 position = fromNav(state.position, world->position.z);
        if (!flat)
        {
            position.y += agent.lift.value_or(0.0F);
            if (crossing)
            {
                position.y += agent.arcHeight * 4.0F * state.progress * (1.0F - state.progress);
            }
        }
        const Math::Quat rotation =
            flat ? world->rotation : turned(world->rotation, velocity, component.turnSpeed, seconds);
        if (flat)
        {
            applyFlat(agent, state, position, velocity, *world);
            return;
        }
        if (deps.physics != nullptr && deps.physics->characterOf(agent.entity))
        {
            // Over a link its transform is set, which places the character there.
            deps.physics->setCharacterVelocity(agent.entity, crossing ? Math::Vec3{} : velocity);
            moveEntity(agent.entity, crossing ? position : world->position, rotation);
            return;
        }
        const auto* body = deps.scene.registry().try_get<Physics::RigidBody>(agent.entity);
        const std::optional<Physics::BodyId> id = deps.physics != nullptr && deps.world != nullptr && body != nullptr &&
                                                          body->motion == Physics::MotionType::Dynamic
                                                      ? deps.physics->bodyOf(agent.entity)
                                                      : std::nullopt;
        if (id)
        {
            if (state.connection >= 0)
            {
                deps.world->setTransform(*id, position, world->rotation);
                deps.world->setLinearVelocity(*id, {});
                return;
            }
            deps.world->setLinearVelocity(*id, {velocity.x, deps.world->linearVelocity(*id).y, velocity.z});
            if (!walking)
            {
                deps.world->setAngularVelocity(*id, {}); // a ball would roll on
            }
            return;
        }
        if (walking)
        {
            moveEntity(agent.entity, position, rotation);
        }
    }

    /// @brief apply() in a 2D scene.
    void applyFlat(const Agent& agent, const NavCrowdAgent& state, const Math::Vec3& position,
                   const Math::Vec3& velocity, const Math::Transform& world)
    {
        const auto* body = deps.scene.registry().try_get<Physics2D::RigidBody2D>(agent.entity);
        const std::optional<Physics2D::BodyId> id = deps.physics2D != nullptr && deps.world2D != nullptr &&
                                                            body != nullptr &&
                                                            body->motion == Physics2D::MotionType::Dynamic
                                                        ? deps.physics2D->bodyOf(agent.entity)
                                                        : std::nullopt;
        if (id)
        {
            if (state.connection >= 0)
            {
                deps.world2D->setTransform(*id, {position.x, position.y}, Math::toEuler(world.rotation).z);
            }
            deps.world2D->setLinearVelocity(*id,
                                            state.connection >= 0 ? Math::Vec2{} : Math::Vec2{velocity.x, velocity.z});
            return;
        }
        if (agent.pushing)
        {
            moveEntity(agent.entity, position, world.rotation);
        }
    }

    void stepAgents(float seconds)
    {
        const auto& registry = deps.scene.registry();
        const NavMeshSettings& settings = mesh->settings();
        for (auto& [id, agent] : agents)
        {
            const NavAgent& component = registry.get<NavAgent>(agent.entity);
            if (agent.member)
            {
                crowd->setDesc(*agent.member, descOf(component, settings));
                if (const std::optional<Math::Transform> world = worldOf(agent.entity))
                {
                    Math::Vec3 position = toNav(world->position);
                    position.y -= agent.lift.value_or(0.0F);
                    crowd->setPosition(*agent.member, position);
                }
            }
            follow(agent, component, seconds);
        }
        crowd->step(seconds);
        for (auto& [id, agent] : agents)
        {
            if (!agent.member)
            {
                continue;
            }
            const NavAgent& component = registry.get<NavAgent>(agent.entity);
            const NavCrowdAgent state = crowd->agent(*agent.member);
            judge(agent, component, state, seconds);
            apply(agent, component, state, seconds);
        }
    }
};

NavigationScene::NavigationScene(NavigationSceneDeps deps)
    : m_impl(std::make_unique<Impl>(std::move(deps)))
{
}

NavigationScene::~NavigationScene() = default;

Result<void> NavigationScene::build(bool useBaked)
{
    return m_impl->build(useBaked);
}

Result<void> NavigationScene::prepare()
{
    if (!m_impl->tried)
    {
        return m_impl->build(true);
    }
    return m_impl->failure ? Result<void>{Unexpected<Error>{*m_impl->failure}} : Result<void>{};
}

std::uint32_t NavigationScene::refresh(bool atOnce)
{
    return m_impl->refresh(atOnce);
}

void NavigationScene::fixedUpdate(float seconds)
{
    MEOW2_PROFILE_ZONE_NAMED("Navigation");
    Impl& impl = *m_impl;
    if (!impl.tried && !std::as_const(impl.deps.scene).registry().view<const NavAgent>().empty())
    {
        static_cast<void>(impl.build(true)); // reported
    }
    if (impl.mesh == nullptr)
    {
        return;
    }
    const Memory::MemTagScope tag{Memory::MemTag::Navigation};
    impl.deps.transforms.update(); // scripts have moved things since the last step
    impl.sinceCheck += seconds;
    if (impl.sinceCheck >= c_checkInterval)
    {
        impl.sinceCheck = 0.0F;
        impl.refresh(false);
        if (impl.mesh == nullptr)
        {
            return;
        }
    }
    else
    {
        impl.applyEnabled();
    }
    impl.findAgents();
    if (impl.crowd != nullptr && !impl.agents.empty())
    {
        impl.stepAgents(seconds);
        impl.deps.transforms.update();
    }
}

const NavMesh* NavigationScene::mesh() const
{
    return m_impl->mesh.get();
}

NavBakeState NavigationScene::bakeState() const
{
    return m_impl->baked;
}

NavMeshShape NavigationScene::shape() const
{
    NavMeshShape shape = m_impl->mesh != nullptr ? m_impl->mesh->shape() : NavMeshShape{};
    if (m_impl->flat)
    {
        for (std::vector<Math::Vec3>* points : {&shape.triangles, &shape.outline})
        {
            for (Math::Vec3& point : *points)
            {
                point = navToPlane(point);
            }
        }
    }
    return shape;
}

std::vector<NavLinkShape> NavigationScene::links() const
{
    std::vector<NavLinkShape> shapes;
    const auto& registry = m_impl->deps.scene.registry();
    for (std::uint32_t i = 0; m_impl->mesh != nullptr && i < m_impl->linkEntities.size(); ++i)
    {
        const entt::entity entity = m_impl->linkEntities[i];
        const NavLink* link = registry.valid(entity) ? registry.try_get<NavLink>(entity) : nullptr;
        if (link == nullptr)
        {
            continue;
        }
        const NavConnection& connection = m_impl->connections[i];
        shapes.push_back({.entity = entity,
                          .start = m_impl->fromNav(connection.start),
                          .end = m_impl->fromNav(connection.end),
                          .arcHeight = link->arcHeight,
                          .bidirectional = link->bidirectional,
                          .enabled = link->enabled,
                          .attached = m_impl->mesh->connectionAttached(i)});
    }
    return shapes;
}

Result<NavMoveStatus> NavigationScene::moveTo(entt::entity entity, const Math::Vec3& target)
{
    Impl& impl = *m_impl;
    if (!impl.deps.scene.contains(entity) || !impl.deps.scene.registry().all_of<NavAgent>(entity))
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{} has no NavAgent component",
                                impl.deps.scene.contains(entity) ? impl.nameOf(entity) : "the entity"));
    }
    if (impl.mesh == nullptr)
    {
        return fail(ErrorCode::NotFound, "the scene has no navigation mesh");
    }
    Agent* agent = impl.agentOf(entity);
    if (agent == nullptr || !agent->member)
    {
        impl.deps.transforms.update();
        impl.findAgents();
        agent = impl.agentOf(entity);
    }
    if (agent == nullptr)
    {
        return NavMoveStatus::Failed;
    }
    const Math::Vec3 goal = impl.toNav(target);
    const NavAgent& component = impl.deps.scene.registry().get<NavAgent>(entity);
    if (agent->ordered && agent->goal && distance(*agent->goal, goal) <= c_sameTarget)
    {
        const bool there = agent->status == NavMoveStatus::Arrived && agent->member &&
                           flatDistance(impl.crowd->agent(*agent->member).position, goal) <=
                               std::max(component.stoppingDistance, 0.05F) + component.radius * 4.0F + 0.5F;
        const bool justFailed = agent->status == NavMoveStatus::Failed && agent->sinceDone < c_retryAfter;
        if (agent->status == NavMoveStatus::Moving || there || justFailed)
        {
            return agent->status;
        }
    }
    agent->ordered = true;
    impl.head(*agent, goal);
    return agent->status;
}

void NavigationScene::stopMoving(entt::entity entity)
{
    if (Agent* agent = m_impl->agentOf(entity))
    {
        m_impl->finish(*agent, NavMoveStatus::Idle);
        agent->ordered = false;
        agent->goal.reset();
    }
}

NavMoveStatus NavigationScene::status(entt::entity entity) const
{
    const Agent* agent = m_impl->agentOf(entity);
    return agent != nullptr ? agent->status : NavMoveStatus::Idle;
}

std::optional<Math::Vec3> NavigationScene::targetOf(entt::entity entity) const
{
    const Agent* agent = m_impl->agentOf(entity);
    return agent != nullptr && agent->goal ? std::optional{m_impl->fromNav(*agent->goal)} : std::nullopt;
}

std::vector<Math::Vec3> NavigationScene::pathOf(entt::entity entity) const
{
    std::vector<Math::Vec3> corners;
    const Agent* agent = m_impl->agentOf(entity);
    if (agent == nullptr || !agent->member || !agent->goal || agent->status != NavMoveStatus::Moving)
    {
        return corners;
    }
    // Looked for again rather than kept: it's only for drawing, and the crowd's own path isn't in corners.
    const Result<NavPath> path = m_impl->mesh->findPath(m_impl->crowd->agent(*agent->member).position, *agent->goal);
    for (std::size_t i = 0; path && i < path->points.size(); ++i)
    {
        corners.push_back(m_impl->fromNav(path->points[i].position));
    }
    return corners;
}

Result<NavPath> NavigationScene::findPath(const Math::Vec3& from, const Math::Vec3& to) const
{
    if (m_impl->mesh == nullptr)
    {
        return fail(ErrorCode::NotFound, "the scene has no navigation mesh");
    }
    Result<NavPath> path = m_impl->mesh->findPath(m_impl->toNav(from), m_impl->toNav(to));
    for (std::size_t i = 0; path && i < path->points.size(); ++i)
    {
        path->points[i].position = m_impl->fromNav(path->points[i].position, from.z);
    }
    return path;
}

std::optional<Math::Vec3> NavigationScene::nearestPoint(const Math::Vec3& position, float reach) const
{
    const std::optional<Math::Vec3> point =
        m_impl->mesh != nullptr ? m_impl->mesh->nearestPoint(m_impl->toNav(position), reach) : std::nullopt;
    return point ? std::optional{m_impl->fromNav(*point, position.z)} : std::nullopt;
}

Result<NavRaycast> NavigationScene::raycast(const Math::Vec3& from, const Math::Vec3& to) const
{
    if (m_impl->mesh == nullptr)
    {
        return fail(ErrorCode::NotFound, "the scene has no navigation mesh");
    }
    Result<NavRaycast> ray = m_impl->mesh->raycast(m_impl->toNav(from), m_impl->toNav(to));
    if (ray)
    {
        ray->position = m_impl->fromNav(ray->position, from.z);
        ray->normal = m_impl->fromNav(ray->normal);
    }
    return ray;
}

std::optional<Math::Vec3> NavigationScene::randomPoint(const Math::Vec3& around, float radius)
{
    const std::optional<Math::Vec3> point =
        m_impl->mesh != nullptr ? m_impl->mesh->randomPointAround(m_impl->toNav(around), radius, m_impl->random)
                                : std::nullopt;
    return point ? std::optional{m_impl->fromNav(*point, around.z)} : std::nullopt;
}

std::size_t NavigationScene::agentCount() const
{
    return m_impl->agents.size();
}

const std::vector<std::string>& NavigationScene::errors() const
{
    return m_impl->errors;
}
} // namespace Meow2::Navigation
