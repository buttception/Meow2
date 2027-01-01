/// @file
/// @brief Tests for the Game subsystem: a scene played by GameSession (physics and scripts), as both the editor's Play
///        and Meow2Player run it.

#include "Assets/SkinnedBar.h"

#include <Meow2/Ai/AiComponents.h>
#include <Meow2/Ai/BehaviorRunner.h>
#include <Meow2/Animation/AnimationComponents.h>
#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Config/Config.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Effects/EffectComponents.h>
#include <Meow2/Game/GameInput.h>
#include <Meow2/Game/GameSession.h>
#include <Meow2/Game/GameWorld.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Navigation/FlightScene.h>
#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Navigation/NavigationScene.h>
#include <Meow2/Navigation/NavMesh.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Platform/Input/InputActions.h>
#include <Meow2/Platform/Input/InputSystem.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/PrefabLink.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>
#include <Meow2/Scripting/DotNetLibrary.h>
#include <Meow2/Scripting/ScriptComponents.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <memory_resource>
#include <string>
#include <system_error>
#include <vector>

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
        Meow2::Ai::registerAiComponents(m_components);
        Meow2::Navigation::registerNavigationComponents(m_components);
        Meow2::Animation::registerAnimationComponents(m_components);
        Meow2::Effects::registerEffectComponents(m_components);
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

// #356 T3: a script's slow motion makes every step and frame shorter; a freeze frame stops everything but the frames
// and the camera's shake; only what's drawn shakes; a new session starts at normal speed without shakes.
TEST_F(GameSessionTest, SlowMotionAndCameraShake)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without Lua";
    }
    write(m_root / "Assets/Scripts/Counter.lua", R"(
local Feel = {}
function Feel:onStart() self.steps, self.frames, self.stepped, self.passed = 0, 0, 0, 0 end
function Feel:onFixedUpdate(dt) self.steps, self.stepped = self.steps + 1, self.stepped + dt end
function Feel:onUpdate(dt)
    self.frames, self.passed = self.frames + 1, self.passed + dt
    if self.frames == 10 then time.setScale(0.5) end
    if self.frames == 20 then time.slow(0, 0.095, 0) camera.shake(1, { seconds = 5 }) end
    self.entity:setName(string.format("%d %.2f %d %.2f", self.steps, self.stepped, self.frames, self.passed))
end
return Feel
)");
    Meow2::Game::GameWorld world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}}};
    world.newScene();
    Meow2::Scene::Scene& scene = world.scene();
    const entt::entity eye = scene.create("Eye");
    world.hierarchy().add(eye, {});
    scene.registry().emplace<Meow2::Scene::Camera>(eye, Meow2::Scene::Camera{.lens = {}, .main = true});
    scene.registry().emplace<Meow2::Scripting::Script>(eye, Meow2::Scripting::Script{.scripts = {m_scriptId}});
    const auto play = [&]
    {
        return Meow2::Game::GameSession::start({.world = world,
                                                .jobs = m_jobs,
                                                .log = m_log,
                                                .physics = &m_physics,
                                                .physics2D = &m_physics2D,
                                                .projectLanguage = Meow2::Scripting::ScriptLanguage::Lua,
                                                .reloadScripts = false});
    };
    Meow2::Result<std::unique_ptr<Meow2::Game::GameSession>> session = play();
    ASSERT_TRUE(session.has_value()) << std::format("{}", session.error());
    const auto frames = [&](int count)
    {
        for (int i = 0; i < count; ++i)
        {
            (*session)->fixedUpdate(0.02F);
            (*session)->update(0.02F);
            world.update(nullptr);
        }
    };
    const auto turned = [&]
    {
        const std::optional<Meow2::Game::ViewportCamera> seen = world.gameCamera();
        return seen ? Meow2::Math::angleBetween(seen->transform.rotation, {0.0F, 0.0F, 0.0F, 1.0F}) : -1.0F;
    };
    const auto& name = scene.registry().get<Meow2::Scene::NameComponent>(eye).name;
    frames(20);
    EXPECT_EQ(name, "20 0.30 20 0.30") << "ten at normal speed, ten at half";
    EXPECT_NEAR((*session)->seconds(), 0.3, 1e-4);
    EXPECT_TRUE((*session)->frozen());
    frames(4);
    EXPECT_EQ(name, "20 0.30 24 0.30") << "frozen: frames without time, and no steps";
    EXPECT_GT(turned(), 0.0F) << "a freeze frame still shakes";
    EXPECT_NEAR(Meow2::Math::angleBetween(scene.registry().get<Meow2::Scene::LocalTransform>(eye).value.rotation,
                                          {0.0F, 0.0F, 0.0F, 1.0F}),
                0.0F, 1e-6F)
        << "the camera's entity stays where it is";
    (*session)->setPaused(true);
    const float held = turned();
    frames(3);
    EXPECT_EQ(turned(), held) << "paused, the shake holds still too";
    EXPECT_FALSE((*session)->frozen());
    (*session)->setPaused(false);
    frames(3);
    EXPECT_FLOAT_EQ((*session)->timeScale(), 0.5F) << "back to what setScale left";
    EXPECT_TRUE((*session)->scriptErrors().empty());

    session->reset();
    EXPECT_EQ(world.cameraShake().count(), 0U);
    EXPECT_EQ(turned(), 0.0F);
    session = play();
    ASSERT_TRUE(session.has_value());
    EXPECT_FLOAT_EQ((*session)->timeScale(), 1.0F);
}

// #343 T9: a script spawns copies of a prefab: with a body that falls, a script that runs, a child under it; what's
// destroyed is gone from the physics; a prefab made of the first is spawned whole; an unknown one is the script's
// error.
TEST_F(GameSessionTest, SpawnsPrefabs)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua) ||
        !Meow2::Physics::physicsAvailable())
    {
        GTEST_SKIP() << "built without Lua or physics";
    }
    const AssetId prefab = m_ids.next<Meow2::IdKind::Asset>();
    const AssetId gun = m_ids.next<Meow2::IdKind::Asset>();
    write(m_root / "Assets/Rock.m2prefab.meta", std::format("id = \"{}\"\n", prefab.uuid()));
    write(m_root / "Assets/Scripts/Gun.lua.meta", std::format("id = \"{}\"\n", gun.uuid()));
    write(m_root / "Assets/Scripts/Gun.lua", std::format(R"(
local Gun = {{ missing = "" }}
function Gun:onStart()
    scene.preload("{0}")
    self.steps = 0
end
function Gun:onFixedUpdate(dt)
    self.steps = self.steps + 1
    if self.steps == 1 then
        self.first = scene.spawn("{0}", {{ position = {{0, 5, 0}} }})
        self.second = scene.spawn("{0}", {{ position = {{4, 5, 0}} }})
        self.second:setVelocity(3, 0, 0)
    elseif self.steps == 31 then
        self.first:destroy()
    end
end
return Gun
)",
                                                         prefab.uuid()));
    write(m_root / "Assets/Rock.m2prefab", ""); // so the scan sees it
    ASSERT_TRUE(m_assets.scan("game").has_value());

    Meow2::Game::GameWorld world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}}};
    world.newScene();
    {
        Meow2::Scene::Scene& scene = world.scene();
        std::vector<entt::entity> everything;
        for (const auto [entity] : scene.registry().storage<entt::entity>().each())
        {
            everything.push_back(entity);
        }
        for (const entt::entity entity : everything)
        {
            if (scene.registry().valid(entity))
            {
                scene.destroy(entity);
            }
        }
        const entt::entity rock = scene.create("Rock");
        world.hierarchy().add(rock);
        scene.registry().emplace<Meow2::Physics::RigidBody>(rock);
        scene.registry().emplace<Meow2::Physics::Collider>(rock);
        scene.registry().emplace<Meow2::Scripting::Script>(rock, Meow2::Scripting::Script{.scripts = {m_scriptId}});
        const entt::entity chip = scene.create("Chip");
        world.hierarchy().add(chip, {}, rock);
        const Meow2::Result<void> saved = world.savePrefab("game/Assets/Rock.m2prefab");
        ASSERT_TRUE(saved.has_value()) << std::format("{}", saved.error());
    }
    world.newScene();
    Meow2::Scene::Scene& scene = world.scene();
    const entt::entity holder = scene.create("Gun");
    world.hierarchy().add(holder);
    scene.registry().emplace<Meow2::Scripting::Script>(holder, Meow2::Scripting::Script{.scripts = {gun}});
    Meow2::Result<std::unique_ptr<Meow2::Game::GameSession>> session =
        Meow2::Game::GameSession::start({.world = world,
                                         .jobs = m_jobs,
                                         .log = m_log,
                                         .physics = &m_physics,
                                         .physics2D = &m_physics2D,
                                         .projectLanguage = Meow2::Scripting::ScriptLanguage::Lua,
                                         .reloadScripts = false});
    ASSERT_TRUE(session.has_value()) << std::format("{}", session.error());
    const auto copies = [&scene]
    {
        std::vector<entt::entity> roots;
        for (const auto [entity, link] : scene.registry().view<Meow2::Scene::PrefabLink>().each())
        {
            if (scene.idOf(entity) == link.root)
            {
                roots.push_back(entity);
            }
        }
        std::ranges::sort(roots, {}, [&scene](entt::entity entity) { return scene.idOf(entity); });
        return roots;
    };
    constexpr float c_step = 1.0F / 60.0F;
    const auto run = [&](int frames)
    {
        for (int frame = 0; frame < frames; ++frame)
        {
            (*session)->fixedUpdate(c_step);
            (*session)->update(c_step);
            world.update(nullptr);
        }
    };
    run(30);
    EXPECT_TRUE((*session)->scriptErrors().empty()) << (*session)->scriptErrors().front();
    std::vector<entt::entity> roots = copies();
    ASSERT_EQ(roots.size(), 2U);
    const auto placeOf = [&scene](entt::entity entity)
    {
        return scene.registry().get<Meow2::Scene::LocalTransform>(entity).value.position;
    };
    EXPECT_LT(placeOf(roots[0]).y, 4.5F) << "it fell";
    EXPECT_NEAR(placeOf(roots[0]).x, 0.0F, 0.01F);
    EXPECT_NEAR(placeOf(roots[1]).x, 5.5F, 0.1F) << "pushed right after it was spawned";
    EXPECT_EQ(scene.registry().get<Meow2::Scene::NameComponent>(roots[0]).name, "updates 30");
    EXPECT_EQ((*session)->bodies(), 2U);
    EXPECT_EQ((*session)->scriptInstances(), 3U);
    run(2);
    roots = copies();
    ASSERT_EQ(roots.size(), 1U);
    EXPECT_EQ((*session)->bodies(), 1U);
    EXPECT_EQ((*session)->scriptInstances(), 2U);
    std::size_t chips = 0;
    for (const auto [entity, name] : scene.registry().view<Meow2::Scene::NameComponent>().each())
    {
        chips += name.name == "Chip" ? 1U : 0U;
    }
    EXPECT_EQ(chips, 1U) << "children go with their root";

    // From C++, under a parent; and an asset that isn't there.
    const Meow2::Result<entt::entity> held =
        (*session)->spawnPrefab(prefab, {.position = Meow2::Math::Vec3{1.0F, 2.0F, 3.0F}, .parent = holder});
    ASSERT_TRUE(held.has_value()) << std::format("{}", held.error());
    EXPECT_EQ(scene.registry().get<Meow2::Scene::Parent>(*held).entity, holder);
    EXPECT_FALSE((*session)->spawnPrefab(m_ids.next<Meow2::IdKind::Asset>()).has_value());

    // What a copy costs, for the record: decides whether copies need to be kept and reused.
    const auto before = std::chrono::steady_clock::now();
    constexpr int c_count = 200;
    for (int i = 0; i < c_count; ++i)
    {
        ASSERT_TRUE((*session)->spawnPrefab(
            prefab, {.position = Meow2::Math::Vec3{0.0F, 50.0F + 2.0F * static_cast<float>(i), 20.0F}}));
    }
    const std::chrono::duration<double, std::micro> spent = std::chrono::steady_clock::now() - before;
    RecordProperty("microsecondsPerCopy", std::to_string(spent.count() / c_count));
    std::cout << "a copy of 2 entities with a body and a script: " << spent.count() / c_count << " us\n";
    run(1);
    EXPECT_EQ((*session)->bodies(), 202U);
    session->reset();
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

// #375: a part without a material has a slot after the model's own ones, so the Inspector can give it a material.
TEST_F(GameSessionTest, ListsTheSlotOfPartsWithoutMaterial)
{
    std::string bar = Meow2::Assets::Testing::skinnedBarGltf(); // one material, which its one part names
    const std::string named = ", \"material\": 0";
    ASSERT_NE(bar.find(named), std::string::npos);
    bar.erase(bar.find(named), named.size());
    write(m_root / "Assets/Bar.gltf", bar);
    Meow2::Game::GameWorld world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}}};
    world.newScene();
    ASSERT_TRUE(world.importModel("game/Assets/Bar.gltf", nullptr));
    std::size_t meshes = 0;
    for (const auto [entity, renderer] : world.scene().registry().view<Meow2::Renderer::MeshRenderer>().each())
    {
        const auto slots = world.materialSlots(renderer.mesh);
        ASSERT_EQ(slots.size(), 1U);
        EXPECT_EQ(slots[0].slot, 1U);
        EXPECT_EQ(slots[0].name, "Default material");
        ++meshes;
    }
    EXPECT_GT(meshes, 0U);
}

/// @brief GameSession with a behaviour tree: a guard that patrols until its script sees something, then chases.
class GameBehaviorTest : public GameSessionTest
{
protected:
    /// @brief Skips without the language, writes the script and the tree, and starts a session with one guard.
    void play(Meow2::Scripting::ScriptLanguage language, const std::string& script, bool reload)
    {
        if (!Meow2::Scripting::scriptLanguageAvailable(language))
        {
            GTEST_SKIP() << "built without the language";
        }
        const bool lua = language == Meow2::Scripting::ScriptLanguage::Lua;
        const std::string name = lua ? "Guard.lua" : "Guard.cs";
        const AssetId scriptId = m_ids.next<Meow2::IdKind::Asset>();
        const AssetId treeId = m_ids.next<Meow2::IdKind::Asset>();
        write(m_root / "Assets/Scripts" / name, script);
        write(m_root / "Assets/Scripts" / (name + ".meta"), std::format("id = \"{}\"\n", scriptId.uuid()));
        write(m_root / "Assets/Guard.m2tree", tree(3));
        write(m_root / "Assets/Guard.m2tree.meta", std::format("id = \"{}\"\n", treeId.uuid()));
        ASSERT_TRUE(m_assets.scan("game").has_value());
        if (!lua)
        {
            m_dotnet = std::make_unique<Meow2::Scripting::DotNetLibrary>(
                m_log, Meow2::Scripting::DotNetLibrary::defaultFolder());
        }
        m_world.newScene();
        m_guard = m_world.scene().create("Guard");
        m_world.hierarchy().add(m_guard, {});
        auto& registry = m_world.scene().registry();
        registry.emplace<Meow2::Scripting::Script>(m_guard, Meow2::Scripting::Script{.scripts = {scriptId}});
        registry.emplace<Meow2::Ai::BehaviorTreeComponent>(
            m_guard, Meow2::Ai::BehaviorTreeComponent{.tree = treeId, .values = {"speed=2"}});
        auto started = Meow2::Game::GameSession::start({.world = m_world,
                                                        .jobs = m_jobs,
                                                        .log = m_log,
                                                        .physics = &m_physics,
                                                        .physics2D = &m_physics2D,
                                                        .dotnet = m_dotnet.get(),
                                                        .projectLanguage = language,
                                                        .reloadScripts = reload});
        ASSERT_TRUE(started.has_value()) << started.error().message;
        m_session = std::move(*started);
        ASSERT_EQ(m_session->behaviorTrees(), 1U);
    }

    /// @brief The tree's file; node 5 waits `seconds` after chasing.
    static std::string tree(int seconds)
    {
        return std::format(R"(format = "meow2.behaviortree"
version = 1
root = 1

[[key]]
name = "alert"
type = "bool"

[[key]]
name = "speed"
type = "number"
value = 1

[[node]]
id = 1
kind = "selector"
children = [2, 6]

[[node]]
id = 2
kind = "sequence"
children = [3, 4, 5]

[[node]]
id = 3
kind = "condition"
function = "alerted"

[[node]]
id = 4
kind = "action"
function = "chase"

[[node]]
id = 5
kind = "wait"
seconds = {}

[[node]]
id = 6
kind = "action"
function = "patrol"
arguments = {{ speed = "$speed" }}
)",
                           seconds);
    }

    void steps(int count)
    {
        for (int i = 0; i < count; ++i)
        {
            m_session->fixedUpdate(1.0F / 60.0F);
        }
    }

    /// @brief The guard's X: patrol() moves it.
    float x()
    {
        return m_world.scene().registry().get<Meow2::Scene::LocalTransform>(m_guard).value.position.x;
    }

    /// @brief How the first node of a file's node ID stands.
    Meow2::Ai::NodeStatus status(int node)
    {
        const Meow2::Ai::BehaviorRunner* runner = m_session->behaviorOf(m_guard);
        for (std::size_t i = 0; runner != nullptr && i < runner->tree()->nodes.size(); ++i)
        {
            if (runner->tree()->nodes[i].node.id == node)
            {
                return runner->trace()[i].status;
            }
        }
        return Meow2::Ai::NodeStatus::Inactive;
    }

    /// @brief What both languages' guards must do.
    void checkPatrolThenChase()
    {
        using Meow2::Ai::NodeStatus;
        steps(5);
        EXPECT_NEAR(x(), 5 * 2.0F / 60.0F, 1e-4F) << "patrols at the entity's own speed, not the tree's";
        EXPECT_EQ(status(6), NodeStatus::Running);
        ASSERT_TRUE(m_session->scriptErrors().empty()) << m_session->scriptErrors().front();
        steps(10); // the script raises the alarm in its 10th fixed step
        EXPECT_EQ(status(6), NodeStatus::Interrupted);
        EXPECT_EQ(status(4), NodeStatus::Success);
        EXPECT_EQ(status(5), NodeStatus::Running);
        EXPECT_EQ(m_world.scene().registry().get<Meow2::Scene::NameComponent>(m_guard).name,
                  "start stop:interrupted chase");
        EXPECT_TRUE(m_session->scriptErrors().empty());
    }

    std::unique_ptr<Meow2::Scripting::DotNetLibrary> m_dotnet;
    Meow2::Game::GameWorld m_world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}}};
    entt::entity m_guard = entt::null;
    std::unique_ptr<Meow2::Game::GameSession> m_session;
};

/// @brief The guard in Lua.
constexpr const char* c_luaGuard = R"(
local Guard = {}
function Guard:onStart() self.steps = 0; self.said = "" end
function Guard:say(word)
    self.said = self.said == "" and word or self.said .. " " .. word
    self.entity:setName(self.said)
end
function Guard:onFixedUpdate(dt)
    self.steps = self.steps + 1
    if self.steps == 10 then self.entity:setBlackboard("alert", true) end
end
function Guard:alerted() return self.entity:blackboard("alert") end
function Guard:patrolStart(args) self:say("start") end
function Guard:patrol(dt, args)
    local p = self.entity:position()
    self.entity:setPosition(p[1] + args.speed * dt, p[2], p[3])
    return "running"
end
function Guard:patrolStop(result) self:say("stop:" .. result) end
function Guard:chase(dt) self:say("chase") end
return Guard
)";

/// @brief GameSession with a guard behind a wall, whose one action walks it to the other side.
class GameNavigationTest : public GameSessionTest
{
protected:
    /// @brief Plays the scene with the script until the guard says it's there, and checks its way.
    void check(Meow2::Scripting::ScriptLanguage language, const std::string& script)
    {
        if (!Meow2::Scripting::scriptLanguageAvailable(language) || !Meow2::Navigation::navigationAvailable())
        {
            GTEST_SKIP() << "built without the language or navigation";
        }
        const bool lua = language == Meow2::Scripting::ScriptLanguage::Lua;
        const std::string name = lua ? "Walker.lua" : "Walker.cs";
        const AssetId scriptId = m_ids.next<Meow2::IdKind::Asset>();
        const AssetId treeId = m_ids.next<Meow2::IdKind::Asset>();
        write(m_root / "Assets/Scripts" / name, script);
        write(m_root / "Assets/Scripts" / (name + ".meta"), std::format("id = \"{}\"\n", scriptId.uuid()));
        write(m_root / "Assets/Walk.m2tree", R"(format = "meow2.behaviortree"
version = 1
root = 1

[[node]]
id = 1
kind = "sequence"
children = [2, 3]

[[node]]
id = 2
kind = "action"
function = "go"

[[node]]
id = 3
kind = "action"
function = "arrive"
)");
        write(m_root / "Assets/Walk.m2tree.meta", std::format("id = \"{}\"\n", treeId.uuid()));
        ASSERT_TRUE(m_assets.scan("game").has_value());
        std::unique_ptr<Meow2::Scripting::DotNetLibrary> dotnet;
        if (!lua)
        {
            dotnet = std::make_unique<Meow2::Scripting::DotNetLibrary>(
                m_log, Meow2::Scripting::DotNetLibrary::defaultFolder());
        }
        Meow2::Game::GameWorld world{
            {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}}};
        world.newScene();
        auto& registry = world.scene().registry();
        const auto box = [&](const Meow2::Math::Vec3& at, const Meow2::Math::Vec3& size)
        {
            const entt::entity entity = world.scene().create("Box");
            world.hierarchy().add(entity, {.position = at, .rotation = {}});
            registry.emplace<Meow2::Physics::Collider>(entity, Meow2::Physics::Collider{.size = size});
        };
        box({0, -0.5F, 0}, {20, 1, 20});
        box({0, 1, 0}, {0.5F, 2, 8});
        const entt::entity guard = world.scene().create("Guard");
        world.hierarchy().add(guard, {.position = {-4, 0, 0}, .rotation = {}});
        registry.emplace<Meow2::Navigation::NavAgent>(guard);
        registry.emplace<Meow2::Physics::CharacterController>(guard);
        registry.emplace<Meow2::Scripting::Script>(guard, Meow2::Scripting::Script{.scripts = {scriptId}});
        registry.emplace<Meow2::Ai::BehaviorTreeComponent>(guard, Meow2::Ai::BehaviorTreeComponent{.tree = treeId});
        auto session = Meow2::Game::GameSession::start({.world = world,
                                                        .jobs = m_jobs,
                                                        .log = m_log,
                                                        .physics = &m_physics,
                                                        .physics2D = &m_physics2D,
                                                        .dotnet = dotnet.get(),
                                                        .projectLanguage = language,
                                                        .reloadScripts = false});
        ASSERT_TRUE(session.has_value()) << session.error().message;
        const auto said = [&]
        {
            return registry.get<Meow2::Scene::NameComponent>(guard).name;
        };
        float sideways = 0.0F;
        for (int i = 0; i < 60 * 12 && said() != "there"; ++i)
        {
            (*session)->fixedUpdate(1.0F / 60.0F);
            const Meow2::Math::Vec3& at = registry.get<Meow2::Scene::LocalTransform>(guard).value.position;
            sideways = std::max(sideways, std::abs(at.z));
            EXPECT_FALSE(std::abs(at.x) < 0.2F && std::abs(at.z) < 3.9F) << "in the wall";
        }
        const std::vector<std::string> errors = (*session)->scriptErrors();
        EXPECT_TRUE(errors.empty()) << errors.front();
        EXPECT_EQ(said(), "there");
        EXPECT_GT(sideways, 4.2F);
        EXPECT_NEAR(registry.get<Meow2::Scene::LocalTransform>(guard).value.position.x, 4.0F, 0.3F);
        EXPECT_EQ((*session)->navigation().status(guard), Meow2::Navigation::NavMoveStatus::Idle);
    }
};

/// @brief A game with ships in open space, in either language.
class GameFlightTest : public GameSessionTest
{
protected:
    /// @brief Plays a scene whose wing's script must call itself "done", with both ships where they belong.
    void check(Meow2::Scripting::ScriptLanguage language, const std::string& code)
    {
        if (!Meow2::Scripting::scriptLanguageAvailable(language))
        {
            GTEST_SKIP() << "built without the language";
        }
        const bool lua = language == Meow2::Scripting::ScriptLanguage::Lua;
        const std::string file = lua ? "Wing.lua" : "Wing.cs";
        const AssetId script = m_ids.next<Meow2::IdKind::Asset>();
        write(m_root / "Assets/Scripts" / file, code);
        write(m_root / "Assets/Scripts" / (file + ".meta"), std::format("id = \"{}\"\n", script.uuid()));
        ASSERT_TRUE(m_assets.scan("game").has_value());
        std::unique_ptr<Meow2::Scripting::DotNetLibrary> dotnet;
        if (!lua)
        {
            dotnet = std::make_unique<Meow2::Scripting::DotNetLibrary>(
                m_log, Meow2::Scripting::DotNetLibrary::defaultFolder());
        }
        Meow2::Game::GameWorld world{
            {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}}};
        world.newScene();
        auto& registry = world.scene().registry();
        const auto ship = [&](const char* name, Meow2::Math::Vec3 at)
        {
            const entt::entity entity = world.scene().create(name);
            world.hierarchy().add(entity, {.position = at, .rotation = {}});
            registry.emplace<Meow2::Navigation::FlightAgent>(entity);
            return entity;
        };
        const entt::entity leader = ship("Leader", {0, 0, 0});
        const entt::entity wing = ship("Wing", {20, 5, -30});
        world.hierarchy().add(world.scene().create("Rock"), {.position = {0, 50, 0}, .rotation = {}});
        registry.emplace<Meow2::Scripting::Script>(wing, Meow2::Scripting::Script{.scripts = {script}});
        auto session = Meow2::Game::GameSession::start({.world = world,
                                                        .jobs = m_jobs,
                                                        .log = m_log,
                                                        .physics = &m_physics,
                                                        .physics2D = &m_physics2D,
                                                        .dotnet = dotnet.get(),
                                                        .projectLanguage = language,
                                                        .reloadScripts = false});
        ASSERT_TRUE(session.has_value()) << session.error().message;
        const auto said = [&]
        {
            return registry.get<Meow2::Scene::NameComponent>(wing).name;
        };
        for (int i = 0; i < 60 * 40 && said() != "done" && (*session)->scriptErrors().empty(); ++i)
        {
            (*session)->fixedUpdate(1.0F / 60.0F);
        }
        const std::vector<std::string> errors = (*session)->scriptErrors();
        ASSERT_TRUE(errors.empty()) << errors.front();
        const Meow2::Math::Vec3& wingAt = registry.get<Meow2::Scene::LocalTransform>(wing).value.position;
        EXPECT_EQ(said(), "done") << std::format(
            "at {}, {}, {}; order {}, status {}; the leader's {}", wingAt.x, wingAt.y, wingAt.z,
            static_cast<int>(registry.get<Meow2::Navigation::FlightAgent>(wing).order),
            static_cast<int>((*session)->flight().status(wing)), static_cast<int>((*session)->flight().status(leader)));
        EXPECT_EQ((*session)->flight().agentCount(), 2U);
        const Meow2::Math::Vec3& at = registry.get<Meow2::Scene::LocalTransform>(leader).value.position;
        EXPECT_NEAR(at.z, 100.0F, 2.0F);
    }
};

// #370 T12, T13: orders from scripts, and what they answer.
TEST_F(GameFlightTest, ShipsFollowOrdersLua)
{
    check(Meow2::Scripting::ScriptLanguage::Lua, R"(
local Wing = {}
function Wing:onStart()
    local e, rock = self.entity, scene.find("Rock")
    self.leader = scene.find("Leader")
    assert(not pcall(rock.flyTo, rock, 1, 2, 3), "no FlightAgent")
    assert(not pcall(e.chase, e, e), "itself")
    assert(not pcall(e.chase, e, self.leader, -1), "distance")
    assert(not pcall(e.follow, e, self.leader, { 1, 2 }), "offset")
    assert(not e:isFlying(), "no order yet")
    e:setFlightVelocity({ 0, 0, 12 })
    assert(math.abs(e:flightVelocity()[3] - 12) < 0.001, "velocity")
    assert(self.leader:flyTo(0, 0, 100) == "running", "flyTo")
    assert(e:flee(rock, 10) == "running" and e:orbit(rock, 10) == "running" and e:isFlying(), "orders")
    assert(e:chase(self.leader, 5) == "running", "chase")
end
function Wing:onFixedUpdate()
    local e = self.entity
    if not self.caught then
        self.caught = e:chase(self.leader, 5) == "success"
    elseif e:follow(self.leader, { 6, 0, -6 }) == "success" and self.leader:flyTo(0, 0, 100) == "success" then
        local at, place, side = e:position(), self.leader:position(), self.leader:worldDirection(6, 0, -6)
        for i = 1, 3 do assert(math.abs(at[i] - place[i] - side[i]) < 2.5, "in formation") end
        e:stopFlying()
        assert(not e:isFlying(), "stopped")
        e:setName("done")
    end
end
return Wing
)");
}

TEST_F(GameFlightTest, ShipsFollowOrdersCSharp)
{
    check(Meow2::Scripting::ScriptLanguage::CSharp, R"(
public class Wing : Script
{
    Entity leader;
    bool caught;
    static void Check(bool right, string what) { if (!right) throw new Exception(what); }
    public void OnStart()
    {
        leader = Scene.Find("Leader");
        Entity.SetFlightVelocity(new double[] { 0, 0, 12 });
        Check(Math.Abs(Entity.FlightVelocity()[2] - 12) < 0.001, "velocity");
        Check(leader.FlyTo(0, 0, 100) == "running", "FlyTo");
        Check(Entity.Orbit(Scene.Find("Rock"), 10) == "running" && Entity.IsFlying(), "Orbit");
        Check(Entity.Flee(Scene.Find("Rock"), 10) == "running", "Flee");
    }
    public void OnFixedUpdate(float dt)
    {
        if (!caught) { caught = Entity.Chase(leader, 5) == "success"; }
        else if (Entity.Follow(leader, new double[] { 6, 0, -6 }) == "success"
            && leader.FlyTo(0, 0, 100) == "success")
        {
            Entity.StopFlying();
            Check(!Entity.IsFlying(), "stopped");
            Entity.SetName("done");
        }
    }
}
)");
}

// #329 T13, T14: a tree's action walks its character around a wall with moveTo(), and scripts ask the mesh questions.
TEST_F(GameNavigationTest, GuardWalksAroundAWallLua)
{
    check(Meow2::Scripting::ScriptLanguage::Lua, R"(
local Walker = {}
function Walker:onStart()
    local path = navigation.findPath(self.entity:position(), {4, 0, 0})
    assert(path.complete and path.length > 9 and #path.points >= 9, "findPath")
    assert(navigation.raycast({-4, 0, 0}, {4, 0, 0}).point[1] < 0, "raycast")
    assert(navigation.raycast({-4, 0, 0}, {-4, 0, 3}) == nil, "clear raycast")
    assert(navigation.nearestPoint({50, 0, 0}) == nil, "nearestPoint")
    assert(navigation.nearestPoint({9.9, 0, 0}, 2)[1] < 9.9, "nearestPoint inside")
    assert(navigation.randomPoint({-4, 0, 0}, 2)[1] < -1.9, "randomPoint")
    assert(self.entity:moveTo(99, 0, 0) == "failure", "nowhere")
    assert(not self.entity:isMoving(), "not moving")
end
function Walker:go(dt)
    local result = self.entity:moveTo(4, 0, 0)
    assert((result == "running") == self.entity:isMoving(), "isMoving")
    return result
end
function Walker:arrive()
    self.entity:stopMoving()
    self.entity:setName("there")
    return "running"
end
return Walker
)");
}

TEST_F(GameNavigationTest, GuardWalksAroundAWallCSharp)
{
    check(Meow2::Scripting::ScriptLanguage::CSharp, R"(
public class Walker : Script
{
    static void Check(bool right, string what) { if (!right) throw new Exception(what); }
    public void OnStart()
    {
        var path = Navigation.FindPath(Entity.Position(), new double[] { 4, 0, 0 })!;
        Check((bool)path["complete"]! && (double)path["length"]! > 9, "FindPath");
        Check(Navigation.Raycast(new double[] { -4, 0, 0 }, new double[] { 4, 0, 0 }) != null, "Raycast");
        Check(Navigation.NearestPoint(new double[] { 50, 0, 0 }).Length == 0, "NearestPoint"); // C# lists are never null
        Check(Navigation.RandomPoint(new double[] { -4, 0, 0 }, 2)[0] < -1.9, "RandomPoint");
    }
    public string Go(float dt) => Entity.MoveTo(4, 0, 0);
    public string Arrive(float dt)
    {
        Entity.StopMoving();
        Entity.SetName("there");
        return "running";
    }
}
)");
}

// #325 T13: a tree runs on the entity's Lua script: actions, a condition, arguments from the blackboard, a value of the
// entity's own, and an interruption the script is told about.
TEST_F(GameBehaviorTest, RunsBehaviorTreesLua)
{
    play(Meow2::Scripting::ScriptLanguage::Lua, c_luaGuard, false);
    if (m_session != nullptr)
    {
        checkPatrolThenChase();
    }
}

// #325 T13, in C#.
TEST_F(GameBehaviorTest, RunsBehaviorTreesCSharp)
{
    play(Meow2::Scripting::ScriptLanguage::CSharp, R"(
public class Guard : Script
{
    int steps;
    string said = "";
    void Say(string word)
    {
        said = said == "" ? word : said + " " + word;
        Entity.SetName(said);
    }
    public void OnFixedUpdate(float dt)
    {
        if (++steps == 10) Entity.SetBlackboard("alert", true);
    }
    public bool Alerted() => (bool)Entity.Blackboard("alert")!;
    public void PatrolStart(Record args) => Say("start");
    public string Patrol(float dt, Record args)
    {
        var p = Entity.Position();
        Entity.SetPosition(p[0] + Convert.ToDouble(args["speed"]) * dt, p[1], p[2]);
        return "running";
    }
    public void PatrolStop(string result) => Say("stop:" + result);
    public void Chase(float dt) => Say("chase");
}
)",
         false);
    if (m_session != nullptr)
    {
        checkPatrolThenChase();
    }
}

// #325: an entity that loses its component stops deciding, and its running action hears so.
TEST_F(GameBehaviorTest, RemovedComponentStopsTheTree)
{
    play(Meow2::Scripting::ScriptLanguage::Lua, c_luaGuard, false);
    if (m_session == nullptr)
    {
        return;
    }
    steps(3);
    m_world.scene().registry().remove<Meow2::Ai::BehaviorTreeComponent>(m_guard);
    steps(3);
    EXPECT_EQ(m_session->behaviorTrees(), 0U);
    EXPECT_EQ(m_session->behaviorOf(m_guard), nullptr);
    EXPECT_EQ(m_world.scene().registry().get<Meow2::Scene::NameComponent>(m_guard).name, "start stop:interrupted");
    EXPECT_NEAR(x(), 3 * 2.0F / 60.0F, 1e-4F) << "and nothing moves it any more";
}

// #325 T14: a tree changed while the game runs is used at once and keeps the blackboard; a broken one is reported and
// the old one runs on.
TEST_F(GameBehaviorTest, ReloadsBehaviorTrees)
{
    play(Meow2::Scripting::ScriptLanguage::Lua, c_luaGuard, true);
    if (m_session == nullptr)
    {
        return;
    }
    checkPatrolThenChase();
    const auto before = m_session->behaviorOf(m_guard)->tree();
    write(m_root / "Assets/Guard.m2tree", tree(7));
    m_session->update(1.0F); // looks for changes every half second
    m_session->fixedUpdate(1.0F / 60.0F);
    const Meow2::Ai::BehaviorRunner* runner = m_session->behaviorOf(m_guard);
    ASSERT_NE(runner, nullptr);
    EXPECT_NE(runner->tree(), before);
    const auto alert = runner->blackboard().get("alert");
    ASSERT_TRUE(alert.has_value());
    EXPECT_EQ(*alert, Meow2::Ai::Value{true});

    const auto working = runner->tree();
    write(m_root / "Assets/Guard.m2tree", "format = \"meow2.behaviortree\"\nversion = 1\nroot = 9\n");
    m_session->update(1.0F);
    m_session->fixedUpdate(1.0F / 60.0F);
    EXPECT_EQ(m_session->behaviorOf(m_guard)->tree(), working);
    ASSERT_FALSE(m_session->scriptErrors().empty());
    EXPECT_NE(m_session->scriptErrors().back().find("Guard.m2tree"), std::string::npos)
        << m_session->scriptErrors().back();
}
} // namespace

// #345 T10: a script changes an action's controls; the player's settings keep them for the next run, and what the game
//           asked of the mouse and gamepads ends with it.
TEST_F(GameSessionTest, ScriptsRebindActions)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without Lua";
    }
    using Meow2::Input::InputAction;
    using Meow2::Input::InputActions;
    write(m_root / "Assets/Scripts/Counter.lua", R"(return { onStart = function(self)
    input.lockMouse(true)
    input.setControls("Fire", { "F", "PadSouth" })
    input.setControls("Jump", {})
end }
)");
    Meow2::Game::GameWorld world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}}};
    const entt::entity entity = world.scene().create("Player");
    world.hierarchy().add(entity);
    world.scene().registry().emplace<Meow2::Scripting::Script>(entity,
                                                               Meow2::Scripting::Script{.scripts = {m_scriptId}});
    Meow2::Events::EventBus events{*std::pmr::new_delete_resource()};
    Meow2::Input::InputSystem input{events};
    const std::vector<InputAction> project{{.name = "Fire", .controls = {*Meow2::Input::parseControl("MouseLeft")}},
                                           {.name = "Jump", .controls = {*Meow2::Input::parseControl("Space")}},
                                           {.name = "Aim", .controls = {*Meow2::Input::parseControl("MouseRight")}}};
    InputActions actions{project};
    {
        const auto session = Meow2::Game::GameSession::start(
            {.world = world, .jobs = m_jobs, .log = m_log, .input = &input, .actions = &actions});
        ASSERT_TRUE(session) << session.error().message;
        EXPECT_TRUE((*session)->warnings().empty());
        EXPECT_TRUE(input.mouseLockWanted());
        std::vector<Meow2::GameUi::UiPointerEdge> edges;
        EXPECT_FALSE(Meow2::Game::uiPointerInput(input, 1.0F, 100, 100, edges).inside) << "it aims, it doesn't point";
    }
    EXPECT_FALSE(input.mouseLockWanted());

    Meow2::Config::Config config = Meow2::Config::Config::empty(m_root / "settings.toml", m_log);
    Meow2::Game::savePlayerControls(actions, config);
    EXPECT_EQ(config.getString("controls.Fire", ""), "F, PadSouth");
    EXPECT_FALSE(config.contains("controls.Aim")) << "only what the player changed";
    InputActions next{project};
    Meow2::Game::loadPlayerControls(config, next, m_log);
    EXPECT_EQ(next.find("Fire")->controls, actions.find("Fire")->controls);
    EXPECT_TRUE(next.find("Jump")->controls.empty());
    EXPECT_FALSE(next.isChanged("Aim"));

    next.resetControls();
    Meow2::Game::savePlayerControls(next, config);
    config.setString("controls.Aim", "Nope"); // edited by hand: skipped, not fatal
    InputActions last{project};
    Meow2::Game::loadPlayerControls(config, last, m_log);
    EXPECT_FALSE(last.isChanged("Fire"));
    EXPECT_FALSE(last.isChanged("Aim"));
}

// #349 T10: an explosion removes itself with what's under it once all of it is over, in a game only; pausing holds it.
TEST_F(GameSessionTest, EffectsRemoveThemselves)
{
    Meow2::Game::GameWorld world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}}};
    world.newScene();
    Meow2::Scene::Scene& scene = world.scene();
    const Meow2::Effects::ParticleEmitter burst{.loop = false,
                                                .duration = 0.05F,
                                                .rate = 0.0F,
                                                .burst = 10,
                                                .lifetimeMin = 0.1F,
                                                .lifetimeMax = 0.1F,
                                                .destroyWhenDone = true};
    const entt::entity explosion = scene.create("Explosion");
    world.hierarchy().add(explosion, {});
    scene.registry().emplace<Meow2::Effects::ParticleEmitter>(explosion, burst);
    const entt::entity smoke = scene.create("Smoke");
    world.hierarchy().add(smoke, {}, explosion);
    Meow2::Effects::ParticleEmitter slow = burst;
    slow.lifetimeMin = slow.lifetimeMax = 0.4F;
    slow.destroyWhenDone = false;
    scene.registry().emplace<Meow2::Effects::ParticleEmitter>(smoke, slow);
    for (int i = 0; i < 20; ++i) // while editing nothing goes
    {
        world.advanceEffects(0.1F);
        world.update(nullptr);
    }
    ASSERT_TRUE(scene.registry().valid(explosion));

    Meow2::Result<std::unique_ptr<Meow2::Game::GameSession>> session =
        Meow2::Game::GameSession::start({.world = world,
                                         .jobs = m_jobs,
                                         .log = m_log,
                                         .physics = &m_physics,
                                         .physics2D = &m_physics2D,
                                         .projectLanguage = Meow2::Scripting::ScriptLanguage::Lua,
                                         .reloadScripts = false});
    ASSERT_TRUE(session) << session.error().message;
    const auto frames = [&](int count)
    {
        for (int i = 0; i < count; ++i)
        {
            (*session)->update(0.05F);
            world.update(nullptr);
        }
    };
    frames(5);
    EXPECT_TRUE(scene.registry().valid(explosion)) << "its smoke still shows";
    (*session)->setPaused(true);
    frames(20);
    EXPECT_TRUE(scene.registry().valid(explosion));
    (*session)->setPaused(false);
    frames(8);
    EXPECT_FALSE(scene.registry().valid(explosion));
    EXPECT_FALSE(scene.registry().valid(smoke));
}
