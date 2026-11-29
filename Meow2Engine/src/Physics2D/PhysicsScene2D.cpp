/// @file
/// @brief PhysicsScene2D (PhysicsScene2D.h) and the 2D physics components' registration (PhysicsComponents2D.h).

#include <Meow2/Math/Transform.h>
#include <Meow2/Physics2D/PhysicsScene2D.h>

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <type_traits>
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
    registry.add(component<C>("Collider2D", 1,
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
                               field<C>("oneWay", [](C& c) -> auto& { return c.oneWay; })}));
}

namespace
{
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
    for (const Body& body : m_bodies)
    {
        static_cast<void>(m_deps.world.destroyBody(body.id));
    }
    m_bodies.clear();
}

std::vector<std::string> PhysicsScene2D::build()
{
    clear();
    m_deps.transforms.update(); // world transforms as they are now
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
    for (const entt::entity entity : registry.view<Collider2D>())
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
            auto& [ownerEntity, parts] = bodies[scene.idOf(*owner).uuid()];
            ownerEntity = *owner;
            parts.push_back(entity);
        }
        else
        {
            statics.push_back(entity);
        }
    }
    for (const entt::entity entity : registry.view<RigidBody2D>())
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
        Result<BodyId> made = m_deps.world.createBody(desc);
        if (!made)
        {
            warnings.push_back(std::format("{}: no body: {}", nameOf(entity), made.error().message));
            return;
        }
        m_bodies.push_back(Body{.entity = entity, .id = *made, .motion = motion});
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
        std::optional<CompoundPart> part = partOf(entity, *pose);
        if (!part)
        {
            continue;
        }
        addBody(entity, surfaceDesc(registry.get<Collider2D>(entity), *pose, combine({std::move(*part)})));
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

std::optional<BodyId> PhysicsScene2D::bodyOf(entt::entity entity) const
{
    const auto found = std::ranges::find(m_bodies, entity, &Body::entity);
    return found != m_bodies.end() ? std::optional<BodyId>{found->id} : std::nullopt;
}
} // namespace Meow2::Physics2D
