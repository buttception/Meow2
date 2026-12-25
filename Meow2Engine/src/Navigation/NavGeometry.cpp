/// @file
/// @brief Shapes for NavMesh from triangles and colliders (NavGeometry.h).

#include <Meow2/Core/Assert.h>
#include <Meow2/Navigation/NavGeometry.h>
#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Physics/CollisionMeshes.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <type_traits>
#include <utility>

namespace Meow2::Navigation
{
namespace
{
/// @brief FNV-1a over 32-bit words: enough to notice a change, not a security hash.
class Hash
{
public:
    void add(std::uint32_t word)
    {
        for (int shift = 0; shift < 32; shift += 8)
        {
            m_value = (m_value ^ ((word >> static_cast<unsigned>(shift)) & 0xFFU)) * 0x100000001B3ULL;
        }
    }

    void add(std::uint64_t value)
    {
        add(static_cast<std::uint32_t>(value));
        add(static_cast<std::uint32_t>(value >> 32U));
    }

    /// @brief Exact: any change counts.
    void add(float value)
    {
        add(std::bit_cast<std::uint32_t>(value));
    }

    /// @brief To about a millimetre, so the last bits, which differ between builds of the engine, don't count.
    void addRounded(float value)
    {
        add(static_cast<std::uint64_t>(std::llround(std::clamp(static_cast<double>(value), -1e9, 1e9) * 1024.0)));
    }

    void addRounded(const Math::Vec3& v)
    {
        addRounded(v.x);
        addRounded(v.y);
        addRounded(v.z);
    }

    [[nodiscard]] std::uint64_t value() const
    {
        return m_value;
    }

private:
    std::uint64_t m_value = 0xCBF29CE484222325ULL;
};

/// @brief Fills in a piece's bounds and hash.
NavPiece finish(NavPiece piece)
{
    piece.bounds = Math::aabbFromPoints(piece.vertices).value_or(Math::Aabb{});
    Hash hash;
    hash.add(static_cast<std::uint32_t>((piece.solid ? 1U : 0U) | (piece.walkable ? 2U : 0U)));
    for (const Math::Vec3& vertex : piece.vertices)
    {
        hash.addRounded(vertex);
    }
    for (const std::uint32_t index : piece.indices)
    {
        MEOW2_ASSERT(index < piece.vertices.size(), "a navigation triangle needs its vertices");
        hash.add(index);
    }
    piece.hash = hash.value();
    return piece;
}

/// @brief Triangles as pieces of nearby ones, so a tile looks only at those around it rather than at a whole level's
///        mesh.
void addTriangles(const std::vector<Math::Vec3>& vertices, const std::vector<std::uint32_t>& indices, bool walkable,
                  std::vector<NavPiece>& out)
{
    constexpr std::size_t c_fewIndices = 3 * 256;
    constexpr float c_groupSize = 8.0F;
    if (indices.size() <= c_fewIndices)
    {
        out.push_back(navTriangles(vertices, indices, walkable));
        return;
    }
    /// @brief One piece in the making. Plain data.
    struct Group
    {
        std::vector<Math::Vec3> vertices;
        std::vector<std::uint32_t> indices;
        std::map<std::uint32_t, std::uint32_t> renumbered; ///< The mesh's index → the group's.
    };
    std::map<std::pair<std::int64_t, std::int64_t>, Group> groups; // ordered, so the pieces always are
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3)
    {
        const Math::Vec3& a = vertices[indices[i]];
        const auto cell = [](float v)
        {
            return static_cast<std::int64_t>(std::floor(std::clamp(v, -1e8F, 1e8F) / c_groupSize));
        };
        Group& group = groups[{cell(a.z), cell(a.x)}];
        for (std::size_t c = 0; c < 3; ++c)
        {
            const std::uint32_t index = indices[i + c];
            const auto [found, added] =
                group.renumbered.try_emplace(index, static_cast<std::uint32_t>(group.vertices.size()));
            if (added)
            {
                group.vertices.push_back(vertices[index]);
            }
            group.indices.push_back(found->second);
        }
    }
    for (auto& [cell, group] : groups)
    {
        out.push_back(navTriangles(std::move(group.vertices), std::move(group.indices), walkable));
    }
}

std::optional<Math::Transform> worldOf(const Scene::Scene& scene, entt::entity entity)
{
    const auto* world = scene.registry().try_get<Scene::WorldTransform>(entity);
    return world != nullptr ? Math::fromMatrix(DirectX::XMLoadFloat4x4(&world->matrix)) : std::nullopt;
}

Math::Vec3 place(const Math::Transform& at, const Math::Vec3& offset)
{
    using namespace DirectX;
    Math::Vec3 out;
    XMStoreFloat3(&out, XMVectorAdd(XMVector3Rotate(XMLoadFloat3(&offset), XMLoadFloat4(&at.rotation)),
                                    XMLoadFloat3(&at.position)));
    return out;
}

Math::Vec3 multiply(const Math::Vec3& a, const Math::Vec3& b)
{
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}

/// @brief A convex outline on the ground as a wall: from well under the ground to well above an agent's head.
NavPiece wall(std::span<const Math::Vec2> outline, float cellSize)
{
    const float height = cellSize * 8.0F;
    std::vector<Math::Vec3> vertices;
    std::vector<std::uint32_t> indices;
    const auto count = static_cast<std::uint32_t>(outline.size());
    for (const Math::Vec2& point : outline)
    {
        vertices.push_back({point.x, -height, point.y});
        vertices.push_back({point.x, height * 2.0F, point.y});
    }
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const std::uint32_t next = (i + 1) % count;
        indices.insert(indices.end(), {i * 2, i * 2 + 1, next * 2, next * 2, i * 2 + 1, next * 2 + 1});
        if (i >= 1 && i + 1 < count)
        {
            indices.insert(indices.end(), {0, i * 2, i * 2 + 2, 1, i * 2 + 1, i * 2 + 3});
        }
    }
    return navSolid(std::move(vertices), std::move(indices), false);
}

/// @brief The convex hull of points, counter-clockwise (Andrew's monotone chain).
std::vector<Math::Vec2> hullOf(std::vector<Math::Vec2> points)
{
    std::ranges::sort(points,
                      [](const Math::Vec2& a, const Math::Vec2& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
    std::vector<Math::Vec2> hull;
    const auto turn = [](const Math::Vec2& a, const Math::Vec2& b, const Math::Vec2& c)
    {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    };
    for (int side = 0; side < 2; ++side)
    {
        const std::size_t start = hull.size();
        for (const Math::Vec2& point : points)
        {
            while (hull.size() >= start + 2 && turn(hull[hull.size() - 2], hull.back(), point) <= 0.0F)
            {
                hull.pop_back();
            }
            hull.push_back(point);
        }
        if (!hull.empty())
        {
            hull.pop_back(); // the other side begins with it
        }
        std::ranges::reverse(points);
    }
    return hull;
}

/// @brief A Collider2D's walls.
std::vector<NavPiece> walls(const Scene::Scene& scene, entt::entity entity, float cellSize,
                            const NavGeometrySource& source)
{
    using Physics2D::ColliderShape2D;
    std::vector<NavPiece> pieces;
    const auto* world = scene.registry().try_get<Scene::WorldTransform>(entity);
    if (world == nullptr)
    {
        return pieces;
    }
    const auto& collider = scene.registry().get<Physics2D::Collider2D>(entity);
    const Math::Mat4& m = world->matrix;
    // Row vectors: a point's X follows the first row, its Y the second. Seen from the front, whatever its turn.
    const auto at = [&](float x, float y)
    {
        x += collider.offsetX;
        y += collider.offsetY;
        return Math::Vec2{x * m._11 + y * m._21 + m._41, x * m._12 + y * m._22 + m._42};
    };
    const float scaleX = std::hypot(m._11, m._12, m._13);
    const float scaleY = std::hypot(m._21, m._22, m._23);
    if (scaleX < 1e-6F || scaleY < 1e-6F)
    {
        return pieces;
    }
    const auto add = [&](std::vector<Math::Vec2> outline)
    {
        outline = hullOf(std::move(outline));
        if (outline.size() >= 3)
        {
            pieces.push_back(wall(outline, cellSize));
        }
    };
    const auto addRound = [&](std::span<const Math::Vec2> centres, float radius)
    {
        constexpr int c_sides = 16;
        // Around, not inside, the circle: its corners are pushed out so its sides touch it.
        const float reach = radius / std::cos(std::numbers::pi_v<float> / c_sides);
        std::vector<Math::Vec2> outline;
        for (const Math::Vec2& centre : centres)
        {
            for (int i = 0; i < c_sides; ++i)
            {
                const float angle = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i) / c_sides;
                outline.push_back({centre.x + std::cos(angle) * reach, centre.y + std::sin(angle) * reach});
            }
        }
        add(std::move(outline));
    };
    switch (collider.shape)
    {
        case ColliderShape2D::Box:
        {
            const float x = collider.width * 0.5F;
            const float y = collider.height * 0.5F;
            add({at(-x, -y), at(x, -y), at(x, y), at(-x, y)});
            break;
        }
        case ColliderShape2D::Circle:
            addRound(std::array{at(0.0F, 0.0F)}, collider.radius * std::max(scaleX, scaleY));
            break;
        case ColliderShape2D::Capsule:
        {
            const float radius = collider.radius * scaleX;
            const float half = std::max(collider.height * 0.5F - radius / scaleY, 0.0F);
            addRound(std::array{at(0.0F, -half), at(0.0F, half)}, radius);
            break;
        }
        case ColliderShape2D::Polygon:
        {
            std::vector<Math::Vec2> points;
            for (std::size_t i = 0; i + 1 < collider.points.size(); i += 2)
            {
                points.push_back(at(collider.points[i], collider.points[i + 1]));
            }
            add(std::move(points));
            break;
        }
        case ColliderShape2D::Chain:
        {
            const std::size_t count = collider.points.size() / 2;
            for (std::size_t i = 0; i + (collider.loop ? 0U : 1U) < count; ++i)
            {
                const std::size_t next = (i + 1) % count;
                const Math::Vec2 a = at(collider.points[i * 2], collider.points[i * 2 + 1]);
                const Math::Vec2 b = at(collider.points[next * 2], collider.points[next * 2 + 1]);
                const float length = std::hypot(b.x - a.x, b.y - a.y);
                if (length < 1e-6F)
                {
                    continue;
                }
                // A line has no width: a thin wall along it.
                const float half = cellSize * 0.25F / length;
                const Math::Vec2 side{-(b.y - a.y) * half, (b.x - a.x) * half};
                add({{a.x + side.x, a.y + side.y},
                     {b.x + side.x, b.y + side.y},
                     {b.x - side.x, b.y - side.y},
                     {a.x - side.x, a.y - side.y}});
            }
            break;
        }
        case ColliderShape2D::Tilemap:
        {
            const std::optional<Physics2D::TileGrid> grid =
                source.tilesOf ? source.tilesOf(scene, entity) : std::nullopt;
            if (!grid)
            {
                break;
            }
            const auto solid = [&grid](std::int32_t column, std::int32_t row)
            {
                const auto index = static_cast<std::size_t>(row) * static_cast<std::size_t>(grid->width) +
                                   static_cast<std::size_t>(column);
                return index < grid->solid.size() && grid->solid[index] != 0;
            };
            // Runs of cells along each row, joined with the same run of the rows below.
            std::vector<std::uint8_t> used(static_cast<std::size_t>(std::max(grid->width, 0)) *
                                               static_cast<std::size_t>(std::max(grid->height, 0)),
                                           0);
            const auto usedAt = [&](std::int32_t column, std::int32_t row) -> std::uint8_t&
            {
                return used[static_cast<std::size_t>(row) * static_cast<std::size_t>(grid->width) +
                            static_cast<std::size_t>(column)];
            };
            for (std::int32_t row = 0; row < grid->height; ++row)
            {
                for (std::int32_t column = 0; column < grid->width; ++column)
                {
                    if (!solid(column, row) || usedAt(column, row) != 0)
                    {
                        continue;
                    }
                    std::int32_t right = column;
                    while (right < grid->width && solid(right, row) && usedAt(right, row) == 0)
                    {
                        ++right;
                    }
                    std::int32_t bottom = row;
                    const auto whole = [&](std::int32_t r)
                    {
                        for (std::int32_t c = column; c < right; ++c)
                        {
                            if (!solid(c, r) || usedAt(c, r) != 0)
                            {
                                return false;
                            }
                        }
                        return true;
                    };
                    while (bottom < grid->height && whole(bottom))
                    {
                        for (std::int32_t c = column; c < right; ++c)
                        {
                            usedAt(c, bottom) = 1;
                        }
                        ++bottom;
                    }
                    const float left = static_cast<float>(column) * grid->cellSize;
                    const float top = -static_cast<float>(row) * grid->cellSize;
                    const float farX = static_cast<float>(right) * grid->cellSize;
                    const float farY = -static_cast<float>(bottom) * grid->cellSize;
                    add({at(left, top), at(farX, top), at(farX, farY), at(left, farY)});
                }
            }
            break;
        }
    }
    return pieces;
}

/// @brief Whether an entity or one above it has a component.
template <typename T>
bool isUnder(const Scene::Scene& scene, entt::entity entity)
{
    const auto& registry = scene.registry();
    for (entt::entity at = entity; at != entt::null && registry.valid(at);)
    {
        if (registry.all_of<T>(at))
        {
            return true;
        }
        const auto* parent = registry.try_get<Scene::Parent>(at);
        at = parent != nullptr ? parent->entity : entt::null;
    }
    return false;
}

/// @brief The nearest NavObstacle at or above an entity.
const NavObstacle* obstacleOf(const Scene::Scene& scene, entt::entity entity)
{
    const auto& registry = scene.registry();
    for (entt::entity at = entity; at != entt::null && registry.valid(at);)
    {
        if (const auto* obstacle = registry.try_get<NavObstacle>(at))
        {
            return obstacle;
        }
        const auto* parent = registry.try_get<Scene::Parent>(at);
        at = parent != nullptr ? parent->entity : entt::null;
    }
    return nullptr;
}
} // namespace

NavPiece navTriangles(std::vector<Math::Vec3> vertices, std::vector<std::uint32_t> indices, bool walkable)
{
    return finish(
        {.vertices = std::move(vertices), .indices = std::move(indices), .solid = false, .walkable = walkable});
}

NavPiece navSolid(std::vector<Math::Vec3> vertices, std::vector<std::uint32_t> indices, bool walkable)
{
    using namespace DirectX;
    XMVECTOR centre = XMVectorZero();
    for (const Math::Vec3& vertex : vertices)
    {
        centre = XMVectorAdd(centre, XMLoadFloat3(&vertex));
    }
    centre = XMVectorScale(centre, 1.0F / static_cast<float>(std::max<std::size_t>(vertices.size(), 1)));
    // Fronts outwards: a mirrored shape's are the other way round, and only an upward front can be walked on.
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3)
    {
        const XMVECTOR a = XMLoadFloat3(&vertices[indices[i]]);
        const XMVECTOR b = XMLoadFloat3(&vertices[indices[i + 1]]);
        const XMVECTOR c = XMLoadFloat3(&vertices[indices[i + 2]]);
        const XMVECTOR normal = XMVector3Cross(XMVectorSubtract(b, a), XMVectorSubtract(c, a));
        if (XMVectorGetX(XMVector3Dot(normal, XMVectorSubtract(a, centre))) < 0.0F)
        {
            std::swap(indices[i + 1], indices[i + 2]);
        }
    }
    return finish(
        {.vertices = std::move(vertices), .indices = std::move(indices), .solid = true, .walkable = walkable});
}

NavPiece navBox(const Math::Transform& at, const Math::Vec3& size, bool walkable)
{
    std::vector<Math::Vec3> corners;
    for (int i = 0; i < 8; ++i)
    {
        const Math::Vec3 corner{(i & 1) != 0 ? 0.5F : -0.5F, (i & 2) != 0 ? 0.5F : -0.5F, (i & 4) != 0 ? 0.5F : -0.5F};
        corners.push_back(place(at, multiply(multiply(corner, size), at.scale)));
    }
    return navSolid(std::move(corners), {0, 1, 2, 2, 1, 3, 4, 6, 5, 5, 6, 7, 0, 2, 4, 4, 2, 6,
                                         1, 5, 3, 3, 5, 7, 2, 3, 6, 6, 3, 7, 0, 4, 1, 1, 4, 5},
                    walkable);
}

NavPiece navCapsule(const Math::Transform& at, float radius, float halfHeight, bool walkable)
{
    constexpr std::uint32_t c_sides = 16;
    constexpr std::uint32_t c_rings = 8; // an even number: half of them around each end
    std::vector<Math::Vec3> vertices;
    for (std::uint32_t ring = 0; ring <= c_rings; ++ring)
    {
        const float down = std::numbers::pi_v<float> * static_cast<float>(ring) / c_rings;
        // The middle ring twice would make the straight part; stretching its two halves apart does too.
        for (int half = 0; half < (ring == c_rings / 2 ? 2 : 1); ++half)
        {
            const bool upper = ring < c_rings / 2 || (ring == c_rings / 2 && half == 0);
            const float y = std::cos(down) * radius + (upper ? halfHeight : -halfHeight);
            for (std::uint32_t side = 0; side < c_sides; ++side)
            {
                const float around = 2.0F * std::numbers::pi_v<float> * static_cast<float>(side) / c_sides;
                const float reach = std::sin(down) * radius;
                vertices.push_back(place(at, {std::cos(around) * reach, y, std::sin(around) * reach}));
            }
        }
    }
    std::vector<std::uint32_t> indices;
    for (std::uint32_t ring = 0; ring + 1 < c_rings + 2; ++ring)
    {
        for (std::uint32_t side = 0; side < c_sides; ++side)
        {
            const std::uint32_t a = ring * c_sides + side;
            const std::uint32_t b = ring * c_sides + (side + 1) % c_sides;
            indices.insert(indices.end(), {a, b, a + c_sides, a + c_sides, b, b + c_sides});
        }
    }
    return navSolid(std::move(vertices), std::move(indices), walkable);
}

NavMeshSettings flatSettings(const NavMeshSettings& settings) noexcept
{
    NavMeshSettings flat = settings;
    flat.agentHeight = settings.cellSize * 8.0F;
    flat.stepHeight = 0.0F;
    flat.maxSlope = 45.0F;
    return flat;
}

NavPiece flatGround(std::span<const NavPiece> pieces, std::span<const NavConnection> connections, float margin)
{
    std::vector<Math::Vec3> points;
    for (const NavPiece& piece : pieces)
    {
        const Math::MinMax corners = Math::toMinMax(piece.bounds);
        points.push_back(corners.min);
        points.push_back(corners.max);
    }
    for (const NavConnection& connection : connections)
    {
        points.push_back(connection.start);
        points.push_back(connection.end);
    }
    const Math::MinMax around = Math::toMinMax(Math::aabbFromPoints(points).value_or(Math::Aabb{}));
    constexpr float c_step = 8.0F;
    const float reach = std::max(margin, 0.0F);
    const float left = std::floor((around.min.x - reach) / c_step) * c_step;
    const float near = std::floor((around.min.z - reach) / c_step) * c_step;
    const float right = std::ceil((around.max.x + reach) / c_step) * c_step;
    const float far = std::ceil((around.max.z + reach) / c_step) * c_step;
    return navTriangles({{left, 0, near}, {left, 0, far}, {right, 0, far}, {right, 0, near}}, {0, 1, 2, 0, 2, 3});
}

NavRole navRoleOf(const Scene::Scene& scene, entt::entity entity)
{
    const auto& registry = scene.registry();
    NavRole role;
    bool character = false;
    if (Scene::is2D(scene))
    {
        const auto* collider = registry.try_get<Physics2D::Collider2D>(entity);
        role.blocks = collider != nullptr && !collider->sensor && !collider->oneWay;
        role.moving = role.blocks && isUnder<Physics2D::RigidBody2D>(scene, entity);
        character = role.blocks && isUnder<Physics2D::CharacterController2D>(scene, entity);
    }
    else
    {
        const auto* collider = registry.try_get<Physics::Collider>(entity);
        role.blocks = collider != nullptr && !collider->sensor;
        role.moving = role.blocks && isUnder<Physics::RigidBody>(scene, entity);
        character = role.blocks && isUnder<Physics::CharacterController>(scene, entity);
    }
    if (!role.blocks)
    {
        return role;
    }
    const NavObstacle* obstacle = obstacleOf(scene, entity);
    role.walkable = obstacle == nullptr;
    role.blocks =
        !character && !isUnder<NavAgent>(scene, entity) && (obstacle != nullptr ? obstacle->enabled : !role.moving);
    return role;
}

std::uint64_t navFingerprint(const Scene::Scene& scene, entt::entity entity, const NavGeometrySource& source)
{
    const auto& registry = scene.registry();
    Hash hash;
    if (const auto* world = registry.try_get<Scene::WorldTransform>(entity))
    {
        for (const auto& row : world->matrix.m)
        {
            for (const float value : row)
            {
                hash.add(value);
            }
        }
    }
    if (!Scene::is2D(scene))
    {
        if (const auto* c = registry.try_get<Physics::Collider>(entity))
        {
            hash.add(static_cast<std::uint32_t>(c->shape));
            for (const float value :
                 {c->center.x, c->center.y, c->center.z, c->size.x, c->size.y, c->size.z, c->radius, c->height})
            {
                hash.add(value);
            }
            hash.add(c->heightMap.uuid().high());
            hash.add(c->heightMap.uuid().low());
            const std::optional<AssetId> mesh =
                c->shape == Physics::ColliderShape::Mesh && source.meshOf ? source.meshOf(scene, entity) : std::nullopt;
            hash.add(mesh ? mesh->uuid().high() : 0);
            hash.add(mesh ? mesh->uuid().low() : 0);
        }
        return hash.value();
    }
    if (const auto* c = registry.try_get<Physics2D::Collider2D>(entity))
    {
        hash.add(static_cast<std::uint32_t>(c->shape));
        hash.add(static_cast<std::uint32_t>(c->loop ? 1U : 0U));
        for (const float value : {c->offsetX, c->offsetY, c->width, c->height, c->radius})
        {
            hash.add(value);
        }
        for (const float value : c->points)
        {
            hash.add(value);
        }
        if (c->shape == Physics2D::ColliderShape2D::Tilemap && source.tilesOf)
        {
            if (const std::optional<Physics2D::TileGrid> grid = source.tilesOf(scene, entity))
            {
                hash.add(static_cast<std::uint32_t>(grid->width));
                hash.add(static_cast<std::uint32_t>(grid->height));
                hash.add(grid->cellSize);
                for (const std::uint8_t cell : grid->solid)
                {
                    hash.add(std::uint32_t{cell});
                }
            }
        }
    }
    return hash.value();
}

std::vector<NavPiece> navPieces(const Scene::Scene& scene, entt::entity entity, bool walkable, float cellSize,
                                const NavGeometrySource& source)
{
    using Physics::ColliderShape;
    if (Scene::is2D(scene))
    {
        return walls(scene, entity, cellSize, source);
    }
    std::vector<NavPiece> pieces;
    const std::optional<Math::Transform> world = worldOf(scene, entity);
    if (!world)
    {
        return pieces;
    }
    const auto& collider = scene.registry().get<Physics::Collider>(entity);
    const Math::Vec3& scale = world->scale;
    Math::Transform at = *world;
    at.position = place(*world, multiply(collider.center, scale)); // sizes as PhysicsScene takes them
    switch (collider.shape)
    {
        case ColliderShape::Box:
            pieces.push_back(navBox(at, collider.size, walkable));
            break;
        case ColliderShape::Sphere:
            pieces.push_back(
                navCapsule(at, collider.radius * std::max({std::abs(scale.x), std::abs(scale.y), std::abs(scale.z)}),
                           0.0F, walkable));
            break;
        case ColliderShape::Capsule:
        {
            const float radius = collider.radius * std::max(std::abs(scale.x), std::abs(scale.z));
            pieces.push_back(
                navCapsule(at, radius, std::max(collider.height * std::abs(scale.y) * 0.5F - radius, 0.0F), walkable));
            break;
        }
        case ColliderShape::Mesh:
        {
            const std::optional<AssetId> id = source.meshOf ? source.meshOf(scene, entity) : std::nullopt;
            const Physics::CollisionMesh* mesh = id && source.meshes != nullptr ? source.meshes->find(*id) : nullptr;
            if (mesh == nullptr)
            {
                break;
            }
            std::vector<Math::Vec3> vertices;
            vertices.reserve(mesh->positions.size());
            for (const Math::Vec3& position : mesh->positions)
            {
                vertices.push_back(place(at, multiply(position, scale)));
            }
            std::vector<std::uint32_t> indices = mesh->indices;
            indices.resize(indices.size() / 3 * 3);
            // A mirrored mesh's fronts face the other way.
            if (scale.x * scale.y * scale.z < 0.0F)
            {
                for (std::size_t i = 0; i < indices.size(); i += 3)
                {
                    std::swap(indices[i + 1], indices[i + 2]);
                }
            }
            addTriangles(vertices, indices, walkable, pieces);
            break;
        }
        case ColliderShape::HeightField:
        {
            const std::optional<Physics::HeightMap> map =
                source.heightMapOf ? source.heightMapOf(collider.heightMap) : std::nullopt;
            if (!map || map->sampleCount < 2 || map->heights.size() < std::size_t{map->sampleCount} * map->sampleCount)
            {
                break;
            }
            const std::uint32_t count = map->sampleCount;
            const Math::Vec3 size = multiply(collider.size, scale);
            std::vector<Math::Vec3> vertices;
            for (std::uint32_t z = 0; z < count; ++z)
            {
                for (std::uint32_t x = 0; x < count; ++x)
                {
                    const auto along = [count](std::uint32_t i)
                    {
                        return static_cast<float>(i) / static_cast<float>(count - 1) - 0.5F;
                    };
                    vertices.push_back(
                        place(at, {along(x) * std::abs(size.x), map->heights[std::size_t{z} * count + x] * size.y,
                                   along(z) * std::abs(size.z)}));
                }
            }
            std::vector<std::uint32_t> indices;
            for (std::uint32_t z = 0; z + 1 < count; ++z)
            {
                for (std::uint32_t x = 0; x + 1 < count; ++x)
                {
                    const std::uint32_t i = z * count + x;
                    indices.insert(indices.end(), {i, i + count, i + 1, i + 1, i + count, i + count + 1});
                }
            }
            addTriangles(vertices, indices, walkable, pieces);
            break;
        }
    }
    return pieces;
}

std::uint64_t navSourceHash(const NavMeshSettings& settings, std::span<const NavPiece> pieces,
                            std::span<const NavConnection> connections)
{
    Hash hash;
    for (const float value :
         {settings.agentRadius, settings.agentHeight, settings.maxSlope, settings.stepHeight, settings.cellSize})
    {
        hash.add(value);
    }
    for (const NavPiece& piece : pieces)
    {
        hash.add(piece.hash);
    }
    for (const NavConnection& connection : connections)
    {
        hash.addRounded(connection.start);
        hash.addRounded(connection.end);
        hash.addRounded(connection.radius);
        hash.add(static_cast<std::uint32_t>(connection.bidirectional ? 1U : 0U));
    }
    return hash.value();
}
} // namespace Meow2::Navigation
