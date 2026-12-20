/// @file
/// @brief Tests for what blocks 2D light: outlines from Collider2Ds, kept until they change (#306).

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Game/LightOccluders2D.h>
#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Light.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <gtest/gtest.h>

#include <memory>
#include <memory_resource>
#include <vector>

namespace
{
using namespace Meow2;
using Physics2D::Collider2D;
using Physics2D::ColliderShape2D;

/// @brief A scene whose world transforms are up to date, and the class under test.
class LightOccluders2DTest : public ::testing::Test
{
protected:
    entt::entity add(const Collider2D& collider, const Math::Transform& transform = {})
    {
        const entt::entity entity = m_scene.create("Collider");
        m_hierarchy.add(entity, transform);
        m_scene.registry().emplace<Collider2D>(entity, collider);
        return entity;
    }

    const std::vector<std::shared_ptr<const Renderer::Occluder2D>>& gather()
    {
        m_hierarchy.update();
        m_occluders.gather(m_scene, m_found);
        return m_found;
    }

    /// @brief Twice the area inside an occluder's outlines: positive when they turn the right way, holes taken out.
    static float area2(const Renderer::Occluder2D& occluder)
    {
        float sum = 0.0F;
        for (const std::vector<Math::Vec2>& outline : occluder.outlines)
        {
            for (std::size_t i = 0, last = outline.size() - 1; i < outline.size(); last = i++)
            {
                sum += outline[last].x * outline[i].y - outline[last].y * outline[i].x;
            }
        }
        return sum;
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    UuidGenerator m_ids;
    Scene::Scene m_scene{m_ids, *std::pmr::new_delete_resource()};
    Scene::TransformHierarchy m_hierarchy{m_scene, m_jobs};
    Game::LightOccluders2D m_occluders;
    std::vector<std::shared_ptr<const Renderer::Occluder2D>> m_found;
};
} // namespace

TEST_F(LightOccluders2DTest, EveryShapeHasItsOutline)
{
    const auto only = [this](const Collider2D& collider, const Math::Transform& transform = {})
    {
        const entt::entity entity = add(collider, transform);
        const std::vector<std::shared_ptr<const Renderer::Occluder2D>> found = gather();
        m_scene.registry().destroy(entity);
        return found.size() == 1 ? *found.front() : Renderer::Occluder2D{};
    };
    const Renderer::Occluder2D box =
        only({.offsetX = 1.0F, .width = 2.0F, .height = 4.0F},
             {.position = {10.0F, 0.0F, 0.0F}, .rotation = {}, .scale = {2.0F, 1.0F, 1.0F}});
    EXPECT_FLOAT_EQ(box.min.x, 10.0F);
    EXPECT_FLOAT_EQ(box.max.x, 14.0F);
    EXPECT_FLOAT_EQ(box.max.y, 2.0F);
    EXPECT_NEAR(area2(box), 2.0F * 4.0F * 4.0F, 1e-3F);

    const Renderer::Occluder2D mirrored =
        only({.width = 2.0F, .height = 4.0F}, {.position = {}, .rotation = {}, .scale = {-1.0F, 1.0F, 1.0F}});
    EXPECT_NEAR(area2(mirrored), 16.0F, 1e-3F) << "still counter-clockwise";

    const Renderer::Occluder2D circle = only({.shape = ColliderShape2D::Circle, .radius = 1.0F},
                                             {.position = {}, .rotation = {}, .scale = {3.0F, 2.0F, 1.0F}});
    EXPECT_NEAR(circle.max.x, 3.0F, 0.05F) << "round, with the larger scale, as in physics";
    EXPECT_NEAR(circle.max.y, 3.0F, 0.05F);

    const Renderer::Occluder2D capsule = only({.shape = ColliderShape2D::Capsule, .height = 4.0F, .radius = 0.5F});
    EXPECT_NEAR(capsule.max.y, 2.0F, 1e-3F);
    EXPECT_NEAR(capsule.max.x, 0.5F, 1e-3F);

    const Renderer::Occluder2D polygon = only(
        {.shape = ColliderShape2D::Polygon, .points = {0.0F, 0.0F, 0.0F, 2.0F, 2.0F, 2.0F, 2.0F, 0.0F, 1.0F, 1.0F}});
    ASSERT_EQ(polygon.outlines.size(), 1U);
    EXPECT_EQ(polygon.outlines.front().size(), 4U) << "its hull: the point inside is left out";
    EXPECT_NEAR(area2(polygon), 8.0F, 1e-3F);

    const Renderer::Occluder2D chain =
        only({.shape = ColliderShape2D::Chain, .points = {0.0F, 0.0F, 2.0F, 0.0F, 4.0F, 1.0F}});
    EXPECT_FALSE(chain.closed);
    EXPECT_EQ(chain.outlines.front().size(), 3U);
}

TEST_F(LightOccluders2DTest, ATilemapsEdgesWithItsHoles)
{
    const entt::entity entity = add({.shape = ColliderShape2D::Tilemap});
    // A 3 x 3 block with an empty middle.
    m_scene.registry().emplace<Renderer::Tilemap>(
        entity, Renderer::Tilemap{.width = 3, .height = 3, .tiles = {0, 0, 0, 0, -1, 0, 0, 0, 0}});
    ASSERT_EQ(gather().size(), 1U);
    const Renderer::Occluder2D& walls = *m_found.front();
    EXPECT_TRUE(walls.closed);
    EXPECT_EQ(walls.outlines.size(), 2U);
    EXPECT_NEAR(area2(walls), 2.0F * 8.0F, 1e-3F) << "nine cells less the hole";

    const std::uint64_t builds = m_occluders.builds();
    m_scene.registry().get<Renderer::Tilemap>(entity).color = {1.0F, 0.0F, 0.0F, 1.0F};
    gather();
    EXPECT_EQ(m_occluders.builds(), builds) << "a tint changes no outline";
    m_scene.registry().get<Renderer::Tilemap>(entity).tiles[4] = 0;
    ASSERT_EQ(gather().size(), 1U);
    EXPECT_EQ(m_occluders.builds(), builds + 1);
    EXPECT_EQ(m_found.front()->outlines.size(), 1U) << "filled in";
}

TEST_F(LightOccluders2DTest, OnlyWhatChangedIsBuiltAgain)
{
    add({});
    const entt::entity moving = add({}, {.position = {5.0F, 0.0F, 0.0F}, .rotation = {}});
    add({.sensor = true});
    add({.blocksLight = false});
    EXPECT_EQ(gather().size(), 2U) << "neither the sensor nor the one that lets light through";
    EXPECT_EQ(m_occluders.builds(), 2U);
    gather();
    EXPECT_EQ(m_occluders.builds(), 2U);
    m_hierarchy.setLocal(moving, {.position = {7.0F, 0.0F, 0.0F}, .rotation = {}});
    gather();
    EXPECT_EQ(m_occluders.builds(), 3U);
    m_scene.registry().destroy(moving);
    EXPECT_EQ(gather().size(), 1U);
}

TEST_F(LightOccluders2DTest, OnlyA2DScenesSpritesAreLit)
{
    add({});
    const entt::entity lamp = add({.blocksLight = false});
    m_scene.registry().emplace<Scene::Light>(lamp, Scene::Light{});
    m_hierarchy.update();
    Renderer::SpriteLighting lighting;
    Game::gatherSpriteLighting(m_scene, m_occluders, lighting);
    EXPECT_TRUE(lighting.lights.empty()) << "a 3D scene";

    Scene::Environment environment;
    environment.mode = Scene::SceneMode::TwoD;
    environment.ambient = {0.1F, 0.2F, 0.3F, 1.0F};
    Scene::setEnvironment(m_scene, environment);
    Game::gatherSpriteLighting(m_scene, m_occluders, lighting);
    EXPECT_EQ(lighting.lights.size(), 1U);
    EXPECT_FLOAT_EQ(lighting.ambient.g, 0.2F);
    EXPECT_TRUE(lighting.occluders.empty()) << "nothing casts shadows: nothing built";
    EXPECT_EQ(m_occluders.builds(), 0U);

    environment.bouncedLight = true;
    environment.bounceIntensity = 0.5F;
    Scene::setEnvironment(m_scene, environment);
    Game::gatherSpriteLighting(m_scene, m_occluders, lighting);
    EXPECT_FLOAT_EQ(lighting.bounce, 0.5F);
    EXPECT_EQ(lighting.occluders.size(), 1U) << "walls block bounced light too";
    environment.bouncedLight = false;
    Scene::setEnvironment(m_scene, environment);

    m_scene.registry().get<Scene::Light>(lamp).castShadows = true;
    Game::gatherSpriteLighting(m_scene, m_occluders, lighting);
    EXPECT_EQ(lighting.occluders.size(), 1U);
    EXPECT_FLOAT_EQ(lighting.bounce, 0.0F);
}
