/// @file
/// @brief Tests for NavGeometry: which colliders become part of a navigation mesh, and as what. The shapes need no
///        navigation library; the paths over them do.

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Navigation/NavGeometry.h>
#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Physics/CollisionMeshes.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <memory>
#include <memory_resource>
#include <optional>
#include <string_view>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Navigation;
using Math::Vec3;

class NavGeometryBase : public ::testing::Test
{
protected:
    void SetUp() override
    {
        Scene::registerSceneComponents(m_components);
        Physics::registerPhysicsComponents(m_components);
        Physics2D::registerPhysics2DComponents(m_components);
        registerNavigationComponents(m_components);
        m_components.registerAll(m_scene);
        m_source.meshes = &m_meshes;
        m_source.meshOf = [this](const Scene::Scene&, entt::entity)
        {
            return std::optional{m_mesh};
        };
        m_source.heightMapOf = [](AssetId) -> std::optional<Physics::HeightMap>
        {
            // Flat, but for one raised corner.
            std::vector<float> heights(16, 0.0F);
            heights[15] = 1.0F;
            return Physics::HeightMap{.sampleCount = 4, .heights = heights};
        };
        m_source.tilesOf = [this](const Scene::Scene&, entt::entity)
        {
            return m_tiles;
        };
    }

    entt::entity make(std::string_view name, const Math::Transform& local = {}, entt::entity parent = entt::null)
    {
        const entt::entity entity = m_scene.create(name);
        m_transforms.add(entity, local, parent);
        return entity;
    }

    /// @brief A collider's pieces after bringing the world matrices up to date.
    std::vector<NavPiece> piecesOf(entt::entity entity)
    {
        m_transforms.update();
        const NavRole role = navRoleOf(m_scene, entity);
        return role.blocks ? navPieces(m_scene, entity, role.walkable, 0.15F, m_source) : std::vector<NavPiece>{};
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    UuidGenerator m_ids;
    Scene::ComponentRegistry m_components;
    Scene::Scene m_scene{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy m_transforms{m_scene, m_jobs};
    Physics::CollisionMeshes m_meshes;
    AssetId m_mesh{m_ids.next(IdKind::Asset)};
    std::optional<Physics2D::TileGrid> m_tiles;
    NavGeometrySource m_source;
};

class NavGeometry : public NavGeometryBase
{
};

class NavGeometry2D : public NavGeometryBase
{
protected:
    void SetUp() override
    {
        NavGeometryBase::SetUp();
        Scene::setEnvironment(m_scene, {.mode = Scene::SceneMode::TwoD});
    }
};

TEST_F(NavGeometry, TakesStaticColliders)
{
    using Physics::Collider;
    using Physics::ColliderShape;
    auto& registry = m_scene.registry();

    // Placed and scaled as physics does it.
    const entt::entity parent = make("Parent", {.position = {10, 0, 0}, .rotation = {}, .scale = {2, 2, 2}});
    const entt::entity box = make("Box", {.position = {1, 0, 0}, .rotation = {}}, parent);
    registry.emplace<Collider>(box, Collider{.center = {0, 1, 0}, .size = {1, 2, 3}});
    const std::vector<NavPiece> boxes = piecesOf(box);
    ASSERT_EQ(boxes.size(), 1U);
    EXPECT_TRUE(boxes[0].solid);
    EXPECT_TRUE(boxes[0].walkable);
    EXPECT_NEAR(boxes[0].bounds.center.x, 12.0F, 1e-4F);
    EXPECT_NEAR(boxes[0].bounds.center.y, 2.0F, 1e-4F);
    EXPECT_NEAR(boxes[0].bounds.extents.z, 3.0F, 1e-4F);

    const entt::entity capsule = make("Capsule");
    registry.emplace<Collider>(capsule, Collider{.shape = ColliderShape::Capsule, .radius = 0.5F, .height = 3.0F});
    const std::vector<NavPiece> capsules = piecesOf(capsule);
    ASSERT_EQ(capsules.size(), 1U);
    EXPECT_NEAR(capsules[0].bounds.extents.y, 1.5F, 1e-3F);
    EXPECT_NEAR(capsules[0].bounds.extents.x, 0.5F, 1e-3F);

    // A mirrored mesh still has its front up.
    m_meshes.add(m_mesh, {.positions = {{0, 0, 0}, {0, 0, 1}, {1, 0, 0}}, .indices = {0, 1, 2}});
    const auto upwards = [](const NavPiece& piece)
    {
        const Vec3& a = piece.vertices[piece.indices[0]];
        const Vec3& b = piece.vertices[piece.indices[1]];
        const Vec3& c = piece.vertices[piece.indices[2]];
        return (b.z - a.z) * (c.x - a.x) - (b.x - a.x) * (c.z - a.z) > 0.0F;
    };
    for (const float mirror : {1.0F, -1.0F})
    {
        const entt::entity mesh = make("Mesh", {.position = {}, .rotation = {}, .scale = {mirror, 1, 1}});
        registry.emplace<Collider>(mesh, Collider{.shape = ColliderShape::Mesh});
        const std::vector<NavPiece> meshes = piecesOf(mesh);
        ASSERT_EQ(meshes.size(), 1U);
        EXPECT_FALSE(meshes[0].solid);
        EXPECT_TRUE(upwards(meshes[0])) << mirror;
    }

    const entt::entity terrain = make("Terrain");
    registry.emplace<Collider>(terrain, Collider{.shape = ColliderShape::HeightField, .size = {30, 5, 30}});
    const std::vector<NavPiece> fields = piecesOf(terrain);
    ASSERT_EQ(fields.size(), 1U);
    EXPECT_TRUE(upwards(fields[0]));
    EXPECT_NEAR(fields[0].vertices[15].y, 5.0F, 1e-4F);
    EXPECT_NEAR(fields[0].vertices[15].x, 15.0F, 1e-4F);
    EXPECT_NEAR(fields[0].vertices[0].y, 0.0F, 1e-4F);

    // What moves doesn't count, unless it's an obstacle; sensors, characters and agents never do.
    const entt::entity crate = make("Crate");
    registry.emplace<Physics::RigidBody>(crate);
    const entt::entity lid = make("Lid", {}, crate);
    registry.emplace<Collider>(lid);
    EXPECT_FALSE(navRoleOf(m_scene, lid).blocks);
    registry.emplace<NavObstacle>(crate);
    EXPECT_TRUE(navRoleOf(m_scene, lid).blocks);
    EXPECT_TRUE(navRoleOf(m_scene, lid).moving);
    EXPECT_FALSE(navRoleOf(m_scene, lid).walkable) << "nobody walks over an obstacle";
    registry.get<NavObstacle>(crate).enabled = false;
    EXPECT_FALSE(navRoleOf(m_scene, lid).blocks);
    registry.emplace<NavObstacle>(box).enabled = false;
    EXPECT_FALSE(navRoleOf(m_scene, box).blocks) << "a static collider can be left out";
    registry.get<Collider>(capsule).sensor = true;
    EXPECT_FALSE(navRoleOf(m_scene, capsule).blocks);
    const entt::entity guard = make("Guard");
    registry.emplace<Collider>(guard);
    registry.emplace<NavAgent>(guard);
    EXPECT_FALSE(navRoleOf(m_scene, guard).blocks);

    // The fingerprint follows the transform and the shape.
    const std::uint64_t before = navFingerprint(m_scene, box, m_source);
    EXPECT_EQ(before, navFingerprint(m_scene, box, m_source));
    registry.get<Collider>(box).size.x = 1.5F;
    const std::uint64_t resized = navFingerprint(m_scene, box, m_source);
    EXPECT_NE(before, resized);
    m_transforms.setLocal(box, {.position = {2, 0, 0}, .rotation = {}});
    m_transforms.update();
    EXPECT_NE(resized, navFingerprint(m_scene, box, m_source));
}

TEST_F(NavGeometry2D, LaysTheLevelFlat)
{
    using Physics2D::Collider2D;
    using Physics2D::ColliderShape2D;
    auto& registry = m_scene.registry();
    std::vector<NavPiece> level;
    const auto add = [&](const Math::Transform& at, const Collider2D& collider)
    {
        const entt::entity entity = make("Wall", at);
        registry.emplace<Collider2D>(entity, collider);
        const std::vector<NavPiece> pieces = piecesOf(entity);
        level.insert(level.end(), pieces.begin(), pieces.end());
        return pieces;
    };

    // A wall along X, at y = 0, standing at z = 0 of the mesh; turned by 90 degrees it's along Y.
    const auto wall = add({}, {.width = 20.0F, .height = 1.0F});
    ASSERT_EQ(wall.size(), 1U);
    EXPECT_TRUE(wall[0].solid);
    EXPECT_FALSE(wall[0].walkable);
    EXPECT_NEAR(wall[0].bounds.extents.x, 10.0F, 1e-3F);
    EXPECT_NEAR(wall[0].bounds.extents.z, 0.5F, 1e-3F);
    const auto turned = add({.position = {10, 5, 0}, .rotation = Math::fromEuler({0, 0, Math::toRadians(90.0F)})},
                            {.width = 10.0F, .height = 1.0F});
    EXPECT_NEAR(turned[0].bounds.extents.z, 5.0F, 1e-3F);

    const auto circle =
        add({.position = {-5, 6, 0}, .rotation = {}}, {.shape = ColliderShape2D::Circle, .radius = 1.0F});
    EXPECT_NEAR(circle[0].bounds.extents.x, 1.0F, 0.03F);
    const auto capsule = add({.position = {0, 6, 0}, .rotation = {}},
                             {.shape = ColliderShape2D::Capsule, .height = 4.0F, .radius = 0.5F});
    EXPECT_NEAR(capsule[0].bounds.extents.z, 2.0F, 0.03F);
    EXPECT_EQ(
        add({.position = {5, 6, 0}, .rotation = {}}, {.shape = ColliderShape2D::Polygon, .points = {0, 0, 1, 0, 0, 1}})
            .size(),
        1U);
    EXPECT_EQ(
        add({.position = {-9, 8, 0}, .rotation = {}}, {.shape = ColliderShape2D::Chain, .points = {0, 0, 1, 0, 1, 1}})
            .size(),
        2U)
        << "a wall per segment";

    // An L of tiles: two rectangles. Rows go down from the entity.
    m_tiles = Physics2D::TileGrid{.width = 3, .height = 3, .cellSize = 1.0F, .solid = {1, 0, 0, 1, 0, 0, 1, 1, 1}};
    const auto tiles = add({.position = {4, 12, 0}, .rotation = {}}, {.shape = ColliderShape2D::Tilemap});
    ASSERT_EQ(tiles.size(), 2U);
    EXPECT_NEAR(tiles[0].bounds.center.x, 4.5F, 1e-3F);
    EXPECT_NEAR(tiles[0].bounds.center.z, 10.5F, 1e-3F);
    EXPECT_NEAR(tiles[0].bounds.extents.z, 1.5F, 1e-3F);

    const entt::entity platform = make("Platform");
    registry.emplace<Collider2D>(platform, Collider2D{.oneWay = true});
    EXPECT_FALSE(navRoleOf(m_scene, platform).blocks);

    const NavPiece ground = flatGround(level, {}, 5.0F);
    EXPECT_TRUE(ground.walkable);
    EXPECT_LE(ground.bounds.center.x - ground.bounds.extents.x, -15.0F);
    level.push_back(ground);

    if (!navigationAvailable())
    {
        GTEST_SKIP() << "this build has no navigation";
    }
    const auto mesh = NavMesh::build(flatSettings({}), level, {}, m_jobs);
    ASSERT_TRUE(mesh) << mesh.error().message;
    const auto path = (*mesh)->findPath(planeToNav({0, -3, 0}), planeToNav({0, 3, 0}));
    ASSERT_TRUE(path) << path.error().message;
    EXPECT_TRUE(path->complete);
    EXPECT_GT(path->length, 20.0F) << "around the long wall";
    const Vec3 end = navToPlane(path->points.back().position, 7.0F);
    EXPECT_NEAR(end.x, 0.0F, 0.05F);
    EXPECT_NEAR(end.y, 3.0F, 0.05F);
    EXPECT_EQ(end.z, 7.0F);
    EXPECT_FALSE((*mesh)->nearestPoint(planeToNav({0, 0, 0}), 0.1F)) << "nobody stands in a wall";
}
} // namespace
