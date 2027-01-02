/// @file
/// @brief PhysicsScene (PhysicsScene.h): building bodies from components, and the fixed step.

#include <Meow2/Math/Transform.h>
#include <Meow2/Physics/PhysicsScene.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <map>
#include <numbers>
#include <type_traits>
#include <utility>

namespace Meow2::Physics
{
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

using DirectX::XMVECTOR;

/// @brief Below this, a rotation or an offset counts as none (a compound of one part is avoided).
constexpr float c_epsilon = 1e-5F;

XMVECTOR loadVec3(const Math::Vec3& value)
{
    return DirectX::XMLoadFloat3(&value);
}

XMVECTOR loadQuat(const Math::Quat& value)
{
    return DirectX::XMLoadFloat4(&value);
}

Math::Vec3 storeVec3(XMVECTOR value)
{
    Math::Vec3 out;
    DirectX::XMStoreFloat3(&out, value);
    return out;
}

Math::Quat storeQuat(XMVECTOR value)
{
    Math::Quat out;
    DirectX::XMStoreFloat4(&out, value);
    return out;
}

Math::Vec3 multiply(const Math::Vec3& a, const Math::Vec3& b)
{
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}

float largest(const Math::Vec3& value)
{
    return std::max({std::abs(value.x), std::abs(value.y), std::abs(value.z)});
}

/// @brief Whether two positions are the very same: a value written and read back, not one computed twice.
bool samePosition(const Math::Vec3& a, const Math::Vec3& b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

/// @brief An entity's world position, rotation and scale (its WorldTransform split up); nothing if it has none or
///        the matrix can't be split (a zero scale).
std::optional<Math::Transform> worldOf(const Scene::Scene& scene, entt::entity entity)
{
    const auto* world = scene.registry().try_get<Scene::WorldTransform>(entity);
    if (world == nullptr)
    {
        return std::nullopt;
    }
    return Math::fromMatrix(DirectX::XMLoadFloat4x4(&world->matrix));
}

/// @brief The nearest entity at or above `entity` with a RigidBody, if any.
std::optional<entt::entity> bodyOwner(const Scene::Scene& scene, entt::entity entity)
{
    const auto& registry = scene.registry();
    for (entt::entity at = entity; at != entt::null && registry.valid(at);)
    {
        if (registry.all_of<RigidBody>(at))
        {
            return at;
        }
        const auto* parent = registry.try_get<Scene::Parent>(at);
        at = parent != nullptr ? parent->entity : entt::null;
    }
    return std::nullopt;
}

/// @brief A Collider as a shape in its entity's space: the shape (sized by the entity's world scale) and where its
///        origin sits (the centre offset, scaled; mesh points already include it, so their offset is zero). Plain data.
struct Piece
{
    ShapeDesc shape;
    Math::Vec3 offset{};
};

/// @brief A Collider's shape at its entity's world scale.
/// @param convex A mesh becomes a convex hull of its vertices (a moving body's, or one part of several).
Result<Piece> pieceFor(const Collider& collider, const Math::Vec3& scale, bool convex, const CollisionMesh* mesh,
                       const HeightMap* heightMap)
{
    const Math::Vec3 offset = multiply(collider.center, scale);
    switch (collider.shape)
    {
        case ColliderShape::Box:
        {
            const Math::Vec3 size = multiply(collider.size, scale);
            return Piece{.shape = BoxShape{Math::Vec3{std::abs(size.x) * 0.5F, std::abs(size.y) * 0.5F,
                                                      std::abs(size.z) * 0.5F}},
                         .offset = offset};
        }
        case ColliderShape::Sphere:
            return Piece{.shape = SphereShape{collider.radius * largest(scale)}, .offset = offset};
        case ColliderShape::Capsule:
        {
            const float radius = collider.radius * std::max(std::abs(scale.x), std::abs(scale.z));
            const float half = collider.height * std::abs(scale.y) * 0.5F - radius;
            if (half <= c_epsilon)
            {
                return Piece{.shape = SphereShape{radius}, .offset = offset}; // no room for a cylinder: all cap
            }
            return Piece{.shape = CapsuleShape{.halfHeight = half, .radius = radius}, .offset = offset};
        }
        case ColliderShape::Mesh:
        {
            if (mesh == nullptr)
            {
                return fail(ErrorCode::NotFound,
                            "its mesh isn't known (a mesh Collider uses the entity's MeshRenderer)");
            }
            std::vector<Math::Vec3> points;
            points.reserve(mesh->positions.size());
            for (const Math::Vec3& position : mesh->positions)
            {
                const Math::Vec3 scaled = multiply(position, scale);
                points.push_back(Math::Vec3{scaled.x + offset.x, scaled.y + offset.y, scaled.z + offset.z});
            }
            if (convex)
            {
                return Piece{.shape = ConvexHullShape{std::move(points)}, .offset = {}};
            }
            return Piece{.shape = MeshShape{.vertices = std::move(points), .indices = mesh->indices}, .offset = {}};
        }
        case ColliderShape::HeightField:
        {
            if (heightMap == nullptr || heightMap->sampleCount < 4)
            {
                return fail(ErrorCode::NotFound, "its height map can't be read (a height-field Collider uses a "
                                                 "grayscale texture asset, heightMap)");
            }
            // size.x by size.z metres, white size.y high, all at the entity's scale; the shape starts at its corner,
            // so it's moved back by half its size to sit centred on the Collider's centre.
            const Math::Vec3 size = multiply(collider.size, scale);
            const float width = std::abs(size.x);
            const float depth = std::abs(size.z);
            const auto steps = static_cast<float>(heightMap->sampleCount - 1);
            HeightFieldShape field{.sampleCount = heightMap->sampleCount,
                                   .heights = heightMap->heights,
                                   .spacingX = width / steps,
                                   .spacingZ = depth / steps};
            for (float& height : field.heights)
            {
                height *= size.y;
            }
            return Piece{.shape = std::move(field),
                         .offset = Math::Vec3{offset.x - width * 0.5F, offset.y, offset.z - depth * 0.5F}};
        }
    }
    return fail(ErrorCode::InvalidArgument, "unknown collider shape");
}

/// @brief The convex alternatives of a ShapeDesc as a compound part (a mesh or a compound can't be one).
std::optional<CompoundPartShape> asPart(ShapeDesc shape)
{
    return std::visit(
        [](auto&& value) -> std::optional<CompoundPartShape>
        {
            using Shape = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Shape, MeshShape> || std::is_same_v<Shape, CompoundShape> ||
                          std::is_same_v<Shape, HeightFieldShape>)
            {
                return std::nullopt;
            }
            else
            {
                return CompoundPartShape{std::forward<decltype(value)>(value)};
            }
        },
        std::move(shape));
}

/// @brief Moves a mesh's points by a rotation and an offset (a mesh can't be a compound part, so where it sits in its
///        body is put into its points instead).
void placeMesh(MeshShape& mesh, const Math::Vec3& position, const Math::Quat& rotation)
{
    const XMVECTOR q = loadQuat(rotation);
    const XMVECTOR p = loadVec3(position);
    for (Math::Vec3& vertex : mesh.vertices)
    {
        vertex = storeVec3(DirectX::XMVectorAdd(DirectX::XMVector3Rotate(loadVec3(vertex), q), p));
    }
}

bool isIdentity(const Math::Vec3& position, const Math::Quat& rotation)
{
    return std::abs(position.x) < c_epsilon && std::abs(position.y) < c_epsilon && std::abs(position.z) < c_epsilon &&
           std::abs(std::abs(rotation.w) - 1.0F) < c_epsilon;
}

/// @brief A Collider of a body: its piece, placed relative to the body's position and rotation. Plain data.
struct Part
{
    entt::entity entity = entt::null;
    Piece piece;
    Math::Vec3 position{}; ///< Where the piece's origin is, in the body's frame.
    Math::Quat rotation{}; ///< How it's turned, in the body's frame.
};

/// @brief One shape from a body's parts: the piece alone when there's one at the body's origin, a compound otherwise
///        (meshes have their placement put into their points; they can only be alone).
Result<ShapeDesc> combine(std::vector<Part>& parts)
{
    if (parts.size() == 1)
    {
        Part& part = parts.front();
        if (auto* mesh = std::get_if<MeshShape>(&part.piece.shape))
        {
            placeMesh(*mesh, part.position, part.rotation);
            return part.piece.shape;
        }
        if (isIdentity(part.position, part.rotation))
        {
            return part.piece.shape;
        }
    }
    CompoundShape compound;
    for (Part& part : parts)
    {
        std::optional<CompoundPartShape> shape = asPart(std::move(part.piece.shape));
        if (!shape)
        {
            return fail(ErrorCode::InvalidArgument, "a mesh Collider can't share a body with other Colliders");
        }
        compound.parts.push_back(
            CompoundPart{.shape = std::move(*shape), .position = part.position, .rotation = part.rotation});
    }
    return ShapeDesc{std::move(compound)};
}
} // namespace

PhysicsScene::PhysicsScene(PhysicsSceneDeps deps)
    : m_deps(std::move(deps))
{
}

PhysicsScene::~PhysicsScene()
{
    clear();
}

void PhysicsScene::clear()
{
    for (const Character& character : m_characters)
    {
        m_deps.world.destroyCharacter(character.id);
    }
    m_characters.clear();
    for (const MadeJoint& joint : m_joints)
    {
        m_deps.world.destroyJoint(joint.id); // before the bodies they hold
    }
    m_joints.clear();
    for (const Body& body : m_bodies)
    {
        static_cast<void>(m_deps.world.destroyBody(body.id));
    }
    m_bodies.clear();
    m_bodyOf.clear();
}

void PhysicsScene::forgetDestroyed()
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

std::vector<std::string> PhysicsScene::build()
{
    clear();
    m_deps.transforms.update(); // world transforms as they are now
    return make(nullptr);
}

std::vector<std::string> PhysicsScene::add(std::span<const entt::entity> entities)
{
    const std::unordered_set<entt::entity> added{entities.begin(), entities.end()};
    return make(&added);
}

std::vector<std::string> PhysicsScene::make(const std::unordered_set<entt::entity>* entities)
{
    Scene::Scene& scene = m_deps.scene;
    const auto& registry = scene.registry();
    std::vector<std::string> warnings;
    const auto nameOf = [&scene](entt::entity entity)
    {
        const auto* name = scene.registry().try_get<Scene::NameComponent>(entity);
        return name != nullptr && !name->name.empty() ? name->name : std::string{"an entity"};
    };
    const auto meshFor = [this, &scene](entt::entity entity) -> const CollisionMesh*
    {
        if (!m_deps.meshOf)
        {
            return nullptr;
        }
        const std::optional<AssetId> mesh = m_deps.meshOf(scene, entity);
        return mesh ? m_deps.meshes.find(*mesh) : nullptr;
    };
    // Each height map read once, however many Colliders use it.
    std::map<AssetId, std::optional<HeightMap>> heightMaps;
    const auto heightFor = [this, &heightMaps](const Collider& collider) -> const HeightMap*
    {
        if (collider.shape != ColliderShape::HeightField || !collider.heightMap.isValid() || !m_deps.heightMapOf)
        {
            return nullptr;
        }
        auto found = heightMaps.find(collider.heightMap);
        if (found == heightMaps.end())
        {
            found = heightMaps.emplace(collider.heightMap, m_deps.heightMapOf(collider.heightMap)).first;
        }
        return found->second ? &*found->second : nullptr;
    };

    // Which Colliders make each RigidBody's body, and which stand alone as static scenery. The collider entities are
    // sorted by EntityId first, so bodies (and their ids) come out in the same order on every run: the world's
    // results depend on the order bodies are made.
    std::vector<std::pair<Uuid, entt::entity>> colliders;
    for (const entt::entity entity : entitiesWith<Collider>(registry, entities))
    {
        colliders.emplace_back(scene.idOf(entity).uuid(), entity);
    }
    std::ranges::sort(colliders, [](const auto& a, const auto& b) { return a.first < b.first; });
    std::map<Uuid, std::pair<entt::entity, std::vector<entt::entity>>> bodies; // RigidBody entity → its colliders
    std::vector<entt::entity> statics;
    for (const auto& [id, entity] : colliders)
    {
        if (const std::optional<entt::entity> owner = bodyOwner(scene, entity))
        {
            if (entities != nullptr && !entities->contains(*owner))
            {
                warnings.push_back(std::format("{}: its Collider can't join the RigidBody above it, which has its body "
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
    for (const entt::entity entity : entitiesWith<RigidBody>(registry, entities))
    {
        if (!bodies.contains(scene.idOf(entity).uuid()))
        {
            warnings.push_back(
                std::format("{}: its RigidBody has no Collider (on it or a child); skipped", nameOf(entity)));
        }
    }

    // Gathered first and made together: a level's meshes are then prepared on all cores.
    std::vector<BodyDesc> wanted;
    std::vector<entt::entity> wantedBy;
    const auto addBody = [&](entt::entity entity, BodyDesc desc)
    {
        wanted.push_back(std::move(desc));
        wantedBy.push_back(entity);
    };

    // Static scenery: one body per Collider, where its entity is.
    for (const entt::entity entity : statics)
    {
        const std::optional<Math::Transform> world = worldOf(scene, entity);
        if (!world)
        {
            warnings.push_back(std::format("{}: its transform can't be used (a scale of 0?); skipped", nameOf(entity)));
            continue;
        }
        const Collider& collider = registry.get<Collider>(entity);
        Result<Piece> piece = pieceFor(collider, world->scale, false, meshFor(entity), heightFor(collider));
        if (!piece)
        {
            warnings.push_back(std::format("{}: {}; skipped", nameOf(entity), piece.error().message));
            continue;
        }
        Math::WorldPosition position = world->position;
        Result<ShapeDesc> shape = fail(ErrorCode::InvalidArgument);
        if (std::holds_alternative<HeightFieldShape>(piece->shape))
        {
            // A height field can't be a compound part, so the body itself sits at the field's corner.
            position = storeVec3(
                DirectX::XMVectorAdd(loadVec3(world->position),
                                     DirectX::XMVector3Rotate(loadVec3(piece->offset), loadQuat(world->rotation))));
            shape = std::move(piece->shape);
        }
        else
        {
            const Math::Vec3 offset = piece->offset; // the body sits at the entity's origin; the shape at its centre
            std::vector<Part> parts;
            parts.push_back(Part{.entity = entity, .piece = std::move(*piece), .position = offset, .rotation = {}});
            shape = combine(parts);
        }
        if (!shape)
        {
            warnings.push_back(std::format("{}: {}; skipped", nameOf(entity), shape.error().message));
            continue;
        }
        addBody(entity, BodyDesc{.shape = std::move(*shape),
                                 .position = position,
                                 .rotation = world->rotation,
                                 .motion = MotionType::Static,
                                 .layer = layerOf(m_deps.layers, scene, entity, warnings),
                                 .friction = collider.friction,
                                 .restitution = collider.restitution,
                                 .sensor = collider.sensor,
                                 .userData = static_cast<std::uint64_t>(entt::to_integral(entity))});
    }

    // RigidBodies: their Colliders as one shape, each placed relative to the body.
    for (auto& [id, owner] : bodies)
    {
        const auto& [entity, colliderEntities] = owner;
        const RigidBody& rigidBody = registry.get<RigidBody>(entity);
        const std::optional<Math::Transform> world = worldOf(scene, entity);
        if (!world)
        {
            warnings.push_back(std::format("{}: its transform can't be used (a scale of 0?); skipped", nameOf(entity)));
            continue;
        }
        // A mesh stays a mesh only alone on a body that doesn't move by itself; otherwise it becomes a hull.
        const bool convex = rigidBody.motion == MotionType::Dynamic || colliderEntities.size() > 1;
        const XMVECTOR bodyPosition = loadVec3(world->position);
        const XMVECTOR bodyRotation = loadQuat(world->rotation);
        std::vector<Part> parts;
        for (const entt::entity colliderEntity : colliderEntities)
        {
            const std::optional<Math::Transform> colliderWorld = worldOf(scene, colliderEntity);
            if (!colliderWorld)
            {
                warnings.push_back(
                    std::format("{}: its transform can't be used (a scale of 0?); skipped", nameOf(colliderEntity)));
                continue;
            }
            if (registry.get<Collider>(colliderEntity).shape == ColliderShape::HeightField)
            {
                warnings.push_back(std::format("{}: a height field can only be static scenery (not under a "
                                               "RigidBody); left out",
                                               nameOf(colliderEntity)));
                continue;
            }
            Result<Piece> piece = pieceFor(registry.get<Collider>(colliderEntity), colliderWorld->scale, convex,
                                           meshFor(colliderEntity), nullptr);
            if (!piece)
            {
                // That part is left out; the body keeps the parts that work (as Unity ignores a broken collider).
                warnings.push_back(std::format("{}: {}", nameOf(colliderEntity), piece.error().message));
                continue;
            }
            // The piece's origin in the world, then in the body's frame.
            const XMVECTOR colliderRotation = loadQuat(colliderWorld->rotation);
            const XMVECTOR origin = DirectX::XMVectorAdd(
                loadVec3(colliderWorld->position), DirectX::XMVector3Rotate(loadVec3(piece->offset), colliderRotation));
            const Math::Vec3 position = storeVec3(
                DirectX::XMVector3InverseRotate(DirectX::XMVectorSubtract(origin, bodyPosition), bodyRotation));
            // XMQuaternionMultiply(a, b) is "a, then b": the collider's rotation, then the body's undone.
            const Math::Quat rotation = storeQuat(DirectX::XMQuaternionNormalize(
                DirectX::XMQuaternionMultiply(colliderRotation, DirectX::XMQuaternionInverse(bodyRotation))));
            parts.push_back(
                Part{.entity = colliderEntity, .piece = std::move(*piece), .position = position, .rotation = rotation});
        }
        if (parts.empty())
        {
            warnings.push_back(std::format("{}: its RigidBody has no usable Collider; skipped", nameOf(entity)));
            continue;
        }
        Result<ShapeDesc> shape = combine(parts);
        if (!shape)
        {
            warnings.push_back(std::format("{}: {}; skipped", nameOf(entity), shape.error().message));
            continue;
        }
        // The body's surface: its own Collider's, or its first child's.
        const Collider* surface = registry.try_get<Collider>(entity);
        if (surface == nullptr)
        {
            surface = &registry.get<Collider>(colliderEntities.front());
        }
        addBody(entity, BodyDesc{.shape = std::move(*shape),
                                 .position = world->position,
                                 .rotation = world->rotation,
                                 .motion = rigidBody.motion,
                                 .layer = layerOf(m_deps.layers, scene, entity, warnings),
                                 .friction = surface->friction,
                                 .restitution = surface->restitution,
                                 .mass = rigidBody.mass,
                                 .linearDamping = rigidBody.linearDamping,
                                 .angularDamping = rigidBody.angularDamping,
                                 .gravityScale = rigidBody.gravityScale,
                                 .sensor = surface->sensor,
                                 .allowSleep = rigidBody.allowSleep,
                                 .continuous = rigidBody.continuous,
                                 .userData = static_cast<std::uint64_t>(entt::to_integral(entity))});
    }
    const std::vector<Result<BodyId>> made = m_deps.world.createBodies(wanted);
    for (std::size_t i = 0; i < made.size(); ++i)
    {
        if (!made[i])
        {
            warnings.push_back(std::format("{}: no body: {}", nameOf(wantedBy[i]), made[i].error().message));
            continue;
        }
        m_bodies.push_back(Body{.entity = wantedBy[i], .id = *made[i], .motion = wanted[i].motion});
        m_bodyOf.try_emplace(wantedBy[i], *made[i]);
    }
    buildJoints(entities, warnings); // after the bodies they hold
    buildCharacters(entities, warnings);
    for (const std::string& warning : warnings)
    {
        MEOW2_LOG_WARN(m_deps.log, "Physics: {}", warning);
    }
    return warnings;
}

void PhysicsScene::step(float seconds)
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
        if (const std::optional<Math::Transform> world = worldOf(scene, body.entity))
        {
            m_deps.world.moveKinematic(body.id, world->position, world->rotation, seconds);
        }
    }
    m_deps.world.step(seconds);
    // Characters after the world: they stand on platforms where those are now.
    stepCharacters(seconds);
    // Dynamic bodies that moved write back to their entities: the new world pose, made local to the parent.
    for (const Body& body : m_bodies)
    {
        if (body.motion != MotionType::Dynamic || !registry.valid(body.entity) || !m_deps.world.isAwake(body.id))
        {
            continue;
        }
        writeBack(body.entity, m_deps.world.position(body.id), m_deps.world.rotation(body.id));
    }
    m_deps.transforms.update();
}

void PhysicsScene::writeBack(entt::entity entity, const Math::WorldPosition& position, const Math::Quat& rotation)
{
    auto& registry = m_deps.scene.registry();
    const auto* local = registry.try_get<Scene::LocalTransform>(entity);
    const std::optional<Math::Transform> world = worldOf(m_deps.scene, entity);
    if (local == nullptr || !world)
    {
        return;
    }
    const Math::Transform moved{.position = position, .rotation = rotation, .scale = world->scale};
    Math::Transform next = moved;
    if (const auto* parent = registry.try_get<Scene::Parent>(entity); parent != nullptr)
    {
        const auto* parentWorld = registry.try_get<Scene::WorldTransform>(parent->entity);
        if (parentWorld != nullptr)
        {
            // Row vectors: world = local × parentWorld, so local = world × parentWorld⁻¹.
            const DirectX::XMMATRIX parentMatrix = DirectX::XMLoadFloat4x4(&parentWorld->matrix);
            const DirectX::XMMATRIX localMatrix =
                DirectX::XMMatrixMultiply(Math::toMatrix(moved), DirectX::XMMatrixInverse(nullptr, parentMatrix));
            if (const std::optional<Math::Transform> split = Math::fromMatrix(localMatrix))
            {
                next = *split;
            }
        }
    }
    next.scale = local->value.scale; // physics never scales; keep exactly what was there
    m_deps.transforms.setLocal(entity, next);
}

void PhysicsScene::buildJoints(const std::unordered_set<entt::entity>* entities, std::vector<std::string>& warnings)
{
    const Scene::Scene& scene = m_deps.scene;
    const auto& registry = scene.registry();
    const auto nameOf = [&scene](entt::entity entity)
    {
        const auto* name = scene.registry().try_get<Scene::NameComponent>(entity);
        return name != nullptr && !name->name.empty() ? name->name : std::string{"an entity"};
    };
    // The body that moves an entity: its own, or its RigidBody owner's (a child Collider is part of that body).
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
    for (const entt::entity entity : entitiesWith<Joint>(registry, entities))
    {
        sorted.emplace_back(scene.idOf(entity).uuid(), entity);
    }
    std::ranges::sort(sorted, [](const auto& a, const auto& b) { return a.first < b.first; });
    constexpr float c_degrees = std::numbers::pi_v<float> / 180.0F;
    for (const auto& [id, entity] : sorted)
    {
        const Joint& joint = registry.get<Joint>(entity);
        const std::optional<BodyId> bodyA = bodyFor(entity);
        if (!bodyA)
        {
            warnings.push_back(
                std::format("{}: its Joint needs a body on it (a RigidBody, or a Collider); skipped", nameOf(entity)));
            continue;
        }
        std::optional<BodyId> bodyB;
        if (joint.connected != entt::null)
        {
            bodyB = registry.valid(joint.connected) ? bodyFor(joint.connected) : std::nullopt;
            if (!bodyB)
            {
                warnings.push_back(
                    std::format("{}: its Joint's connected entity has no body; skipped", nameOf(entity)));
                continue;
            }
        }
        const std::optional<Math::Transform> world = worldOf(scene, entity);
        if (!world)
        {
            continue;
        }
        // The anchor and axis from the entity's space to the world's, once, at build time.
        const XMVECTOR rotation = loadQuat(world->rotation);
        const XMVECTOR anchor =
            DirectX::XMVectorAdd(loadVec3(world->position),
                                 DirectX::XMVector3Rotate(loadVec3(multiply(joint.anchor, world->scale)), rotation));
        Math::WorldPosition anchorB = storeVec3(anchor);
        if (joint.type == JointType::Distance)
        {
            const std::optional<Math::Transform> other =
                joint.connected != entt::null ? worldOf(scene, joint.connected) : std::nullopt;
            anchorB = other ? storeVec3(DirectX::XMVectorAdd(
                                  loadVec3(other->position),
                                  DirectX::XMVector3Rotate(loadVec3(multiply(joint.connectedAnchor, other->scale)),
                                                           loadQuat(other->rotation))))
                            : joint.connectedAnchor; // to the world: a point in world space
        }
        const bool hinge = joint.type == JointType::Hinge;
        const float toUnits = hinge ? c_degrees : 1.0F; // hinge limits are degrees in the component
        Result<JointId> made = m_deps.world.createJoint(
            JointDesc{.type = joint.type,
                      .bodyA = *bodyA,
                      .bodyB = bodyB.value_or(BodyId{}),
                      .anchor = storeVec3(anchor),
                      .anchorB = anchorB,
                      .axis = storeVec3(DirectX::XMVector3Rotate(loadVec3(joint.axis), rotation)),
                      .limited = joint.limited,
                      .minLimit = joint.minLimit * toUnits,
                      .maxLimit = joint.maxLimit * toUnits});
        if (!made)
        {
            warnings.push_back(std::format("{}: no joint: {}", nameOf(entity), made.error().message));
            continue;
        }
        m_joints.push_back(MadeJoint{.entity = entity, .id = *made});
    }
}

void PhysicsScene::buildCharacters(const std::unordered_set<entt::entity>* entities, std::vector<std::string>& warnings)
{
    const Scene::Scene& scene = m_deps.scene;
    const auto& registry = scene.registry();
    std::vector<std::pair<Uuid, entt::entity>> sorted;
    for (const entt::entity entity : entitiesWith<CharacterController>(registry, entities))
    {
        sorted.emplace_back(scene.idOf(entity).uuid(), entity);
    }
    std::ranges::sort(sorted, [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [id, entity] : sorted)
    {
        const CharacterController& controller = registry.get<CharacterController>(entity);
        const std::optional<Math::Transform> world = worldOf(scene, entity);
        if (!world)
        {
            continue;
        }
        Result<CharacterId> made = m_deps.world.createCharacter(
            CharacterDesc{.height = controller.height,
                          .radius = controller.radius,
                          .position = world->position,
                          .maxSlope = controller.maxSlope * std::numbers::pi_v<float> / 180.0F,
                          .stepHeight = controller.stepHeight,
                          .userData = static_cast<std::uint64_t>(entt::to_integral(entity))});
        if (!made)
        {
            const auto* name = registry.try_get<Scene::NameComponent>(entity);
            warnings.push_back(std::format(
                "{}: no character: {}", name != nullptr ? name->name : std::string{"an entity"}, made.error().message));
            continue;
        }
        const auto* local = registry.try_get<Scene::LocalTransform>(entity);
        m_characters.push_back(Character{
            .entity = entity, .id = *made, .placed = local != nullptr ? local->value.position : Math::Vec3{}});
    }
}

void PhysicsScene::stepCharacters(float seconds)
{
    auto& registry = m_deps.scene.registry();
    const float gravity = m_deps.world.gravity().y;
    for (Character& character : m_characters)
    {
        if (!registry.valid(character.entity) || !registry.all_of<CharacterController>(character.entity))
        {
            continue;
        }
        const CharacterController& controller = registry.get<CharacterController>(character.entity);
        // Someone else moved the entity since the last step (a script's setPosition, the Inspector): a teleport. The
        // local position is compared, so a character under a moving parent isn't dragged along through walls.
        const auto* local = registry.try_get<Scene::LocalTransform>(character.entity);
        if (local != nullptr && !samePosition(local->value.position, character.placed))
        {
            if (const std::optional<Math::Transform> world = worldOf(m_deps.scene, character.entity))
            {
                m_deps.world.setCharacterPosition(character.id, world->position);
                character.fallSpeed = 0.0F;
            }
        }
        const GroundState ground = m_deps.world.characterGround(character.id);
        // Walking: the velocity asked for, or the input's direction on the ground at no more than the move speed.
        Math::Vec3 move{character.move.x, 0.0F, character.move.z};
        const float length = std::sqrt(move.x * move.x + move.z * move.z);
        if (!character.steered)
        {
            const float speed = controller.moveSpeed * std::min(length, 1.0F) / std::max(length, 1e-6F);
            move = {move.x * speed, 0.0F, move.z * speed};
        }
        // Falling and jumping: gravity is ours to add (characters aren't simulated). On the ground it stops falling,
        // and rides along with what it stands on.
        if (ground == GroundState::OnGround)
        {
            const Math::Vec3 platform = m_deps.world.characterGroundVelocity(character.id);
            move = {move.x + platform.x, 0.0F, move.z + platform.z};
            character.fallSpeed = character.jump ? controller.jumpSpeed : std::min(platform.y, 0.0F);
        }
        else
        {
            character.fallSpeed += gravity * seconds;
        }
        character.jump = false;
        m_deps.world.moveCharacter(character.id, Math::Vec3{move.x, character.fallSpeed, move.z}, seconds);
        // Facing where it walks (turning about Y only), as players expect; standing still keeps its facing, and
        // code that steers it turns it itself.
        Math::Quat facing = worldOf(m_deps.scene, character.entity).value_or(Math::Transform{}).rotation;
        if (!character.steered && length > 1e-3F)
        {
            const float yaw = std::atan2(character.move.x, character.move.z);
            facing = storeQuat(DirectX::XMQuaternionRotationRollPitchYaw(0.0F, yaw, 0.0F));
        }
        writeBack(character.entity, m_deps.world.characterPosition(character.id), facing);
        if (local != nullptr)
        {
            character.placed = registry.get<Scene::LocalTransform>(character.entity).value.position;
        }
    }
}

std::optional<CharacterId> PhysicsScene::characterOf(entt::entity entity) const
{
    const auto found =
        std::ranges::find_if(m_characters, [entity](const Character& character) { return character.entity == entity; });
    return found != m_characters.end() ? std::optional<CharacterId>{found->id} : std::nullopt;
}

void PhysicsScene::setCharacterInput(entt::entity entity, Math::Vec3 move, bool jump)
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

void PhysicsScene::setCharacterVelocity(entt::entity entity, Math::Vec3 velocity)
{
    if (const auto found = std::ranges::find(m_characters, entity, &Character::entity); found != m_characters.end())
    {
        found->move = velocity;
        found->steered = true;
    }
}

void PhysicsScene::jumpCharacter(entt::entity entity)
{
    if (const auto found = std::ranges::find(m_characters, entity, &Character::entity); found != m_characters.end())
    {
        found->jump = true;
    }
}

HeightMap heightMapFromImage(const Assets::Image& image, std::uint32_t maxSamples)
{
    if (image.width == 0 || image.height == 0)
    {
        return {};
    }
    const std::uint32_t count = std::max(4U, std::min({image.width, image.height, std::max(4U, maxSamples)}));
    HeightMap map{.sampleCount = count, .heights = {}};
    map.heights.reserve(std::size_t{count} * count);
    for (std::uint32_t z = 0; z < count; ++z)
    {
        // Nearest texel, so a picture of any size maps onto the whole grid (corner samples on corner texels).
        const std::uint32_t y = z * (image.height - 1) / (count - 1);
        for (std::uint32_t x = 0; x < count; ++x)
        {
            const std::uint32_t column = x * (image.width - 1) / (count - 1);
            const std::size_t at = (std::size_t{y} * image.width + column) * 4;
            map.heights.push_back(std::to_integer<std::uint8_t>(image.pixels[at]) / 255.0F);
        }
    }
    return map;
}

void PhysicsScene::teleport(entt::entity entity, const Math::WorldPosition& position, const Math::Quat& rotation)
{
    const auto* rigidBody = m_deps.scene.registry().try_get<RigidBody>(entity);
    const std::optional<BodyId> body = bodyOf(entity);
    if (body && rigidBody != nullptr && rigidBody->motion == MotionType::Dynamic)
    {
        m_deps.world.setTransform(*body, position, Math::normalize(rotation));
    }
}

std::optional<BodyId> PhysicsScene::bodyOf(entt::entity entity) const
{
    const auto found = m_bodyOf.find(entity);
    return found != m_bodyOf.end() ? std::optional<BodyId>{found->second} : std::nullopt;
}
} // namespace Meow2::Physics
