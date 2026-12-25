/// @file
/// @brief Tests for the Game subsystem: a scene played by GameSession (physics and scripts), as both the editor's Play
///        and Meow2Player run it.

#include "Assets/SkinnedBar.h"

#include <Meow2/Animation/AnimationComponents.h>
#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Game/GameSession.h>
#include <Meow2/Game/GameWorld.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>
#include <Meow2/Scripting/ScriptComponents.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>

namespace
{
namespace fs = std::filesystem;
using Meow2::AssetId;

/// @brief A project folder with one Lua script, mounted as `game`, and the world that plays it.
class GameSessionTest : public ::testing::Test
{
protected:
    GameSessionTest()
    {
        std::error_code error;
        m_root =
            fs::temp_directory_path(error) / std::format("meow2-game-{}", m_ids.next<Meow2::IdKind::Asset>().uuid());
        fs::create_directories(m_root / "Assets/Scripts", error);
        write(m_root / "Assets/Scripts/Counter.lua", R"(-- Counts its updates in its entity's name.
local Counter = {}
function Counter:onStart() self.n = 0 end
function Counter:onUpdate(dt)
    self.n = self.n + 1
    self.entity:setName("updates " .. self.n)
end
return Counter
)");
        m_scriptId = m_ids.next<Meow2::IdKind::Asset>();
        write(m_root / "Assets/Scripts/Counter.lua.meta", std::format("id = \"{}\"\n", m_scriptId.uuid()));
        Meow2::Scene::registerSceneComponents(m_components);
        Meow2::Physics::registerPhysicsComponents(m_components);
        Meow2::Scripting::registerScriptComponents(m_components);
        Meow2::Animation::registerAnimationComponents(m_components);
    }

    ~GameSessionTest() override
    {
        std::error_code error;
        fs::remove_all(m_root, error);
    }

    GameSessionTest(const GameSessionTest&) = delete;            ///< Not copyable.
    GameSessionTest& operator=(const GameSessionTest&) = delete; ///< Not copyable.

    void SetUp() override
    {
        ASSERT_TRUE(m_files.mountDirectory("game", m_root, Meow2::FileSystem::MountAccess::ReadWrite));
        ASSERT_TRUE(m_assets.scan("game").has_value());
    }

    static void write(const fs::path& path, const std::string& text)
    {
        std::ofstream{path, std::ios::binary} << text;
    }

    fs::path m_root;
    Meow2::Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Meow2::Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Meow2::Jobs::JobSystem m_jobs{{.threadCount = 4}, m_log};
    Meow2::UuidGenerator m_ids;
    Meow2::FileSystem::FileSystem m_files{m_log};
    Meow2::Assets::AssetManager m_assets{m_files, m_ids, m_log};
    Meow2::Scene::ComponentRegistry m_components;
    Meow2::Physics::PhysicsLibrary m_physics{m_log};
    Meow2::Physics2D::PhysicsLibrary2D m_physics2D{m_log};
    AssetId m_scriptId;
};

// #294 T1: GameSession plays a scene: a dynamic body falls under gravity, its script runs every frame, and ending the
// session stops the world playing.
TEST_F(GameSessionTest, PlaysPhysicsAndScripts)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without Lua";
    }
    Meow2::Game::GameWorld world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}}};
    world.newScene();
    Meow2::Scene::Scene& scene = world.scene();
    const entt::entity ball = scene.create("Ball");
    Meow2::Math::Transform start{};
    start.position = {0.0F, 5.0F, 0.0F};
    world.hierarchy().add(ball, start);
    scene.registry().emplace<Meow2::Physics::RigidBody>(ball);
    scene.registry().emplace<Meow2::Physics::Collider>(
        ball, Meow2::Physics::Collider{.shape = Meow2::Physics::ColliderShape::Sphere});
    scene.registry().emplace<Meow2::Scripting::Script>(ball, Meow2::Scripting::Script{.scripts = {m_scriptId}});

    Meow2::Result<std::unique_ptr<Meow2::Game::GameSession>> session =
        Meow2::Game::GameSession::start({.world = world,
                                         .jobs = m_jobs,
                                         .log = m_log,
                                         .physics = &m_physics,
                                         .physics2D = &m_physics2D,
                                         .projectLanguage = Meow2::Scripting::ScriptLanguage::Lua,
                                         .reloadScripts = false});
    ASSERT_TRUE(session.has_value()) << std::format("{}", session.error());
    EXPECT_TRUE(world.playing());
    EXPECT_EQ((*session)->bodies(), 1U);
    EXPECT_EQ((*session)->scriptInstances(), 1U);

    constexpr float c_step = 1.0F / 60.0F;
    for (int frame = 0; frame < 30; ++frame)
    {
        (*session)->fixedUpdate(c_step);
        (*session)->update(c_step);
        world.update(nullptr);
    }
    EXPECT_LT(scene.registry().get<Meow2::Scene::LocalTransform>(ball).value.position.y, 4.5F); // it fell
    EXPECT_EQ(scene.registry().get<Meow2::Scene::NameComponent>(ball).name, "updates 30");
    EXPECT_EQ((*session)->stoppedScripts(), 0U);
    EXPECT_TRUE((*session)->scriptErrors().empty());
    EXPECT_NEAR((*session)->seconds(), 30 * c_step, 1e-4);

    session->reset();
    EXPECT_FALSE(world.playing());
}

// #312: a saved scene with an animated model, opened as a game opens it: the model's animations are loaded from what
// the Animator names, play while the session runs, hold while it's paused, and a non-looping one ends.
TEST_F(GameSessionTest, PlaysAnimations)
{
    write(m_root / "Assets/Bar.gltf", Meow2::Assets::Testing::skinnedBarGltf());
    const Meow2::Game::GameWorldDeps deps{
        .ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}};
    {
        Meow2::Game::GameWorld made{deps};
        made.newScene();
        const auto entities = made.importModel("game/Assets/Bar.gltf", nullptr);
        ASSERT_TRUE(entities) << entities.error().message;
        auto& animator = made.scene().registry().get<Meow2::Animation::Animator>(entities->front());
        animator.loop = false;
        ASSERT_TRUE(m_assets.setAnimationEvents(animator.animation, {{.time = 0.25F, .name = "tick"}}));
        // Another entity names the other animation, so both are looked for.
        made.scene().registry().emplace<Meow2::Animation::Animator>(
            made.scene().create("Empty"),
            Meow2::Animation::Animator{.animation = made.animationNames().at(1).first, .time = 0.5F});
        const Meow2::Result<void> saved = made.saveScene("game/Bar.m2scene");
        ASSERT_TRUE(saved) << saved.error().message;
    }
    Meow2::Assets::AssetManager assets{m_files, m_ids, m_log};
    ASSERT_TRUE(assets.scan("game").has_value());
    Meow2::Game::GameWorld world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = assets, .log = m_log, .uiFont = {}}};
    const auto opened = world.openScene("game/Bar.m2scene");
    ASSERT_TRUE(opened) << opened.error().message;
    auto session = Meow2::Game::GameSession::start({.world = world,
                                                    .jobs = m_jobs,
                                                    .log = m_log,
                                                    .physics = &m_physics,
                                                    .physics2D = &m_physics2D,
                                                    .projectLanguage = Meow2::Scripting::ScriptLanguage::Lua,
                                                    .reloadScripts = false});
    ASSERT_TRUE(session.has_value()) << session.error().message;
    auto& registry = world.scene().registry();
    entt::entity root = entt::null;
    for (const auto [entity, animator] : registry.view<Meow2::Animation::Animator>().each())
    {
        EXPECT_NE(world.animationLibrary().clip(animator.animation), nullptr);
        root = animator.time == 0.0F ? entity : root;
    }
    ASSERT_TRUE(root != entt::null);
    const auto run = [&](float seconds)
    {
        (*session)->update(seconds);
        world.update(nullptr);
        return registry.get<Meow2::Animation::Animator>(root);
    };
    EXPECT_FLOAT_EQ(run(0.25F).time, 0.0F) << "the first frame shows the start";
    EXPECT_FLOAT_EQ(run(0.25F).time, 0.25F);
    ASSERT_EQ(world.animations().events().size(), 1U) << "kept in the model's .meta";
    EXPECT_EQ(world.animations().events()[0].name, "tick");
    (*session)->setPaused(true);
    EXPECT_FLOAT_EQ(run(0.25F).time, 0.25F);
    (*session)->setPaused(false);
    const Meow2::Animation::Animator ended = run(5.0F);
    EXPECT_FLOAT_EQ(ended.time, 1.0F);
    EXPECT_FALSE(ended.playing);
}
} // namespace
