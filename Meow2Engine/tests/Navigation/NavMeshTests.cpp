/// @file
/// @brief Tests for NavMesh and NavCrowd on hand-made levels. Skipped in a build without a navigation library.

#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Navigation/NavCrowd.h>
#include <Meow2/Navigation/NavGeometry.h>
#include <Meow2/Navigation/NavMesh.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Navigation;
using Math::Vec3;

/// @brief A box with its bottom at a height.
NavPiece boxOn(float x, float bottom, float z, const Vec3& size, bool walkable = true)
{
    return navBox({.position = {x, bottom + size.y * 0.5F, z}, .rotation = {}}, size, walkable);
}

float distance(const Vec3& a, const Vec3& b)
{
    return std::hypot(a.x - b.x, a.z - b.z);
}

/// @brief How close a path's straight parts come to a point, seen from above.
float nearestOnPath(const NavPath& path, float x, float z)
{
    float nearest = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i + 1 < path.points.size(); ++i)
    {
        const Vec3& a = path.points[i].position;
        const Vec3& b = path.points[i + 1].position;
        const float lengthSquared = (b.x - a.x) * (b.x - a.x) + (b.z - a.z) * (b.z - a.z);
        const float t =
            lengthSquared > 0.0F
                ? std::clamp(((x - a.x) * (b.x - a.x) + (z - a.z) * (b.z - a.z)) / lengthSquared, 0.0F, 1.0F)
                : 0.0F;
        nearest = std::min(nearest, std::hypot(a.x + (b.x - a.x) * t - x, a.z + (b.z - a.z) * t - z));
    }
    return nearest;
}

class NavMeshTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!navigationAvailable())
        {
            GTEST_SKIP() << "this build has no navigation";
        }
    }

    std::unique_ptr<NavMesh> build(const std::vector<NavPiece>& pieces,
                                   const std::vector<NavConnection>& connections = {},
                                   const NavMeshSettings& settings = {})
    {
        Result<std::unique_ptr<NavMesh>> mesh = NavMesh::build(settings, pieces, connections, m_jobs);
        EXPECT_TRUE(mesh) << (mesh ? "" : mesh.error().message);
        return mesh ? std::move(*mesh) : nullptr;
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 4}, m_log};
    NavPiece m_floor = boxOn(0, -1, 0, {30, 1, 30});
    /// A wall across the middle with a gap on the right, 2 m wide.
    NavPiece m_wall = boxOn(-2, 0, 0, {26, 3, 0.5F});
};

TEST_F(NavMeshTest, FindsPathsAroundWalls)
{
    const auto mesh = build({m_floor, m_wall});
    ASSERT_NE(mesh, nullptr);
    EXPECT_GT(mesh->tileCount(), 4U);

    const Result<NavPath> open = mesh->findPath({-10, 0, -5}, {10, 0, -5});
    ASSERT_TRUE(open) << open.error().message;
    EXPECT_TRUE(open->complete);
    EXPECT_EQ(open->points.size(), 2U) << "nothing in the way: one straight line";
    EXPECT_NEAR(open->length, 20.0F, 0.1F);

    const Result<NavPath> around = mesh->findPath({-10, 0, -5}, {-10, 0, 5});
    ASSERT_TRUE(around);
    EXPECT_TRUE(around->complete);
    EXPECT_GT(around->length, 42.0F) << "through the gap at the right end, not the wall";
    EXPECT_GE(nearestOnPath(*around, 11.0F, 0.25F), 0.4F) << "an agent's radius from the wall's corner";
    EXPECT_LT(nearestOnPath(*around, 11.0F, 0.25F), 1.0F) << "but no wide detour";

    // Closed off, the way ends at the wall.
    const auto closed = build({m_floor, m_wall, boxOn(13, 0, 0, {6, 3, 0.5F})});
    ASSERT_NE(closed, nullptr);
    const Result<NavPath> stuck = closed->findPath({-10, 0, -5}, {-10, 0, 5});
    ASSERT_TRUE(stuck);
    EXPECT_FALSE(stuck->complete);
    EXPECT_LT(stuck->points.back().position.z, 0.0F);

    EXPECT_FALSE(mesh->findPath({0, 0, -5}, {100, 0, 0})) << "nothing to stand on there";
    EXPECT_FALSE(mesh->nearestPoint({100, 0, 0}));
    const auto near = mesh->nearestPoint({3, 0.5F, 3});
    ASSERT_TRUE(near);
    EXPECT_NEAR(near->y, 0.0F, 0.1F);

    const Result<NavRaycast> blocked = mesh->raycast({-10, 0, -5}, {-10, 0, 5});
    ASSERT_TRUE(blocked);
    EXPECT_TRUE(blocked->hit);
    EXPECT_NEAR(blocked->position.z, -0.65F, 0.2F);
    EXPECT_LT(blocked->normal.z, -0.9F);
    const Result<NavRaycast> clear = mesh->raycast({-10, 0, -5}, {10, 0, -5});
    ASSERT_TRUE(clear);
    EXPECT_FALSE(clear->hit);
    EXPECT_NEAR(clear->position.x, 10.0F, 0.01F);

    Math::Random random{7};
    Math::Random again{7};
    for (int i = 0; i < 50; ++i)
    {
        const auto point = mesh->randomPoint(random);
        ASSERT_TRUE(point);
        EXPECT_TRUE(mesh->nearestPoint(*point, 0.05F));
        const auto same = mesh->randomPoint(again);
        ASSERT_TRUE(same);
        EXPECT_EQ(point->x, same->x) << "the same seed, the same point";
        const auto wander = mesh->randomPointAround({5, 0, -5}, 3.0F, random);
        ASSERT_TRUE(wander);
        EXPECT_LE(distance(*wander, {5, 0, -5}), 3.01F);
        static_cast<void>(mesh->randomPointAround({5, 0, -5}, 3.0F, again));
    }
}

TEST_F(NavMeshTest, RespectsTheAgent)
{
    // A gap 1 m wide: enough for a radius of 0.4, not of 0.6.
    const std::vector<NavPiece> gap{m_floor, boxOn(-8, 0, 0, {15, 3, 0.5F}), boxOn(8, 0, 0, {15, 3, 0.5F})};
    const auto reaches =
        [&](const std::vector<NavPiece>& pieces, const NavMeshSettings& settings, const Vec3& from, const Vec3& to)
    {
        const auto mesh = build(pieces, {}, settings);
        const Result<NavPath> path = mesh->findPath(from, to);
        return path && path->complete;
    };
    EXPECT_TRUE(reaches(gap, {.agentRadius = 0.3F, .cellSize = 0.1F}, {0, 0, -5}, {0, 0, 5}));
    EXPECT_FALSE(reaches(gap, {.agentRadius = 0.6F}, {0, 0, -5}, {0, 0, 5}));

    // A beam across, 1.5 m up.
    const std::vector<NavPiece> beam{m_floor, boxOn(0, 1.5F, 0, {40, 1, 1}, false)};
    EXPECT_TRUE(reaches(beam, {.agentHeight = 1.2F}, {0, 0, -5}, {0, 0, 5}));
    EXPECT_FALSE(reaches(beam, {.agentHeight = 1.8F}, {0, 0, -5}, {0, 0, 5}));

    // A step half the way up to a platform.
    const std::vector<NavPiece> step{m_floor, boxOn(0, 0, 5, {10, 0.3F, 4})};
    EXPECT_TRUE(reaches(step, {.stepHeight = 0.35F}, {0, 0, -5}, {0, 0.3F, 5}));
    EXPECT_FALSE(reaches(step, {.stepHeight = 0.1F}, {0, 0, -5}, {0, 0.3F, 5}));

    // A slope of 30 degrees, both ways round (a mirrored box is the same box).
    for (const float mirror : {1.0F, -1.0F})
    {
        Math::Transform at{.position = {0, 1.6F, 3}, .rotation = {}, .scale = {mirror, 1, 1}};
        at.rotation = Math::fromEuler({Math::toRadians(-30.0F), 0.0F, 0.0F});
        const std::vector<NavPiece> slope{boxOn(0, -1, -5, {10, 1, 10}), navBox(at, {6, 0.2F, 12})};
        const Vec3 top{0, 3.4F, 6};
        EXPECT_TRUE(reaches(slope, {.maxSlope = 40}, {0, 0, -5}, top));
        EXPECT_FALSE(reaches(slope, {.maxSlope = 20}, {0, 0, -5}, top));
    }

    // Nobody walks inside a large solid box standing on the floor, though there's room.
    const auto solid = build({m_floor, boxOn(0, 0, 0, {8, 5, 8})});
    EXPECT_FALSE(solid->nearestPoint({0, 0, 0}, 1.0F));
    const auto roof = solid->nearestPoint({0, 5, 0});
    ASSERT_TRUE(roof) << "its top is ground like any other";
    const auto fence = build({m_floor, boxOn(0, 0, 0, {8, 5, 8}, false)});
    EXPECT_FALSE(fence->nearestPoint({0, 5, 0})) << "unless it isn't walkable";

    for (const NavMeshSettings& bad :
         {NavMeshSettings{.cellSize = 0.0F}, NavMeshSettings{.agentRadius = -1.0F}, NavMeshSettings{.agentHeight = 0},
          NavMeshSettings{.maxSlope = 90}, NavMeshSettings{.cellSize = std::numeric_limits<float>::quiet_NaN()}})
    {
        EXPECT_FALSE(NavMesh::build(bad, {}, {}, m_jobs));
    }
    const std::vector<NavPiece> huge{boxOn(0, 0, 0, {5000, 1, 5000})};
    const auto tooLarge = NavMesh::build({}, huge, {}, m_jobs);
    ASSERT_FALSE(tooLarge);
    EXPECT_NE(tooLarge.error().message.find("larger cells"), std::string::npos);
}

TEST_F(NavMeshTest, SavesAndLoads)
{
    const std::vector<NavConnection> jump{{.start = {-10, 0, -1.5F}, .end = {-10, 0, 1.5F}}};
    const auto mesh = build({m_floor, m_wall}, jump);
    const std::vector<std::byte> bytes = mesh->save();
    const Result<std::unique_ptr<NavMesh>> loaded = NavMesh::load(bytes);
    ASSERT_TRUE(loaded) << loaded.error().message;
    EXPECT_EQ((*loaded)->settings(), mesh->settings());
    EXPECT_EQ((*loaded)->sourceHash(), mesh->sourceHash());
    EXPECT_EQ((*loaded)->polygonCount(), mesh->polygonCount());
    EXPECT_EQ((*loaded)->save(), bytes);
    const auto path = (*loaded)->findPath({-10, 0, -5}, {-10, 0, 5});
    ASSERT_TRUE(path);
    EXPECT_LT(path->length, 11.0F) << "over the wall";

    EXPECT_FALSE(NavMesh::load({}));
    EXPECT_FALSE(NavMesh::load(std::span{bytes}.first(bytes.size() / 2)));
    for (std::size_t at = 0; at < bytes.size(); at += bytes.size() / 97 + 1)
    {
        std::vector<std::byte> damaged = bytes;
        damaged[at] ^= std::byte{0x40};
        EXPECT_FALSE(NavMesh::load(damaged)) << "byte " << at;
    }
}

TEST_F(NavMeshTest, RebuildsOnlyChangedTiles)
{
    std::vector<NavPiece> level{m_floor};
    const auto mesh = build(level);
    const std::vector<std::byte> empty = mesh->save();
    level.push_back(m_wall);
    level.push_back(boxOn(13, 0, 0, {6, 3, 0.5F}));
    const std::vector<Math::Aabb> changed{level[1].bounds, level[2].bounds};
    const Result<std::uint32_t> built = mesh->rebuild(level, {}, changed, m_jobs);
    ASSERT_TRUE(built) << built.error().message;
    EXPECT_GT(*built, 0U);
    const auto path = mesh->findPath({-10, 0, -5}, {-10, 0, 5});
    ASSERT_TRUE(path);
    EXPECT_FALSE(path->complete);
    EXPECT_EQ(mesh->save(), build(level)->save()) << "the same as building everything";

    // One small box in the middle of a tile: that tile only.
    level.push_back(boxOn(4.8F, 0, -4.8F, {1, 1, 1}));
    const std::vector<Math::Aabb> small{level.back().bounds};
    const Result<std::uint32_t> one = mesh->rebuild(level, {}, small, m_jobs);
    ASSERT_TRUE(one);
    EXPECT_EQ(*one, 1U);

    level.resize(1);
    ASSERT_TRUE(mesh->rebuild(level, {}, std::vector{changed[0], changed[1], small[0]}, m_jobs));
    EXPECT_EQ(mesh->save(), empty) << "back to how it began";

    // Growing past what the mesh had room for.
    level.push_back(boxOn(0, -1, 200, {250, 1, 250}));
    const std::vector<Math::Aabb> large{level.back().bounds};
    const std::uint32_t before = mesh->generation();
    ASSERT_TRUE(mesh->rebuild(level, {}, large, m_jobs));
    EXPECT_NE(mesh->generation(), before);
    EXPECT_TRUE(mesh->nearestPoint({0, 0, 200}));
}

TEST_F(NavMeshTest, BuildsTheSameEveryTime)
{
    std::vector<NavPiece> level{m_floor, m_wall, navCapsule({.position = {4, 1, 4}, .rotation = {}}, 0.5F, 0.5F)};
    const std::vector<std::byte> first = build(level)->save();
    Jobs::JobSystem alone{{.threadCount = 1}, m_log};
    const auto second = NavMesh::build({}, level, {}, alone);
    ASSERT_TRUE(second);
    EXPECT_EQ(first, (*second)->save()) << "whatever the number of threads";
}

TEST_F(NavMeshTest, ConnectionsJoinPlaces)
{
    const std::vector<NavPiece> islands{boxOn(0, -1, -6, {8, 1, 8}), boxOn(0, 1, 6, {8, 1, 8})};
    std::vector<NavConnection> jumps{{.start = {0, 0, -2.6F}, .end = {0, 2, 2.6F}, .bidirectional = false},
                                     {.start = {3, 0, -2.6F}, .end = {50, 0, 50}}};
    const auto mesh = build(islands, jumps);
    EXPECT_TRUE(mesh->connectionAttached(0));
    EXPECT_FALSE(mesh->connectionAttached(1)) << "it ends nowhere";
    const auto up = mesh->findPath({0, 0, -8}, {0, 2, 8});
    ASSERT_TRUE(up);
    EXPECT_TRUE(up->complete);
    EXPECT_TRUE(std::ranges::any_of(up->points, [](const NavPathPoint& p) { return p.connection == 0; }));
    const auto down = mesh->findPath({0, 2, 8}, {0, 0, -8});
    ASSERT_TRUE(down);
    EXPECT_FALSE(down->complete) << "one way";
    mesh->setConnectionEnabled(0, false);
    EXPECT_FALSE(mesh->findPath({0, 0, -8}, {0, 2, 8})->complete);
    mesh->setConnectionEnabled(0, true);
    EXPECT_TRUE(mesh->findPath({0, 0, -8}, {0, 2, 8})->complete);

    // A crowd member goes over it, and says so on the way.
    auto crowd = NavCrowd::create(*mesh, 4, 1.0F);
    ASSERT_TRUE(crowd);
    const auto agent = (*crowd)->add({0, 0, -8}, {});
    ASSERT_TRUE(agent);
    ASSERT_TRUE((*crowd)->setTarget(*agent, {0, 2, 8}));
    bool crossed = false;
    for (int i = 0; i < 60 * 12; ++i)
    {
        (*crowd)->step(1.0F / 60.0F);
        const NavCrowdAgent state = (*crowd)->agent(*agent);
        crossed = crossed || state.connection == 0;
        EXPECT_FALSE(state.unreachable);
    }
    EXPECT_TRUE(crossed);
    EXPECT_LT((*crowd)->agent(*agent).remaining, 0.3F);
    EXPECT_NEAR((*crowd)->agent(*agent).position.y, 2.0F, 0.15F);
}

TEST_F(NavMeshTest, DrawsItsShape)
{
    const auto mesh = build({m_floor, m_wall});
    const NavMeshShape shape = mesh->shape();
    ASSERT_FALSE(shape.triangles.empty());
    EXPECT_EQ(shape.triangles.size() % 3, 0U);
    float area = 0.0F;
    for (std::size_t i = 0; i < shape.triangles.size(); i += 3)
    {
        const Vec3& a = shape.triangles[i];
        const Vec3& b = shape.triangles[i + 1];
        const Vec3& c = shape.triangles[i + 2];
        area += std::abs((b.x - a.x) * (c.z - a.z) - (b.z - a.z) * (c.x - a.x)) * 0.5F;
    }
    EXPECT_NEAR(area, 29.0F * 29.0F - 26.0F * 1.4F, 60.0F);
    // Only real edges: no line along the seams between tiles in the open.
    for (std::size_t i = 0; i < shape.outline.size(); i += 2)
    {
        const float x = (shape.outline[i].x + shape.outline[i + 1].x) * 0.5F;
        const float z = (shape.outline[i].z + shape.outline[i + 1].z) * 0.5F;
        EXPECT_FALSE(std::abs(x) < 12.0F && z > 2.0F && z < 12.0F) << x << ", " << z;
    }
}

// The library's memory is counted under MemTag::Navigation, and given back.
TEST_F(NavMeshTest, MemoryTagged)
{
    if constexpr (!Memory::c_memoryTrackingAvailable)
    {
        GTEST_SKIP() << "no memory tracking in this build";
    }
    const auto used = []
    {
        return Memory::globalTracker().stats(Memory::MemTag::Navigation).currentBytes;
    };
    const std::size_t before = used();
    std::unique_ptr<NavMesh> mesh = build({boxOn(0.0F, -1.0F, 0.0F, {10.0F, 1.0F, 10.0F})});
    ASSERT_NE(mesh, nullptr);
    EXPECT_GT(used(), before);
    mesh.reset();
    EXPECT_EQ(used(), before);
}

// A build without the library says so instead of failing later.
TEST(NavMeshBackend, NoneIsRefused)
{
    if (navigationAvailable())
    {
        EXPECT_EQ(navigationBackendName(), "Recast");
        return;
    }
    Log::LogSystem logs{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger log{logs.createLogger("Engine")};
    Jobs::JobSystem jobs{{.threadCount = 1}, log};
    const Result<std::unique_ptr<NavMesh>> mesh = NavMesh::build({}, {}, {}, jobs);
    ASSERT_FALSE(mesh);
    EXPECT_EQ(mesh.error().code, ErrorCode::Unsupported);
}
} // namespace
