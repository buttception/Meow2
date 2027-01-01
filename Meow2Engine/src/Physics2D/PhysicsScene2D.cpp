/// @file
/// @brief PhysicsScene2D (PhysicsScene2D.h) and the 2D physics components' registration (PhysicsComponents2D.h).

#include <Meow2/Math/Transform.h>
#include <Meow2/Physics2D/PhysicsScene2D.h>

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <numbers>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace Meow2::Physics2D
{
void registerPhysics2DComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    using R = RigidBody2D;
    registry.add(component<R>("RigidBody2D", 1,
                              {field<R>("motion", [](R& c) -> auto& { return c.motion; }),
                               field<R>("mass", [](R& c) -> auto& { return c.mass; }),
                               field<R>("linearDamping", [](R& c) -> auto& { return c.linearDamping; }),
                               field<R>("angularDamping", [](R& c) -> auto& { return c.angularDamping; }),
                               field<R>("gravityScale", [](R& c) -> auto& { return c.gravityScale; }),
                               field<R>("fixedRotation", [](R& c) -> auto& { return c.fixedRotation; }),
                               field<R>("continuous", [](R& c) -> auto& { return c.continuous; }),
                               field<R>("allowSleep", [](R& c) -> auto& { return c.allowSleep; })}));
    using C = Collider2D;
    Scene::ComponentDesc collider =
        component<C>("Collider2D", 3,
                     {field<C>("shape", [](C& c) -> auto& { return c.shape; }),
                      field<C>("offsetX", [](C& c) -> auto& { return c.offsetX; }),
                      field<C>("offsetY", [](C& c) -> auto& { return c.offsetY; }),
                      field<C>("width", [](C& c) -> auto& { return c.width; }),
                      field<C>("height", [](C& c) -> auto& { return c.height; }),
                      field<C>("radius", [](C& c) -> auto& { return c.radius; }),
                      field<C>("density", [](C& c) -> auto& { return c.density; }),
                      field<C>("friction", [](C& c) -> auto& { return c.friction; }),
                      field<C>("restitution", [](C& c) -> auto& { return c.restitution; }),
                      field<C>("sensor", [](C& c) -> auto& { return c.sensor; }),
                      field<C>("oneWay", [](C& c) -> auto& { return c.oneWay; }),
                      field<C>("points", [](C& c) -> auto& { return c.points; }),
                      field<C>("loop", [](C& c) -> auto& { return c.loop; }),
                      field<C>("blocksLight", [](C& c) -> auto& { return c.blocksLight; })});
    // Version 2 added polygons, chains and tilemap outlines (`points`, `loop`, three shapes). An older build sees one
    // of those as a box of the collider's size.
    collider.migrations.push_back({.from = 1,
                                   .up =
                                       [](Scene::FieldTable& table)
                                   {
                                       table.emplace("points", std::vector<double>{});
                                       table.emplace("loop", false);
                                   },
                                   .down =
                                       [](Scene::FieldTable& table)
                                   {
                                       table.erase("points");
                                       table.erase("loop");
                                       const auto shape = table.find("shape");
                                       if (shape != table.end() &&
                                           shape->second != Scene::FieldValue{std::string{"box"}} &&
                                           shape->second != Scene::FieldValue{std::string{"circle"}} &&
                                           shape->second != Scene::FieldValue{std::string{"capsule"}})
                                       {
                                           shape->second = std::string{"box"};
                                       }
                                   }});
    // Version 3 added 2D shadows; an older build has none to block.
    collider.migrations.push_back({.from = 2,
                                   .up = [](Scene::FieldTable& table) { table.emplace("blocksLight", true); },
                                   .down =
                                       [](Scene::FieldTable& table)
                                   {
                                       table.erase("blocksLight");
                                   }});
    registry.add(std::move(collider));
    using J = Joint2D;
    registry.add(component<J>("Joint2D", 1,
                              {field<J>("type", [](J& c) -> auto& { return c.type; }),
                               field<J>("connected", [](J& c) -> auto& { return c.connected; }),
                               field<J>("anchorX", [](J& c) -> auto& { return c.anchorX; }),
                               field<J>("anchorY", [](J& c) -> auto& { return c.anchorY; }),
                               field<J>("axisAngle", [](J& c) -> auto& { return c.axisAngle; }),
                               field<J>("limited", [](J& c) -> auto& { return c.limited; }),
                               field<J>("minLimit", [](J& c) -> auto& { return c.minLimit; }),
                               field<J>("maxLimit", [](J& c) -> auto& { return c.maxLimit; }),
                               field<J>("connectedAnchorX", [](J& c) -> auto& { return c.connectedAnchorX; }),
                               field<J>("connectedAnchorY", [](J& c) -> auto& { return c.connectedAnchorY; }),
                               field<J>("collideConnected", [](J& c) -> auto& { return c.collideConnected; })}));
    using K = CharacterController2D;
    registry.add(component<K>("CharacterController2D", 1,
                              {field<K>("height", [](K& c) -> auto& { return c.height; }),
                               field<K>("radius", [](K& c) -> auto& { return c.radius; }),
                               field<K>("maxSlope", [](K& c) -> auto& { return c.maxSlope; }),
                               field<K>("stepHeight", [](K& c) -> auto& { return c.stepHeight; }),
                               field<K>("moveSpeed", [](K& c) -> auto& { return c.moveSpeed; }),
                               field<K>("jumpSpeed", [](K& c) -> auto& { return c.jumpSpeed; }),
                               field<K>("playerInput", [](K& c) -> auto& { return c.playerInput; })}));
}

namespace
{
/// @brief The entities with a component: all of them, or those among `only`. Transient ones are left out: they have no
///        ID to order them by.
template <class Component>
std::vector<entt::entity> entitiesWith(const Scene::Scene::Registry& registry,
                                       const std::unordered_set<entt::entity>* only)
{
    std::vector<entt::entity> found;
    const auto take = [&](entt::entity entity)
    {
        if (registry.all_of<Component, Scene::IdComponent>(entity))
        {
            found.push_back(entity);
        }
    };
    if (only != nullptr)
    {
        std::ranges::for_each(*only, take); // a few entities: not worth looking through the whole scene for
    }
    else
    {
        std::ranges::for_each(registry.view<Component>(), take);
    }
    return found;
}

/// @brief An entity's place in the plane, from its world matrix. Plain data.
struct Pose
{
    Math::Vec2 position{}; ///< World X and Y.
    float angle = 0.0F;    ///< Its turn about Z: where its X axis points, counter-clockwise from +X.
    float z = 0.0F;        ///< World Z, kept.
    Math::Vec2 scale{};    ///< The lengths of its X and Y axes, the sign of X flipped when it's mirrored.
};

/// @brief An entity's pose; nothing without a WorldTransform, or with a zero scale.
std::optional<Pose> poseOf(const Scene::Scene& scene, entt::entity entity)
{
    const auto* world = scene.registry().try_get<Scene::WorldTransform>(entity);
    if (world == nullptr)
    {
        return std::nullopt;
    }
    // Row vectors: the first row is where the entity's X axis goes, the second its Y axis.
    const Math::Mat4& m = world->matrix;
    const float sx = std::sqrt(m._11 * m._11 + m._12 * m._12 + m._13 * m._13);
    const float sy = std::sqrt(m._21 * m._21 + m._22 * m._22 + m._23 * m._23);
    if (sx < 1e-6F || sy < 1e-6F)
    {
        return std::nullopt;
    }
    // Mirrored in the plane (X × Y pointing along −Z): the X scale is negative and the angle Y's minus 90°.
    const bool mirrored = m._11 * m._22 - m._12 * m._21 < 0.0F;
    const float angle = mirrored ? std::atan2(m._22, m._21) - 1.5707964F : std::atan2(m._12, m._11);
    return Pose{.position = {m._41, m._42}, .angle = angle, .z = m._43, .scale = {mirrored ? -sx : sx, sy}};
}

/// @brief The nearest entity at or above `entity` with a RigidBody2D, if any.
std::optional<entt::entity> bodyOwner(const Scene::Scene& scene, entt::entity entity)
{
    const auto& registry = scene.registry();
    for (entt::entity at = entity; at != entt::null && registry.valid(at);)
    {
        if (registry.all_of<RigidBody2D>(at))
        {
            return at;
        }
        const auto* parent = registry.try_get<Scene::Parent>(at);
        at = parent != nullptr ? parent->entity : entt::null;
    }
    return std::nullopt;
}

Math::Vec2 rotate(Math::Vec2 v, float angle)
{
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    return {v.x * c - v.y * s, v.x * s + v.y * c};
}

/// @brief A Collider2D as a shape, sized by its entity's world scale.
Result<CompoundPartShape> shapeOf(const Collider2D& collider, Math::Vec2 scale)
{
    const float sx = std::abs(scale.x);
    const float sy = std::abs(scale.y);
    switch (collider.shape)
    {
        case ColliderShape2D::Box:
            return CompoundPartShape{BoxShape{Math::Vec2{collider.width * 0.5F * sx, collider.height * 0.5F * sy}}};
        case ColliderShape2D::Circle:
            return CompoundPartShape{CircleShape{collider.radius * std::max(sx, sy)}};
        case ColliderShape2D::Capsule:
        {
            const float radius = collider.radius * sx;
            const float halfHeight = collider.height * 0.5F * sy - radius;
            if (!(halfHeight > 0.0F))
            {
                return fail(ErrorCode::InvalidArgument, "a capsule's height must be more than twice its radius");
            }
            return CompoundPartShape{CapsuleShape{.halfHeight = halfHeight, .radius = radius}};
        }
        case ColliderShape2D::Polygon:
        {
            if (collider.points.size() % 2 != 0)
            {
                return fail(ErrorCode::InvalidArgument, "a polygon's points come in pairs (x, y)");
            }
            PolygonShape polygon;
            for (std::size_t i = 0; i + 1 < collider.points.size(); i += 2)
            {
                polygon.points.push_back({collider.points[i] * scale.x, collider.points[i + 1] * scale.y});
            }
            return CompoundPartShape{std::move(polygon)};
        }
        case ColliderShape2D::Chain:
        case ColliderShape2D::Tilemap:
            return fail(ErrorCode::InvalidArgument,
                        "a chain or tilemap collider can only be static scenery (not under a RigidBody2D)");
    }
    return fail(ErrorCode::InvalidArgument, "unknown shape");
}

/// @brief Parts as one body shape: a single part at the body's origin is that shape itself.
ShapeDesc combine(std::vector<CompoundPart> parts)
{
    if (parts.size() == 1 && parts[0].position.x == 0.0F && parts[0].position.y == 0.0F && parts[0].angle == 0.0F)
    {
        return std::visit([](const auto& shape) { return ShapeDesc{shape}; }, parts[0].shape);
    }
    return CompoundShape{std::move(parts)};
}
} // namespace

std::vector<std::vector<Math::Vec2>> tileOutlines(const TileGrid& grid)
{
    std::vector<std::vector<Math::Vec2>> loops;
    if (grid.width <= 0 || grid.height <= 0)
    {
        return loops;
    }
    const auto solid = [&grid](std::int32_t column, std::int32_t row)
    {
        if (column < 0 || row < 0 || column >= grid.width || row >= grid.height)
        {
            return false;
        }
        const auto index =
            static_cast<std::size_t>(row) * static_cast<std::size_t>(grid.width) + static_cast<std::size_t>(column);
        return index < grid.solid.size() && grid.solid[index] != 0;
    };

    // The boundary as directed edges between grid corners (column, row), each with open space on its left and solid
    // on its right (rows run down, so "up" in the world is row − 1). Clockwise around solid, as chains need.
    struct Edge
    {
        std::int32_t fromX, fromY, toX, toY;
        bool used = false;
    };
    std::vector<Edge> edges;
    for (std::int32_t row = 0; row < grid.height; ++row)
    {
        for (std::int32_t column = 0; column < grid.width; ++column)
        {
            if (!solid(column, row))
            {
                continue;
            }
            if (!solid(column, row - 1)) // the top side, walked left to right
            {
                edges.push_back({column, row, column + 1, row});
            }
            if (!solid(column + 1, row)) // the right side, walked down
            {
                edges.push_back({column + 1, row, column + 1, row + 1});
            }
            if (!solid(column, row + 1)) // the bottom side, walked right to left
            {
                edges.push_back({column + 1, row + 1, column, row + 1});
            }
            if (!solid(column - 1, row)) // the left side, walked up
            {
                edges.push_back({column, row + 1, column, row});
            }
        }
    }
    // Edges leaving each corner (two where solid cells touch only at that corner).
    const auto key = [&grid](std::int32_t x, std::int32_t y)
    {
        return static_cast<std::int64_t>(y) * (static_cast<std::int64_t>(grid.width) + 1) + x;
    };
    std::unordered_multimap<std::int64_t, std::size_t> leaving;
    for (std::size_t i = 0; i < edges.size(); ++i)
    {
        leaving.emplace(key(edges[i].fromX, edges[i].fromY), i);
    }

    for (std::size_t start = 0; start < edges.size(); ++start)
    {
        if (edges[start].used)
        {
            continue;
        }
        std::vector<std::array<std::int32_t, 2>> corners;
        std::size_t at = start;
        while (!edges[at].used)
        {
            Edge& edge = edges[at];
            edge.used = true;
            corners.push_back({edge.fromX, edge.fromY});
            // The next edge from where this one ends. Where there are two, the sharpest right turn (towards the
            // solid side) keeps to this cell, so cells touching only at a corner stay separate loops.
            const std::int32_t inX = edge.toX - edge.fromX;
            const std::int32_t inY = edge.toY - edge.fromY;
            std::optional<std::size_t> next;
            int bestTurn = 2;
            const auto [first, last] = leaving.equal_range(key(edge.toX, edge.toY));
            for (auto it = first; it != last; ++it)
            {
                const Edge& candidate = edges[it->second];
                if (candidate.used && it->second != start)
                {
                    continue;
                }
                const std::int32_t outX = candidate.toX - candidate.fromX;
                const std::int32_t outY = candidate.toY - candidate.fromY;
                // Rows run down, so in grid coordinates a right turn is a positive cross product.
                const std::int32_t cross = inX * outY - inY * outX;
                const int turn = cross > 0 ? 0 : (cross == 0 ? 1 : 2);
                if (!next || turn < bestTurn)
                {
                    next = it->second;
                    bestTurn = turn;
                }
            }
            if (!next)
            {
                break; // can't happen for a closed boundary; stops rather than loops forever
            }
            at = *next;
        }
        // Straight runs become one segment: corners where the direction doesn't change go.
        std::vector<Math::Vec2> loop;
        const std::size_t count = corners.size();
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto& previous = corners[(i + count - 1) % count];
            const auto& corner = corners[i];
            const auto& following = corners[(i + 1) % count];
            const std::int32_t cross = (corner[0] - previous[0]) * (following[1] - corner[1]) -
                                       (corner[1] - previous[1]) * (following[0] - corner[0]);
            if (cross != 0)
            {
                loop.push_back(Math::Vec2{static_cast<float>(corner[0]) * grid.cellSize,
                                          -static_cast<float>(corner[1]) * grid.cellSize});
            }
        }
        if (loop.size() >= 4)
        {
            loops.push_back(std::move(loop));
        }
    }
    return loops;
}

PhysicsScene2D::PhysicsScene2D(PhysicsScene2DDeps deps)
    : m_deps(deps)
{
}

PhysicsScene2D::~PhysicsScene2D()
{
    clear();
}

void PhysicsScene2D::clear()
{
    for (const Character& character : m_characters)
    {
        m_deps.world.destroyCharacter(character.id);
    }
    m_characters.clear();
    for (const MadeJoint& joint : m_joints)
    {
        m_deps.world.destroyJoint(joint.id); // before the bodies; ignored if one already went
    }
    m_joints.clear();
    for (const Body& body : m_bodies)
    {
        static_cast<void>(m_deps.world.destroyBody(body.id));
    }
    m_bodies.clear();
    m_bodyOf.clear();
}

void PhysicsScene2D::forgetDestroyed()
{
    const auto& registry = m_deps.scene.registry();
    const auto gone = [&registry](const auto& made)
    {
        return !registry.valid(made.entity);
    };
    std::erase_if(m_characters,
                  [&](const Character& character)
                  {
                      if (!gone(character))
                      {
                          return false;
                      }
                      m_deps.world.destroyCharacter(character.id);
                      return true;
                  });
    std::erase_if(m_joints,
                  [&](const MadeJoint& joint)
                  {
                      if (!gone(joint))
                      {
                          return false;
                      }
                      m_deps.world.destroyJoint(joint.id); // ignored if one of its bodies took it along
                      return true;
                  });
    // The rest keep their order: the world's results depend on it.
    std::erase_if(m_bodies,
                  [&](const Body& body)
                  {
                      if (!gone(body))
                      {
                          return false;
                      }
                      static_cast<void>(m_deps.world.destroyBody(body.id));
                      m_bodyOf.erase(body.entity);
                      return true;
                  });
}

std::vector<std::string> PhysicsScene2D::build()
{
    clear();
    m_deps.transforms.update(); // world transforms as they are now
    return make(nullptr);
}

std::vector<std::string> PhysicsScene2D::add(std::span<const entt::entity> entities)
{
    const std::unordered_set<entt::entity> added{entities.begin(), entities.end()};
    return make(&added);
}

std::vector<std::string> PhysicsScene2D::make(const std::unordered_set<entt::entity>* entities)
{
    Scene::Scene& scene = m_deps.scene;
    const auto& registry = scene.registry();
    std::vector<std::string> warnings;
    const auto nameOf = [&scene](entt::entity entity)
    {
        const auto* name = scene.registry().try_get<Scene::NameComponent>(entity);
        return name != nullptr && !name->name.empty() ? name->name : std::string{"an entity"};
    };

    // Which Collider2Ds make each RigidBody2D's body, and which stand alone: sorted by EntityId, so bodies are made in
    // the same order on every run (the world's results depend on it).
    std::vector<std::pair<Uuid, entt::entity>> colliders;
    for (const entt::entity entity : entitiesWith<Collider2D>(registry, entities))
    {
        colliders.emplace_back(scene.idOf(entity).uuid(), entity);
    }
    std::ranges::sort(colliders, [](const auto& a, const auto& b) { return a.first < b.first; });
    std::map<Uuid, std::pair<entt::entity, std::vector<entt::entity>>> bodies;
    std::vector<entt::entity> statics;
    for (const auto& [id, entity] : colliders)
    {
        if (const std::optional<entt::entity> owner = bodyOwner(scene, entity))
        {
            if (entities != nullptr && !entities->contains(*owner))
            {
                warnings.push_back(
                    std::format("{}: its Collider2D can't join the RigidBody2D above it, which has its body "
                                "already; skipped",
                                nameOf(entity)));
                continue;
            }
            auto& [ownerEntity, parts] = bodies[scene.idOf(*owner).uuid()];
            ownerEntity = *owner;
            parts.push_back(entity);
        }
        else
        {
            statics.push_back(entity);
        }
    }
    for (const entt::entity entity : entitiesWith<RigidBody2D>(registry, entities))
    {
        if (!bodies.contains(scene.idOf(entity).uuid()))
        {
            warnings.push_back(
                std::format("{}: its RigidBody2D has no Collider2D (on it or a child); skipped", nameOf(entity)));
        }
    }

    // A collider's part of a body at `body`: its shape, placed where its entity is relative to the body.
    const auto partOf = [&](entt::entity colliderEntity, const Pose& body) -> std::optional<CompoundPart>
    {
        const std::optional<Pose> pose = poseOf(scene, colliderEntity);
        if (!pose)
        {
            warnings.push_back(
                std::format("{}: its transform can't be used (a scale of 0?); skipped", nameOf(colliderEntity)));
            return std::nullopt;
        }
        const Collider2D& collider = registry.get<Collider2D>(colliderEntity);
        Result<CompoundPartShape> shape = shapeOf(collider, pose->scale);
        if (!shape)
        {
            warnings.push_back(std::format("{}: {}", nameOf(colliderEntity), shape.error().message));
            return std::nullopt;
        }
        const Math::Vec2 offset =
            rotate({collider.offsetX * pose->scale.x, collider.offsetY * pose->scale.y}, pose->angle);
        const Math::Vec2 origin{pose->position.x + offset.x - body.position.x,
                                pose->position.y + offset.y - body.position.y};
        return CompoundPart{
            .shape = std::move(*shape), .position = rotate(origin, -body.angle), .angle = pose->angle - body.angle};
    };
    const auto addBody = [&](entt::entity entity, BodyDesc desc)
    {
        const MotionType motion = desc.motion;
        desc.userData = static_cast<std::uint64_t>(entt::to_integral(entity));
        desc.layer = Physics::layerOf(m_deps.layers, scene, entity, warnings);
        Result<BodyId> made = m_deps.world.createBody(desc);
        if (!made)
        {
            warnings.push_back(std::format("{}: no body: {}", nameOf(entity), made.error().message));
            return;
        }
        m_bodies.push_back(Body{.entity = entity, .id = *made, .motion = motion});
        m_bodyOf.try_emplace(entity, *made);
    };
    const auto surfaceDesc = [](const Collider2D& surface, const Pose& pose, ShapeDesc shape)
    {
        return BodyDesc{.shape = std::move(shape),
                        .position = pose.position,
                        .angle = pose.angle,
                        .motion = MotionType::Static,
                        .friction = surface.friction,
                        .restitution = surface.restitution,
                        .density = surface.density > 0.0F ? surface.density : 1.0F,
                        .sensor = surface.sensor,
                        .oneWay = surface.oneWay};
    };

    // Static scenery: one body per Collider2D, where its entity is.
    for (const entt::entity entity : statics)
    {
        const std::optional<Pose> pose = poseOf(scene, entity);
        if (!pose)
        {
            warnings.push_back(std::format("{}: its transform can't be used (a scale of 0?); skipped", nameOf(entity)));
            continue;
        }
        const Collider2D& collider = registry.get<Collider2D>(entity);
        // A point of the entity's local plane in the body's frame: the body sits at the entity, so only the scale
        // (and the collider's offset) applies.
        const auto local = [&collider, &pose](float x, float y)
        {
            return Math::Vec2{(x + collider.offsetX) * pose->scale.x, (y + collider.offsetY) * pose->scale.y};
        };
        if (collider.shape == ColliderShape2D::Chain)
        {
            if (collider.points.size() % 2 != 0)
            {
                warnings.push_back(std::format("{}: a chain's points come in pairs (x, y); skipped", nameOf(entity)));
                continue;
            }
            ChainShape chain{.points = {}, .loop = collider.loop};
            for (std::size_t i = 0; i + 1 < collider.points.size(); i += 2)
            {
                chain.points.push_back(local(collider.points[i], collider.points[i + 1]));
            }
            if (pose->scale.x * pose->scale.y < 0.0F)
            {
                std::ranges::reverse(chain.points); // mirrored: keep the solid side where it was drawn
            }
            addBody(entity, surfaceDesc(collider, *pose, std::move(chain)));
            continue;
        }
        if (collider.shape == ColliderShape2D::Tilemap)
        {
            const std::optional<TileGrid> grid = m_deps.tilesOf ? m_deps.tilesOf(scene, entity) : std::nullopt;
            if (!grid)
            {
                warnings.push_back(
                    std::format("{}: a tilemap collider needs a Tilemap on its entity; skipped", nameOf(entity)));
                continue;
            }
            // One body per outline: each a closed chain around solid cells (or around a hole in them).
            for (const std::vector<Math::Vec2>& outline : tileOutlines(*grid))
            {
                ChainShape chain{.points = {}, .loop = true};
                for (const Math::Vec2& point : outline)
                {
                    chain.points.push_back(local(point.x, point.y));
                }
                if (pose->scale.x * pose->scale.y < 0.0F)
                {
                    std::ranges::reverse(chain.points);
                }
                addBody(entity, surfaceDesc(collider, *pose, std::move(chain)));
            }
            continue;
        }
        std::optional<CompoundPart> part = partOf(entity, *pose);
        if (!part)
        {
            continue;
        }
        addBody(entity, surfaceDesc(collider, *pose, combine({std::move(*part)})));
    }

    // RigidBody2Ds: their Collider2Ds as one shape.
    for (auto& [id, owner] : bodies)
    {
        const auto& [entity, colliderEntities] = owner;
        const RigidBody2D& rigidBody = registry.get<RigidBody2D>(entity);
        const std::optional<Pose> pose = poseOf(scene, entity);
        if (!pose)
        {
            warnings.push_back(std::format("{}: its transform can't be used (a scale of 0?); skipped", nameOf(entity)));
            continue;
        }
        std::vector<CompoundPart> parts;
        for (const entt::entity colliderEntity : colliderEntities)
        {
            if (std::optional<CompoundPart> part = partOf(colliderEntity, *pose))
            {
                parts.push_back(std::move(*part));
            }
        }
        if (parts.empty())
        {
            warnings.push_back(std::format("{}: its RigidBody2D has no usable Collider2D; skipped", nameOf(entity)));
            continue;
        }
        // The body's surface: its own Collider2D's, or its first child's.
        const Collider2D* surface = registry.try_get<Collider2D>(entity);
        if (surface == nullptr)
        {
            surface = &registry.get<Collider2D>(colliderEntities.front());
        }
        BodyDesc desc = surfaceDesc(*surface, *pose, combine(std::move(parts)));
        desc.motion = rigidBody.motion;
        desc.mass = std::max(rigidBody.mass, 0.0F);
        desc.linearDamping = std::max(rigidBody.linearDamping, 0.0F);
        desc.angularDamping = std::max(rigidBody.angularDamping, 0.0F);
        desc.gravityScale = rigidBody.gravityScale;
        desc.fixedRotation = rigidBody.fixedRotation;
        desc.allowSleep = rigidBody.allowSleep;
        desc.continuous = rigidBody.continuous;
        addBody(entity, std::move(desc));
    }
    buildJoints(entities, warnings); // after the bodies they hold
    buildCharacters(entities, warnings);
    for (const std::string& warning : warnings)
    {
        MEOW2_LOG_WARN(m_deps.log, "Physics 2D: {}", warning);
    }
    return warnings;
}

void PhysicsScene2D::step(float seconds)
{
    Scene::Scene& scene = m_deps.scene;
    auto& registry = scene.registry();
    forgetDestroyed();
    m_deps.transforms.update();
    // Kinematic bodies go where their entities are now, over this step (so they push what's in the way).
    for (const Body& body : m_bodies)
    {
        if (body.motion != MotionType::Kinematic || !registry.valid(body.entity))
        {
            continue;
        }
        if (const std::optional<Pose> pose = poseOf(scene, body.entity))
        {
            m_deps.world.moveKinematic(body.id, pose->position, pose->angle, seconds);
        }
    }
    m_deps.world.step(seconds);
    // Characters after the world: they stand on platforms where those are now.
    stepCharacters(seconds);
    for (const Body& body : m_bodies)
    {
        if (body.motion != MotionType::Dynamic || !registry.valid(body.entity) || !m_deps.world.isAwake(body.id))
        {
            continue;
        }
        writeBack(body.entity, m_deps.world.position(body.id), m_deps.world.angle(body.id));
    }
    m_deps.transforms.update();
}

void PhysicsScene2D::writeBack(entt::entity entity, Math::Vec2 position, float angle)
{
    auto& registry = m_deps.scene.registry();
    const auto* local = registry.try_get<Scene::LocalTransform>(entity);
    const std::optional<Pose> pose = poseOf(m_deps.scene, entity);
    if (local == nullptr || !pose)
    {
        return;
    }
    // The new world pose: in the plane, at its old Z, turned about Z (a 2D body has no other turn).
    using namespace DirectX;
    Math::Quat rotation;
    XMStoreFloat4(&rotation, XMQuaternionRotationAxis(XMVectorSet(0.0F, 0.0F, 1.0F, 0.0F), angle));
    const Math::Transform moved{.position = {position.x, position.y, pose->z},
                                .rotation = rotation,
                                .scale = {pose->scale.x, pose->scale.y, 1.0F}};
    Math::Transform next = moved;
    if (const auto* parent = registry.try_get<Scene::Parent>(entity); parent != nullptr)
    {
        if (const auto* parentWorld = registry.try_get<Scene::WorldTransform>(parent->entity); parentWorld != nullptr)
        {
            // Row vectors: world = local × parentWorld, so local = world × parentWorld⁻¹.
            const XMMATRIX localMatrix =
                XMMatrixMultiply(Math::toMatrix(moved), XMMatrixInverse(nullptr, XMLoadFloat4x4(&parentWorld->matrix)));
            if (const std::optional<Math::Transform> split = Math::fromMatrix(localMatrix))
            {
                next = *split;
            }
        }
    }
    next.scale = local->value.scale; // physics never scales; keep exactly what was there
    m_deps.transforms.setLocal(entity, next);
}

void PhysicsScene2D::teleport(entt::entity entity, Math::Vec2 position, float angle)
{
    const auto* rigidBody = m_deps.scene.registry().try_get<RigidBody2D>(entity);
    const std::optional<BodyId> body = bodyOf(entity);
    if (body && rigidBody != nullptr && rigidBody->motion == MotionType::Dynamic)
    {
        m_deps.world.setTransform(*body, position, angle);
    }
}

std::optional<BodyId> PhysicsScene2D::bodyOf(entt::entity entity) const
{
    const auto found = m_bodyOf.find(entity);
    return found != m_bodyOf.end() ? std::optional<BodyId>{found->second} : std::nullopt;
}

namespace
{
/// @brief A point in an entity's local plane (scaled, turned and moved with it) in world space.
Math::Vec2 worldPoint(const Pose& pose, float x, float y)
{
    const Math::Vec2 turned = rotate(Math::Vec2{x * pose.scale.x, y * pose.scale.y}, pose.angle);
    return Math::Vec2{pose.position.x + turned.x, pose.position.y + turned.y};
}
} // namespace

void PhysicsScene2D::buildJoints(const std::unordered_set<entt::entity>* entities, std::vector<std::string>& warnings)
{
    const Scene::Scene& scene = m_deps.scene;
    const auto& registry = scene.registry();
    const auto nameOf = [&scene](entt::entity entity)
    {
        const auto* name = scene.registry().try_get<Scene::NameComponent>(entity);
        return name != nullptr && !name->name.empty() ? name->name : std::string{"an entity"};
    };
    // The body that moves an entity: its own, or its RigidBody2D owner's (a child Collider2D is part of that body).
    const auto bodyFor = [this, &scene](entt::entity entity) -> std::optional<BodyId>
    {
        if (const std::optional<BodyId> own = bodyOf(entity))
        {
            return own;
        }
        const std::optional<entt::entity> owner = bodyOwner(scene, entity);
        return owner ? bodyOf(*owner) : std::nullopt;
    };
    // In EntityId order, like the bodies, so every run makes the same joints in the same order.
    std::vector<std::pair<Uuid, entt::entity>> sorted;
    for (const entt::entity entity : entitiesWith<Joint2D>(registry, entities))
    {
        sorted.emplace_back(scene.idOf(entity).uuid(), entity);
    }
    std::ranges::sort(sorted, [](const auto& a, const auto& b) { return a.first < b.first; });
    constexpr float c_degrees = std::numbers::pi_v<float> / 180.0F;
    for (const auto& [id, entity] : sorted)
    {
        const Joint2D& joint = registry.get<Joint2D>(entity);
        const std::optional<BodyId> bodyA = bodyFor(entity);
        if (!bodyA)
        {
            warnings.push_back(std::format(
                "{}: its Joint2D needs a body on it (a RigidBody2D, or a Collider2D); skipped", nameOf(entity)));
            continue;
        }
        std::optional<BodyId> bodyB;
        if (joint.connected != entt::null)
        {
            bodyB = registry.valid(joint.connected) ? bodyFor(joint.connected) : std::nullopt;
            if (!bodyB)
            {
                warnings.push_back(
                    std::format("{}: its Joint2D's connected entity has no 2D body; skipped", nameOf(entity)));
                continue;
            }
        }
        const std::optional<Pose> pose = poseOf(scene, entity);
        if (!pose)
        {
            continue;
        }
        JointDesc desc{.type = joint.type,
                       .bodyA = *bodyA,
                       .bodyB = bodyB.value_or(BodyId{}),
                       .anchor = worldPoint(*pose, joint.anchorX, joint.anchorY),
                       .limited = joint.limited,
                       .minLimit = joint.minLimit,
                       .maxLimit = joint.maxLimit,
                       .collideConnected = joint.collideConnected};
        // The slider's axis turns with the entity (and flips with a mirrored one, as its local X does).
        const float axisAngle = joint.axisAngle * c_degrees;
        const Math::Vec2 axis = rotate(
            Math::Vec2{std::cos(axisAngle) * (pose->scale.x < 0.0F ? -1.0F : 1.0F), std::sin(axisAngle)}, pose->angle);
        desc.axis = axis;
        if (joint.type == JointType::Hinge)
        {
            desc.minLimit *= c_degrees; // degrees in the component
            desc.maxLimit *= c_degrees;
        }
        if (joint.type == JointType::Distance)
        {
            const std::optional<Pose> other =
                joint.connected != entt::null ? poseOf(scene, joint.connected) : std::nullopt;
            desc.anchorB = other ? worldPoint(*other, joint.connectedAnchorX, joint.connectedAnchorY)
                                 : Math::Vec2{joint.connectedAnchorX, joint.connectedAnchorY}; // the world's
            if (joint.maxLimit <= 0.0F)
            {
                // No range given: a rod as long as the anchors are apart now.
                const float x = desc.anchorB.x - desc.anchor.x;
                const float y = desc.anchorB.y - desc.anchor.y;
                desc.minLimit = desc.maxLimit = std::sqrt(x * x + y * y);
            }
        }
        Result<JointId> made = m_deps.world.createJoint(desc);
        if (!made)
        {
            warnings.push_back(std::format("{}: no joint: {}", nameOf(entity), made.error().message));
            continue;
        }
        m_joints.push_back(MadeJoint{.entity = entity, .id = *made});
    }
}

void PhysicsScene2D::buildCharacters(const std::unordered_set<entt::entity>* entities,
                                     std::vector<std::string>& warnings)
{
    const Scene::Scene& scene = m_deps.scene;
    const auto& registry = scene.registry();
    std::vector<std::pair<Uuid, entt::entity>> sorted;
    for (const entt::entity entity : entitiesWith<CharacterController2D>(registry, entities))
    {
        sorted.emplace_back(scene.idOf(entity).uuid(), entity);
    }
    std::ranges::sort(sorted, [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [id, entity] : sorted)
    {
        const CharacterController2D& controller = registry.get<CharacterController2D>(entity);
        const std::optional<Pose> pose = poseOf(scene, entity);
        if (!pose)
        {
            continue;
        }
        Result<CharacterId> made = m_deps.world.createCharacter(
            CharacterDesc{.height = controller.height,
                          .radius = controller.radius,
                          .position = pose->position,
                          .maxSlope = controller.maxSlope * std::numbers::pi_v<float> / 180.0F,
                          .stepHeight = controller.stepHeight,
                          .layer = Physics::layerOf(m_deps.layers, scene, entity, warnings),
                          .userData = static_cast<std::uint64_t>(entt::to_integral(entity))});
        if (!made)
        {
            const auto* name = registry.try_get<Scene::NameComponent>(entity);
            warnings.push_back(std::format(
                "{}: no character: {}", name != nullptr && !name->name.empty() ? name->name : std::string{"an entity"},
                made.error().message));
            continue;
        }
        const auto* local = registry.try_get<Scene::LocalTransform>(entity);
        m_characters.push_back(Character{
            .entity = entity, .id = *made, .placed = local != nullptr ? local->value.position : Math::Vec3{}});
    }
}

void PhysicsScene2D::stepCharacters(float seconds)
{
    auto& registry = m_deps.scene.registry();
    const float gravity = m_deps.world.gravity().y;
    for (Character& character : m_characters)
    {
        if (!registry.valid(character.entity) || !registry.all_of<CharacterController2D>(character.entity))
        {
            continue;
        }
        const CharacterController2D& controller = registry.get<CharacterController2D>(character.entity);
        // Someone else moved the entity since the last step (a script's setPosition, the Inspector): a teleport. The
        // local position is compared, so a character under a moving parent isn't dragged along through walls.
        const auto* local = registry.try_get<Scene::LocalTransform>(character.entity);
        if (local != nullptr &&
            (local->value.position.x != character.placed.x || local->value.position.y != character.placed.y))
        {
            if (const std::optional<Pose> moved = poseOf(m_deps.scene, character.entity))
            {
                m_deps.world.setCharacterPosition(character.id, moved->position);
                character.fallSpeed = 0.0F;
            }
        }
        const GroundState ground = m_deps.world.characterGround(character.id);
        float walk =
            character.steered ? character.move : controller.moveSpeed * std::clamp(character.move, -1.0F, 1.0F);
        // Falling and jumping: gravity is ours to add (characters aren't simulated). On the ground it stops falling
        // and rides along with what it stands on (a lift carries it up too).
        if (ground == GroundState::OnGround)
        {
            const Math::Vec2 platform = m_deps.world.characterGroundVelocity(character.id);
            walk += platform.x;
            character.fallSpeed = character.jump ? controller.jumpSpeed + std::max(platform.y, 0.0F) : platform.y;
        }
        else
        {
            character.fallSpeed += gravity * seconds;
        }
        character.jump = false;
        m_deps.world.moveCharacter(character.id, Math::Vec2{walk, character.fallSpeed}, seconds);
        // A ceiling stops a jump: it doesn't keep rising into it.
        if (character.fallSpeed > 0.0F)
        {
            character.fallSpeed =
                std::min(character.fallSpeed, std::max(m_deps.world.characterVelocity(character.id).y, 0.0F));
        }
        const std::optional<Pose> pose = poseOf(m_deps.scene, character.entity);
        writeBack(character.entity, m_deps.world.characterPosition(character.id), pose ? pose->angle : 0.0F);
        if (local != nullptr)
        {
            character.placed = registry.get<Scene::LocalTransform>(character.entity).value.position;
        }
    }
}

std::optional<CharacterId> PhysicsScene2D::characterOf(entt::entity entity) const
{
    const auto found = std::ranges::find(m_characters, entity, &Character::entity);
    return found != m_characters.end() ? std::optional<CharacterId>{found->id} : std::nullopt;
}

void PhysicsScene2D::setCharacterInput(entt::entity entity, float move, bool jump)
{
    for (Character& character : m_characters)
    {
        if (character.entity == entity)
        {
            character.move = move;
            character.steered = false;
            character.jump = character.jump || jump; // a press waits for the next step
        }
    }
}

void PhysicsScene2D::setCharacterVelocity(entt::entity entity, float velocity)
{
    if (const auto found = std::ranges::find(m_characters, entity, &Character::entity); found != m_characters.end())
    {
        found->move = velocity;
        found->steered = true;
    }
}

void PhysicsScene2D::jumpCharacter(entt::entity entity)
{
    if (const auto found = std::ranges::find(m_characters, entity, &Character::entity); found != m_characters.end())
    {
        found->jump = true;
    }
}
} // namespace Meow2::Physics2D
