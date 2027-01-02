/// @file
/// @brief Tests for scripting: the language-neutral API table and the Script component, and the contract every
///        language passes (Lua and C#, the same scenarios). Language tests skip in a build without it.

#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Audio/AudioComponents.h>
#include <Meow2/Audio/AudioScene.h>
#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Core/Time/TimeScale.h>
#include <Meow2/Effects/ComputeScene.h>
#include <Meow2/Effects/EffectScene.h>
#include <Meow2/Effects/NebulaScene.h>
#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Physics/CollisionLayers.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Physics/PhysicsScene.h>
#include <Meow2/Physics/PhysicsWorld.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Physics2D/PhysicsScene2D.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Platform/Input/InputActions.h>
#include <Meow2/Platform/Input/InputSystem.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/CameraShake.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Light.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>
#include <Meow2/Scripting/DotNetRuntimeFiles.h>
#include <Meow2/Scripting/ScriptApi.h>
#include <Meow2/Scripting/ScriptComponents.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <memory_resource>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Scripting;

constexpr float c_step = 1.0F / 60.0F;

/// @brief A scene with transforms and the Script component, scripts kept in memory, and input. A fixture for one
///        language (language()) skips in a build without it; a C# one gets a DotNetLibrary over the host built next to
///        the test executable.
class ScriptTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (const std::optional<ScriptLanguage> required = language())
        {
            if (!scriptLanguageAvailable(*required))
            {
                GTEST_SKIP() << "this build doesn't have the language (MEOW2_SCRIPTING_<LANG>)";
            }
            if (*required == ScriptLanguage::CSharp)
            {
                m_dotnet = std::make_unique<DotNetLibrary>(m_log, DotNetLibrary::defaultFolder());
            }
        }
        Scene::registerSceneComponents(m_components);
        registerScriptComponents(m_components);
        registerMore();
        m_components.registerAll(m_scene);
    }

    /// @brief Registers further components before the pools are made (the physics tests').
    virtual void registerMore() {}

    /// @brief The language the fixture's tests are written in; nothing for language-neutral tests.
    [[nodiscard]] virtual std::optional<ScriptLanguage> language() const
    {
        return std::nullopt;
    }

    /// @brief Adds a script to the in-memory "project".
    AssetId addScript(std::string path, std::string text)
    {
        const AssetId id = m_ids.next<IdKind::Asset>();
        m_sources[id] = ScriptSource{.path = std::move(path), .text = std::move(text)};
        return id;
    }

    /// @brief An entity with a transform and scripts.
    entt::entity make(std::string_view name, std::vector<AssetId> scripts = {})
    {
        const entt::entity entity = m_scene.create(name);
        m_transforms.add(entity);
        if (!scripts.empty())
        {
            m_scene.registry().emplace<Script>(entity, Script{.scripts = std::move(scripts)});
        }
        return entity;
    }

    /// @brief The ScriptScene over this fixture's scene and sources.
    std::unique_ptr<ScriptScene> scripts()
    {
        return std::make_unique<ScriptScene>(
            ScriptSceneDeps{.scene = m_scene,
                            .transforms = m_transforms,
                            .components = m_components,
                            .log = m_log,
                            .sourceOf = [this](AssetId id) -> Result<ScriptSource>
                            {
                                const auto found = m_sources.find(id);
                                if (found == m_sources.end())
                                {
                                    return fail(ErrorCode::NotFound, "no such script");
                                }
                                return found->second;
                            },
                            .input = &m_input,
                            .actions = &m_actions,
                            .physics = m_physics,
                            .audio = m_scriptAudio,
                            .animation = m_scriptAnimation,
                            .effects = m_scriptEffects,
                            .compute = m_scriptCompute,
                            .nebulas = m_scriptNebulas,
                            .time = m_scriptTime,
                            .cameraShake = m_scriptShake,
                            .viewAspect = m_viewAspect,
                            .prefabs = m_prefabs,
                            .readFile = [this](std::string_view path) -> Result<std::string>
                            {
                                const auto found = m_files.find(std::string{path});
                                if (found == m_files.end())
                                {
                                    return fail(ErrorCode::NotFound, std::format("{} doesn't exist", path));
                                }
                                return found->second;
                            },
                            .dotnet = m_dotnet.get(),
                            .projectLanguage = m_projectLanguage});
    }

    /// @brief Plays one frame of a script on a turret, 2 m in front of a base at (10, 0, 0) that looks along +X, and
    ///        checks where it ends up and the numbers it wrote into its name (#362).
    void runTurningScript(AssetId script)
    {
        const entt::entity base = make("Base");
        m_transforms.setLocal(base, {.position = {10.0F, 0.0F, 0.0F},
                                     .rotation = Math::fromEuler({0.0F, Math::toRadians(90.0F), 0.0F}),
                                     .scale = {1.0F, 1.0F, 1.0F}});
        const entt::entity turret = make("Turret", {script});
        m_transforms.setLocal(turret, {.position = {0.0F, 0.0F, 2.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
        m_transforms.setParent(turret, base);
        std::unique_ptr<ScriptScene> scene = scripts();
        const std::vector<std::string> report = scene->build();
        ASSERT_TRUE(report.empty()) << report.front();
        // Where it is; its front; the world's +X as it sees it; facing +Z: front and local rotation; then turning
        // back towards +X: what's left after 30° and after 90° more; nine turns of 10°; straight up; itself.
        EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(turret).name,
                  "120,0,0 10,0,0 0,0,10 0,0,10 0,-900,0 600 0 0,900,0 0,10,0 0,10,0 refused:2");
    }

    /// @brief The same in a 2D scene: the right side faces the target, and only Z turns (#362).
    void runTurningScript2D(AssetId script)
    {
        m_scene.registry().ctx().insert_or_assign(Scene::Environment{.mode = Scene::SceneMode::TwoD});
        const entt::entity ship = make("Ship", {script});
        std::unique_ptr<ScriptScene> scene = scripts();
        const std::vector<std::string> report = scene->build();
        ASSERT_TRUE(report.empty()) << report.front();
        EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(ship).name, "0,0,900 0,10,0 450 0,0,450");
    }

    /// @brief What `camera.worldToScreen` answers from a camera at z = -10 with a 90° view twice as wide as high: a
    ///        frame with the camera, one without (#362).
    void runScreenScript(AssetId script)
    {
        m_viewAspect = []
        {
            return 2.0F;
        };
        const entt::entity camera = make("Camera");
        m_transforms.setLocal(camera, {.position = {0.0F, 0.0F, -10.0F}, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
        Scene::Camera lens{.main = true};
        lens.lens.verticalFov = Math::toRadians(90.0F);
        m_scene.registry().emplace<Scene::Camera>(camera, lens);
        const entt::entity hud = make("Hud", {script});
        std::unique_ptr<ScriptScene> scene = scripts();
        const std::vector<std::string> report = scene->build();
        ASSERT_TRUE(report.empty()) << report.front();
        scene->update(1.0F / 60.0F);
        EXPECT_TRUE(scene->errors().empty()) << scene->errors().front();
        // x, y, edgeX, edgeY in hundredths; visible, behind; the angle; the distance. In the picture, off its right
        // side, behind and above, straight behind.
        EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(hud).name,
                  "75,75,75,75 in front 27 15 | 150,50,90,50 out front 0 41 | 50,75,50,90 out behind 90 11 | "
                  "50,50,50,10 out behind -90 10");
        m_scene.destroy(camera);
        scene->update(1.0F / 60.0F);
        EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(hud).name, "nil");
    }

    /// @brief Plays one frame of a script that writes what it reads from `input` into its entity's name, with keys, a
    ///        gamepad and the mouse in use, and checks what it read and what it changed (#345).
    void runActionScript(AssetId script)
    {
        const entt::entity entity = make("Player", {script});
        std::unique_ptr<ScriptScene> scene = scripts();
        const std::vector<std::string> report = scene->build();
        ASSERT_TRUE(report.empty()) << report.front();
        m_input.submit(Input::GamepadConnection{.gamepad = 1, .connected = true, .name = "Pad"});
        m_input.submit(Input::KeyInput{.key = Input::Key::W, .down = true});
        m_input.submit(Input::KeyInput{.key = Input::Key::D, .down = true});
        m_input.beginFrame();
        m_input.submit(Input::GamepadAxisInput{.gamepad = 1, .axis = Input::GamepadAxis::RightTrigger, .value = 0.6F});
        m_input.submit(Input::GamepadAxisInput{.gamepad = 1, .axis = Input::GamepadAxis::LeftX, .value = -1.0F});
        m_input.submit(Input::MouseMotionInput{.x = 3.0F, .y = -2.0F, .dx = 3.0F, .dy = -2.0F});
        m_input.submit(Input::MouseWheelInput{.y = 1.0F});
        m_input.beginFrame();
        scene->update(1.0F / 60.0F);
        EXPECT_TRUE(scene->errors().empty()) << scene->errors().front();
        // Fire held by the trigger, 0.5 past its dead zone; the stick to the left; W and D as a direction; the mouse;
        // what was pressed; then Fire's controls after a change and after the reset.
        EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name,
                  "true true 0.5 -1 0.71 3 -2 1 true false WheelUp F2 F,PadRightTrigger");
        EXPECT_TRUE(m_input.mouseLockWanted());
        const std::vector<Input::RumbleRequest> rumbles = m_input.takeRumbles();
        ASSERT_EQ(rumbles.size(), 1U);
        EXPECT_FLOAT_EQ(rumbles[0].high, 0.5F);
        EXPECT_EQ(m_actions.find("Fire")->controls, std::vector{Input::controlOf(Input::Key::F2)});
    }

    /// @brief Whether any error contains a text.
    static bool anyError(const ScriptScene& scene, std::string_view text)
    {
        return std::ranges::any_of(scene.errors(),
                                   [text](const std::string& error) { return error.find(text) != std::string::npos; });
    }

    /// @brief An entity's local position.
    Math::Vec3 position(entt::entity entity)
    {
        return m_scene.registry().get<Scene::LocalTransform>(entity).value.position;
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    UuidGenerator m_ids;
    Scene::ComponentRegistry m_components;
    Scene::Scene m_scene{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy m_transforms{m_scene, m_jobs};
    Events::EventBus m_events{*std::pmr::new_delete_resource()};
    Input::InputSystem m_input{m_events};
    Input::InputActions m_actions{std::vector<Input::InputAction>{
        {.name = "Fire", .controls = {Input::controlOf(Input::Key::F), *Input::parseControl("PadRightTrigger")}}}};
    std::map<AssetId, ScriptSource> m_sources;
    std::map<std::string, std::string> m_files;       ///< What `require` reads, by path.
    ScriptPhysics m_physics{};                        ///< The physics scripts see (set by the physics tests).
    ScriptAudio m_scriptAudio{};                      ///< The sound scripts hear (set by the audio tests).
    ScriptAnimation m_scriptAnimation{};              ///< What plays animations (set by the animation tests).
    Time::TimeScale* m_scriptTime = nullptr;          ///< Slow motion (set by the feel tests).
    Scene::CameraShake* m_scriptShake = nullptr;      ///< The camera's shake (likewise).
    Effects::EffectScene* m_scriptEffects = nullptr;  ///< The effects (set by the effect tests).
    Effects::ComputeScene* m_scriptCompute = nullptr; ///< The compute shaders (set by their tests).
    Effects::NebulaScene* m_scriptNebulas = nullptr;  ///< The nebulas (set by the nebula tests).
    std::function<float()> m_viewAspect;              ///< The picture's shape (set by the worldToScreen tests).
    ScriptPrefabs m_prefabs{};                        ///< What makes copies of prefabs (set by the spawn tests).
    std::unique_ptr<DotNetLibrary> m_dotnet;          ///< C# fixtures' runtime (started by the first C# script).
    std::optional<ScriptLanguage> m_projectLanguage;  ///< The project's one language; unset: every language runs.
};

/// @brief The contract in Lua: skipped in a build without it.
class LuaScriptTest : public ScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::Lua;
    }
};

/// @brief The contract in C#: skipped in a build without it.
class CSharpScriptTest : public ScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::CSharp;
    }
};
} // namespace

// #276 T1: every API function has a module, a unique name, a description and named parameters; entity functions
//          take the entity first, so every language can bind them as methods.
TEST(ScriptApi, EveryFunctionDescribed)
{
    std::set<std::pair<std::string_view, std::string_view>> names;
    const std::set<std::string_view> modules{"entity",     "scene", "input", "time", "log",  "physics", "physics2d",
                                             "navigation", "audio", "regex", "game", "save", "camera",  "nebula"};
    ASSERT_FALSE(scriptApi().empty());
    for (const ApiFunction& function : scriptApi())
    {
        EXPECT_TRUE(modules.contains(function.module)) << function.module;
        EXPECT_FALSE(function.name.empty());
        EXPECT_FALSE(function.description.empty()) << function.name;
        EXPECT_NE(function.call, nullptr) << function.name;
        EXPECT_TRUE(names.emplace(function.module, function.name).second)
            << function.module << "." << function.name << " twice";
        bool optional = false; // only trailing parameters may be optional
        for (const ApiParam& param : function.params)
        {
            EXPECT_FALSE(param.name.empty()) << function.name;
            EXPECT_TRUE(param.optional || !optional) << function.name << ": a required parameter after an optional one";
            optional = optional || param.optional;
        }
        if (function.module == "entity")
        {
            ASSERT_FALSE(function.params.empty()) << function.name;
            EXPECT_EQ(function.params[0].kind, ValueKind::Entity) << function.name;
        }
        EXPECT_EQ(findApi(function.module, function.name), &function);
    }
    EXPECT_EQ(findApi("scene", "nope"), nullptr);
}

// #276 T1: callApi() checks the count and kinds, and turns whole numbers into numbers and back.
TEST_F(ScriptTest, CallApiChecksArguments)
{
    const entt::entity entity = make("Box");
    ApiContext context{.scene = m_scene,
                       .transforms = m_transforms,
                       .components = m_components,
                       .log = m_log,
                       .input = nullptr,
                       .phase = ScriptPhase::Update,
                       .delta = 0.0F,
                       .seconds = 0.0,
                       .script = {}};
    const ApiFunction* setPosition = findApi("entity", "setPosition");
    ASSERT_NE(setPosition, nullptr);
    const std::vector<ScriptValue> wholeNumbers{ScriptEntity{entity}, std::int64_t{1}, 2.5, std::int64_t{-3}};
    ASSERT_TRUE(callApi(*setPosition, context, wholeNumbers));
    EXPECT_FLOAT_EQ(position(entity).x, 1.0F);
    EXPECT_FLOAT_EQ(position(entity).z, -3.0F);

    const std::vector<ScriptValue> tooFew{ScriptEntity{entity}, 1.0};
    const Result<ScriptValue> few = callApi(*setPosition, context, tooFew);
    ASSERT_FALSE(few);
    EXPECT_NE(few.error().message.find("takes 4 arguments"), std::string::npos) << few.error().message;

    const std::vector<ScriptValue> wrongKind{ScriptEntity{entity}, std::string{"x"}, 0.0, 0.0};
    const Result<ScriptValue> wrong = callApi(*setPosition, context, wrongKind);
    ASSERT_FALSE(wrong);
    EXPECT_NE(wrong.error().message.find("x must be number, not string"), std::string::npos) << wrong.error().message;

    m_scene.destroy(entity);
    const Result<ScriptValue> gone =
        callApi(*findApi("entity", "name"), context, std::vector<ScriptValue>{ScriptEntity{entity}});
    ASSERT_FALSE(gone);
    EXPECT_NE(gone.error().message.find("doesn't exist"), std::string::npos);
    EXPECT_EQ(callApi(*findApi("entity", "valid"), context, std::vector<ScriptValue>{ScriptEntity{entity}})->index(),
              ScriptValue{false}.index());
}

// #276 T2: a Script with two scripts (and an empty slot) is saved and read back unchanged.
TEST_F(ScriptTest, ScriptComponentRoundTrip)
{
    const AssetId first = m_ids.next<IdKind::Asset>();
    const AssetId second = m_ids.next<IdKind::Asset>();
    const entt::entity entity = make("Hero", {first, AssetId{}, second});
    const Result<std::string> text = Assets::writeScene(m_scene, m_components);
    ASSERT_TRUE(text) << text.error().message;
    EXPECT_NE(text->find("[entity.Script]"), std::string::npos) << *text;

    Scene::Scene copy{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
    Scene::TransformHierarchy copyTransforms{copy, m_jobs};
    m_components.registerAll(copy);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, copyTransforms, m_components);
    ASSERT_TRUE(read) << read.error().message;
    const std::optional<entt::entity> found = copy.find(m_scene.idOf(entity));
    ASSERT_TRUE(found);
    const std::vector<AssetId> expected{first, AssetId{}, second};
    EXPECT_EQ(copy.registry().get<Script>(*found).scripts, expected);
}

// #276 T3: onStart runs once for every instance before the steps, then onFixedUpdate and onUpdate with their
//          deltas, and onDestroy at the end; one script drives two entities with separate state.
TEST_F(LuaScriptTest, LifecycleOrder)
{
    const AssetId counter = addScript("Scripts/Counter.lua", R"(
local Counter = {}
function Counter:onStart()
    self.calls = "start"
    self.fixed = 0
end
function Counter:onFixedUpdate(dt)
    self.fixed = self.fixed + 1
    self.calls = self.calls .. ",fixed"
    assert(math.abs(dt - 1 / 60) < 1e-6, "fixed delta " .. dt)
end
function Counter:onUpdate(dt)
    self.calls = self.calls .. ",update"
    self.entity:setName(self.calls .. "#" .. self.fixed)
end
function Counter:onDestroy()
    log.info("destroyed " .. self.entity:name())
end
return Counter
)");
    const entt::entity a = make("A", {counter});
    const entt::entity b = make("B", {counter});
    std::unique_ptr<ScriptScene> scene = scripts();
    EXPECT_TRUE(scene->build().empty());
    EXPECT_EQ(scene->instanceCount(), 2U);
    EXPECT_EQ(scene->scriptCount(), 1U);
    scene->fixedUpdate(c_step);
    scene->fixedUpdate(c_step);
    scene->update(0.02F);
    scene->fixedUpdate(c_step);
    scene->update(0.02F);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(a).name, "start,fixed,fixed,update,fixed,update#3");
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(b).name, "start,fixed,fixed,update,fixed,update#3");
    EXPECT_NEAR(scene->seconds(), 3.0 * static_cast<double>(c_step), 1e-9);
    scene->shutdown();
    EXPECT_EQ(scene->instanceCount(), 0U);
    EXPECT_EQ(scene->errors().size(), 0U);
}

// #276 T4: a script moves its entity through setPosition() and through the generic get/set of LocalTransform, and
//          the hierarchy follows (the world transform updates).
TEST_F(LuaScriptTest, MovesEntity)
{
    const AssetId mover = addScript("Scripts/Mover.lua", R"(
local Mover = { speed = 2 }
function Mover:onUpdate(dt)
    local p = self.entity:position()
    self.entity:setPosition(p[1] + self.speed * dt, p[2], p[3])
    local s = self.entity:get("LocalTransform", "scale")
    self.entity:set("LocalTransform", "scale", { x = s[1], y = 3, z = s[3] })
end
return Mover
)");
    const entt::entity box = make("Box", {mover});
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    scene->update(0.5F);
    scene->update(0.5F);
    EXPECT_FLOAT_EQ(position(box).x, 2.0F);
    EXPECT_FLOAT_EQ(m_scene.registry().get<Scene::LocalTransform>(box).value.scale.y, 3.0F);
    m_transforms.update();
    EXPECT_FLOAT_EQ(m_scene.registry().get<Scene::WorldTransform>(box).matrix._41, 2.0F);
    EXPECT_EQ(scene->errors().size(), 0U);
}

// #276 T5: input.isDown() sees held keys, wasPressed() the frame's presses in onUpdate and the latched ones in
//          onFixedUpdate; an unknown key name is an error with the script's line.
TEST_F(LuaScriptTest, ReadsInput)
{
    const AssetId reader = addScript("Scripts/Reader.lua", R"(
local Reader = {}
function Reader:onUpdate()
    self.entity:setName(tostring(input.isDown("W")) .. "," .. tostring(input.wasPressed("space")))
end
function Reader:onFixedUpdate()
    if input.wasPressed("Space") then self.entity:setName("jump") end
end
return Reader
)");
    const AssetId typo =
        addScript("Scripts/Typo.lua", "return { onUpdate = function() return input.isDown('Wup') end }");
    const entt::entity entity = make("Player", {reader});
    make("Other", {typo});
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());

    m_input.submit(Input::KeyInput{.key = Input::Key::W, .down = true});
    m_input.submit(Input::KeyInput{.key = Input::Key::Space, .down = true});
    m_input.beginFrame();
    scene->update(c_step);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "true,true");
    scene->fixedUpdate(c_step);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "jump");
    EXPECT_TRUE(anyError(
        *scene,
        "Scripts/Typo.lua:1: input.isDown: there's no input action, key, mouse button or gamepad control 'Wup'"))
        << (scene->errors().empty() ? std::string{} : scene->errors().front());
}

// #276 T6: scripts create entities (with a transform), find them by name and ID, re-parent and destroy them (with
//          their children).
TEST_F(LuaScriptTest, ChangesLights)
{
    const AssetId flicker = addScript("Scripts/Flicker.lua", R"(
local Flicker = {}
function Flicker:onUpdate(dt)
    self.entity:set("Light", "intensity", self.entity:get("Light", "intensity") * dt)
    self.entity:set("Light", "color", { 1, 0.5, 0.25, 1 })
    self.entity:set("Light", "enabled", false)
    self.entity:set("Light", "type", "spot")
end
return Flicker
)");
    const entt::entity lamp = make("Lamp", {flicker});
    m_scene.registry().emplace<Scene::Light>(lamp, Scene::Light{.intensity = 4.0F});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    scene->update(0.5F);
    const Scene::Light& light = m_scene.registry().get<Scene::Light>(lamp);
    EXPECT_FLOAT_EQ(light.intensity, 2.0F);
    EXPECT_FLOAT_EQ(light.color.g, 0.5F);
    EXPECT_FALSE(light.enabled);
    EXPECT_EQ(light.type, Scene::LightType::Spot);
    EXPECT_EQ(scene->errors().size(), 0U);
}

// #351: scripts read and change the scene's settings, such as the sky.
TEST_F(LuaScriptTest, ChangesSceneSettings)
{
    const AssetId warp = addScript("Scripts/Warp.lua", R"(
local Warp = {}
function Warp:onUpdate(dt)
    scene.setSetting("Environment", "sunElevation", scene.setting("Environment", "sunElevation") - 10)
    scene.setSetting("Environment", "sky", "space")
    scene.setSetting("Environment", "nebulaColor", { 1, 0.5, 0.25, 1 })
    assert(scene.setting("Environment", "sky") == "space")
    scene.randomizeSky(5, true)
    assert(scene.setting("Environment", "skySeed") == 5)
    assert(not pcall(scene.randomizeSky, -1))
    assert(not pcall(scene.setSetting, "Environment", "sky", "ocean"))
    assert(not pcall(scene.setSetting, "Environment", "sky", self.entity))
    assert(not pcall(scene.setting, "Environment", "nope"))
    assert(not pcall(scene.setting, "Light", "intensity"))
end
return Warp
)");
    static_cast<void>(make("Ship", {warp}));
    Scene::setEnvironment(m_scene, Scene::Environment{.sunElevation = 40.0F});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    scene->update(0.5F);
    ASSERT_EQ(scene->errors().size(), 0U) << scene->errors().front();
    const Scene::Environment sky = Scene::environment(m_scene);
    EXPECT_FLOAT_EQ(sky.sunElevation, 30.0F);
    EXPECT_EQ(sky.sky, Scene::SkyKind::Space);
    EXPECT_FLOAT_EQ(sky.nebulaColor.g, 0.5F);
}

TEST_F(LuaScriptTest, CreatesAndDestroysEntities)
{
    const AssetId spawnerScript = addScript("Scripts/Spawner.lua", R"(
local Spawner = {}
function Spawner:onStart()
    local bullet = scene.create("Bullet")
    bullet:setPosition(1, 2, 3)
    assert(scene.find("Bullet") == bullet, "found by name")
    assert(scene.findById(bullet:id()) == bullet, "found by id")
    assert(scene.find("Nobody") == nil)
    bullet:setParent(self.entity)
    assert(bullet:parent() == self.entity)
    local old = scene.find("Old")
    old:destroy()
    assert(not old:valid())
end
return Spawner
)");
    const entt::entity spawner = make("Spawner", {spawnerScript});
    const entt::entity old = make("Old");
    const entt::entity child = m_scene.create("OldChild");
    m_transforms.add(child, {}, old);
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    EXPECT_FALSE(m_scene.contains(old));
    EXPECT_FALSE(m_scene.contains(child));
    entt::entity bullet = entt::null;
    for (const auto [entity, name] : m_scene.registry().view<Scene::NameComponent>().each())
    {
        if (name.name == "Bullet")
        {
            bullet = entity;
        }
    }
    ASSERT_TRUE(bullet != entt::null);
    EXPECT_FLOAT_EQ(position(bullet).z, 3.0F);
    EXPECT_EQ(m_scene.registry().get<Scene::Parent>(bullet).entity, spawner);
}

// #276 T7: a syntax error is reported with the script's path and line, and makes no instance; the others run.
TEST_F(LuaScriptTest, SyntaxErrorHasFileAndLine)
{
    const AssetId broken =
        addScript("Scripts/Broken.lua", "local Broken = {}\n\nfunction Broken:onStart(\nreturn Broken\n");
    const AssetId fine = addScript("Scripts/Fine.lua", "return {}");
    make("A", {broken, fine});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_EQ(report.size(), 1U);
    EXPECT_NE(report[0].find("Scripts/Broken.lua:4:"), std::string::npos) << report[0];
    EXPECT_EQ(scene->instanceCount(), 1U);
}

// #276 T8: a runtime error stops that instance only, once, with path and line; another entity's instance runs on.
TEST_F(LuaScriptTest, RuntimeErrorStopsInstance)
{
    const AssetId failing = addScript("Scripts/Failing.lua", R"(
local Failing = {}
function Failing:onUpdate()
    self.ticks = (self.ticks or 0) + 1
    if self.entity:name() == "Bad" then
        local nothing = nil
        return nothing.field
    end
    self.entity:set("LocalTransform", "position", { self.ticks, 0, 0 })
end
return Failing
)");
    const entt::entity bad = make("Bad", {failing});
    const entt::entity good = make("Good", {failing});
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    for (int i = 0; i < 3; ++i)
    {
        scene->update(c_step);
    }
    EXPECT_EQ(scene->stoppedCount(), 1U);
    ASSERT_EQ(scene->errors().size(), 1U) << "logged once, not every frame";
    EXPECT_NE(scene->errors()[0].find("Scripts/Failing.lua:7:"), std::string::npos) << scene->errors()[0];
    EXPECT_NE(scene->errors()[0].find("onUpdate"), std::string::npos) << scene->errors()[0];
    EXPECT_FLOAT_EQ(position(good).x, 3.0F);
    EXPECT_FLOAT_EQ(position(bad).x, 0.0F);
}

// #276 T9: a changed script is run again: its instances keep their state, use the new functions, and a stopped one
//          starts again; an edit with a syntax error keeps the old version running.
TEST_F(LuaScriptTest, HotReloadKeepsState)
{
    const AssetId script = addScript("Scripts/Tick.lua", R"(
local Tick = {}
function Tick:onUpdate() self.count = (self.count or 0) + 1; self.entity:setName("v1:" .. self.count) end
return Tick
)");
    const entt::entity entity = make("Ticker", {script});
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    scene->update(c_step);
    scene->update(c_step);
    EXPECT_TRUE(scene->reloadChanged().empty()) << "nothing changed";

    m_sources[script].text = "return { onUpdate = function(self) error('broken') end }";
    EXPECT_TRUE(scene->reloadChanged().empty());
    scene->update(c_step);
    EXPECT_EQ(scene->stoppedCount(), 1U);

    m_sources[script].text = "local T = {}\nfunction T:onUpdate( end\nreturn T";
    const std::vector<std::string> broken = scene->reloadChanged();
    ASSERT_EQ(broken.size(), 1U);
    EXPECT_NE(broken[0].find("Scripts/Tick.lua:2:"), std::string::npos) << broken[0];

    m_sources[script].text = R"(
local Tick = {}
function Tick:onUpdate() self.count = self.count + 10; self.entity:setName("v2:" .. self.count) end
return Tick
)";
    EXPECT_TRUE(scene->reloadChanged().empty());
    EXPECT_EQ(scene->stoppedCount(), 0U);
    scene->update(c_step);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "v2:12");
}

// #276 T10: scripts can't reach files, the OS, other code or the debug library.
TEST_F(LuaScriptTest, Sandboxed)
{
    const AssetId probe = addScript("Scripts/Probe.lua", R"(
local missing = {}
for _, name in ipairs({ "io", "os", "package", "debug", "load", "dofile", "loadfile" }) do
    if _G[name] ~= nil then missing[#missing + 1] = name end
end
assert(#missing == 0, "reachable: " .. table.concat(missing, ","))
assert(string.format("%d", 3) == "3" and math.floor(2.5) == 2, "the safe libraries are there")
return {}
)");
    make("Probe", {probe});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    EXPECT_TRUE(report.empty()) << report.front();
}

// #276 T11: a script in a language no one runs is reported and skipped; the others run.
TEST_F(LuaScriptTest, UnknownLanguageWarns)
{
    const AssetId python = addScript("Scripts/Thing.py", "print('hi')");
    const AssetId lua = addScript("Scripts/Thing.lua", "return {}");
    make("A", {python, lua});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_EQ(report.size(), 1U);
    EXPECT_NE(report[0].find("Scripts/Thing.py"), std::string::npos) << report[0];
    EXPECT_EQ(scene->instanceCount(), 1U);
}

// #292 T9: a project's scripts are in its one language: a script in the other is reported and makes no instance;
//          the ids and names of the languages round-trip.
TEST_F(LuaScriptTest, OnlyTheProjectLanguage)
{
    const AssetId lua = addScript("Scripts/Mover.lua", "return {}");
    const AssetId csharp = addScript("Scripts/Mover.cs", "public class Mover : Script {}");
    make("A", {lua, csharp});

    m_projectLanguage = ScriptLanguage::Lua;
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_EQ(report.size(), 1U);
    EXPECT_NE(report[0].find("Scripts/Mover.cs"), std::string::npos) << report[0];
    EXPECT_NE(report[0].find("this project's scripts are Lua"), std::string::npos) << report[0];
    EXPECT_EQ(scene->instanceCount(), 1U);

    m_projectLanguage = ScriptLanguage::CSharp;
    scene = scripts();
    const std::vector<std::string> other = scene->build();
    EXPECT_TRUE(std::ranges::any_of(other, [](const std::string& line)
                                    { return line.find("Scripts/Mover.lua") != std::string::npos; }));

    for (const ScriptLanguage language : {ScriptLanguage::Lua, ScriptLanguage::CSharp})
    {
        EXPECT_EQ(scriptLanguageFromId(scriptLanguageId(language)), language);
    }
    EXPECT_EQ(scriptLanguageId(ScriptLanguage::CSharp), "csharp");
    EXPECT_EQ(scriptLanguageName(ScriptLanguage::CSharp), "C#");
    EXPECT_FALSE(scriptLanguageFromId("Lua").has_value()); // ids are exact
}

// #276 T12: the Lua state's memory is counted under MemTag::Scripting (with memory tracking).
TEST_F(LuaScriptTest, MemoryTagged)
{
    if constexpr (!Memory::c_memoryTrackingAvailable)
    {
        GTEST_SKIP() << "no memory tracking in this build";
    }
    const std::size_t before = Memory::globalTracker().stats(Memory::MemTag::Scripting).currentBytes;
    const AssetId script = addScript("Scripts/Big.lua", R"(
local Big = {}
function Big:onStart() self.items = {} for i = 1, 1000 do self.items[i] = { i, tostring(i) } end end
return Big
)");
    make("Big", {script});
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    EXPECT_GT(Memory::globalTracker().stats(Memory::MemTag::Scripting).currentBytes, before + 10'000);
    scene.reset();
    EXPECT_EQ(Memory::globalTracker().stats(Memory::MemTag::Scripting).currentBytes, before);
}

namespace
{
/// @brief The contract with physics: a 3D and a 2D world and their scenes, built by startPhysics() once the test made
///        its entities. Skipped in a build without physics (or the language).
class PhysicsTest : public ScriptTest
{
protected:
    void SetUp() override
    {
        ScriptTest::SetUp();
        if (IsSkipped())
        {
            return;
        }
        if (!Physics::physicsAvailable())
        {
            GTEST_SKIP() << "this build has no physics";
        }
        m_library = std::make_unique<Physics::PhysicsLibrary>(m_log);
        Result<std::unique_ptr<Physics::PhysicsWorld>> world =
            Physics::PhysicsWorld::create({.library = *m_library, .jobs = m_jobs, .log = m_log}, {});
        ASSERT_TRUE(world) << world.error().message;
        m_world = std::move(*world);
        if (Physics2D::physicsAvailable())
        {
            m_library2D = std::make_unique<Physics2D::PhysicsLibrary2D>(m_log);
            Result<std::unique_ptr<Physics2D::PhysicsWorld2D>> world2D =
                Physics2D::PhysicsWorld2D::create({.library = *m_library2D, .jobs = m_jobs, .log = m_log}, {});
            ASSERT_TRUE(world2D) << world2D.error().message;
            m_world2D = std::move(*world2D);
        }
    }

    void TearDown() override
    {
        m_bodies2D.reset(); // bodies before their worlds
        m_bodies.reset();
        m_world2D.reset();
        m_world.reset();
    }

    void registerMore() override
    {
        Physics::registerPhysicsComponents(m_components);
        Physics2D::registerPhysics2DComponents(m_components);
    }

    /// @brief Makes the bodies of the entities made so far and hands the worlds to scripts().
    void startPhysics()
    {
        if (m_layers.count() > 1)
        {
            // Worlds with the test's layers instead of the ones SetUp() made.
            m_world = std::move(
                *Physics::PhysicsWorld::create({.library = *m_library, .jobs = m_jobs, .log = m_log},
                                               {.layerCount = m_layers.count(), .layerMasks = m_layers.masks()}));
            if (m_world2D)
            {
                m_world2D = std::move(*Physics2D::PhysicsWorld2D::create(
                    {.library = *m_library2D, .jobs = m_jobs, .log = m_log},
                    {.layerCount = m_layers.count(), .layerMasks = m_layers.masks()}));
            }
        }
        m_bodies = std::make_unique<Physics::PhysicsScene>(Physics::PhysicsSceneDeps{.scene = m_scene,
                                                                                     .transforms = m_transforms,
                                                                                     .world = *m_world,
                                                                                     .meshes = m_meshes,
                                                                                     .meshOf = {},
                                                                                     .log = m_log,
                                                                                     .layers = &m_layers});
        EXPECT_TRUE(m_bodies->build().empty());
        if (m_world2D)
        {
            m_bodies2D = std::make_unique<Physics2D::PhysicsScene2D>(Physics2D::PhysicsScene2DDeps{
                .scene = m_scene, .transforms = m_transforms, .world = *m_world2D, .log = m_log, .layers = &m_layers});
            EXPECT_TRUE(m_bodies2D->build().empty());
        }
        m_physics = ScriptPhysics{.scene = m_bodies.get(),
                                  .world = m_world.get(),
                                  .scene2D = m_bodies2D.get(),
                                  .world2D = m_world2D.get(),
                                  .layers = &m_layers};
    }

    /// @brief Plays a second of a script that spins its entity's body the way the entity's name says, and checks the
    ///        bodies (#362).
    void runSpinScript(AssetId script)
    {
        if (!m_world2D)
        {
            GTEST_SKIP() << "this build has no 2D physics";
        }
        const auto add = [this, script](std::string_view name, float x)
        {
            const entt::entity entity = makeAt(name, {x, 0.0F, 0.0F}, {script});
            m_scene.registry().emplace<Physics::RigidBody>(
                entity, Physics::RigidBody{.mass = 1.0F, .angularDamping = 0.0F, .gravityScale = 0.0F});
            m_scene.registry().emplace<Physics::Collider>(entity,
                                                          Physics::Collider{.shape = Physics::ColliderShape::Sphere});
            return entity;
        };
        const entt::entity set = add("Set", 0.0F);
        const entt::entity kicked = add("Kicked", 5.0F);
        const entt::entity pushed = add("Pushed", 10.0F);
        const entt::entity aimed = add("Aimed", 15.0F);
        const entt::entity flat = makeAt("Flat", {0.0F, 0.0F, 0.0F}, {script});
        m_scene.registry().emplace<Physics2D::RigidBody2D>(flat, Physics2D::RigidBody2D{.gravityScale = 0.0F});
        m_scene.registry().emplace<Physics2D::Collider2D>(flat);
        startPhysics();
        std::unique_ptr<ScriptScene> scene = scripts();
        const std::vector<std::string> report = scene->build();
        ASSERT_TRUE(report.empty()) << report.front();
        play(*scene, 60);
        EXPECT_TRUE(scene->errors().empty()) << scene->errors().front();
        EXPECT_EQ(nameOf(set), "0,90,0");
        const auto front = [this](entt::entity entity)
        {
            return Math::rotate(m_scene.registry().get<Scene::LocalTransform>(entity).value.rotation,
                                {0.0F, 0.0F, 1.0F});
        };
        EXPECT_NEAR(front(set).x, 1.0F, 0.01F) << "a quarter turn in a second";
        // A sphere of 1 kg and 0.5 m: 0.1 kg·m².
        EXPECT_NEAR(m_world->angularVelocity(*m_bodies->bodyOf(kicked)).x, 1.0F, 0.02F);
        EXPECT_NEAR(m_world->angularVelocity(*m_bodies->bodyOf(pushed)).z, 1.0F, 0.02F);
        EXPECT_NEAR(front(aimed).x, -1.0F, 1e-3F) << "the body took the turn the script gave its entity";
        EXPECT_NEAR(m_world2D->angularVelocity(*m_bodies2D->bodyOf(flat)), Math::toRadians(90.0F), 1e-3F);
        EXPECT_EQ(nameOf(flat), "0,0,90");
    }

    /// @brief Plays a step of a script that looks for an enemy behind a friend, in 3D and 2D (#362).
    void runSweepScript(AssetId script)
    {
        if (!m_world2D)
        {
            GTEST_SKIP() << "this build has no 2D physics";
        }
        m_layers =
            *Physics::CollisionLayers::create({{.name = "Friends", .ignores = {}}, {.name = "Enemies", .ignores = {}}});
        const auto add = [this](std::string_view name, Math::Vec3 position, std::string layer)
        {
            const entt::entity entity = makeAt(name, position);
            m_scene.registry().emplace<Physics::PhysicsLayer>(entity, Physics::PhysicsLayer{std::move(layer)});
            return entity;
        };
        const Physics::Collider box{.size = {1.0F, 1.0F, 1.0F}};
        m_scene.registry().emplace<Physics::Collider>(add("Friend", {0.0F, 0.0F, 5.0F}, "Friends"), box);
        m_scene.registry().emplace<Physics::Collider>(add("Enemy", {0.8F, 0.0F, 10.0F}, "Enemies"), box);
        m_scene.registry().emplace<Physics2D::Collider2D>(add("Friend2D", {5.0F, 0.0F, 0.0F}, "Friends"));
        m_scene.registry().emplace<Physics2D::Collider2D>(add("Enemy2D", {10.0F, 0.8F, 0.0F}, "Enemies"));
        const entt::entity eye = makeAt("Eye", {}, {script});
        startPhysics();
        std::unique_ptr<ScriptScene> scene = scripts();
        const std::vector<std::string> report = scene->build();
        ASSERT_TRUE(report.empty()) << report.front();
        play(*scene, 1);
        EXPECT_TRUE(scene->errors().empty()) << scene->errors().front();
        // Ray: the friend, or with the enemies' layer only, a near miss. A sphere and a box of half a metre hit it
        // (the sphere at its corner). Overlaps: the friend, unless it's ignored or of another layer.
        EXPECT_EQ(nameOf(eye), "Friend 45,nil,Enemy 91,Enemy 90,1,0,0 "
                               "Friend2D 45,nil,Enemy2D 91,Enemy2D 90,1,0,0 refused:4");
    }

    /// @brief Plays `steps` fixed steps as the editor does: scripts, the physics steps, then the events.
    void play(ScriptScene& scripts, int steps)
    {
        for (int i = 0; i < steps; ++i)
        {
            scripts.fixedUpdate(c_step);
            m_bodies->step(c_step);
            if (m_bodies2D)
            {
                m_bodies2D->step(c_step);
            }
            scripts.dispatchPhysicsEvents();
            scripts.update(c_step);
        }
    }

    /// @brief An entity with a transform at a position.
    entt::entity makeAt(std::string_view name, Math::Vec3 position, std::vector<AssetId> scripts = {})
    {
        const entt::entity entity = make(name, std::move(scripts));
        m_transforms.setLocal(entity, {.position = position, .rotation = {}, .scale = {1.0F, 1.0F, 1.0F}});
        m_transforms.update();
        return entity;
    }

    /// @brief An entity's name.
    std::string nameOf(entt::entity entity)
    {
        return m_scene.registry().get<Scene::NameComponent>(entity).name;
    }

    std::unique_ptr<Physics::PhysicsLibrary> m_library;
    std::unique_ptr<Physics2D::PhysicsLibrary2D> m_library2D;
    Physics::CollisionMeshes m_meshes;
    std::unique_ptr<Physics::PhysicsWorld> m_world;
    std::unique_ptr<Physics2D::PhysicsWorld2D> m_world2D;
    std::unique_ptr<Physics::PhysicsScene> m_bodies;
    std::unique_ptr<Physics2D::PhysicsScene2D> m_bodies2D;
    Physics::CollisionLayers m_layers; ///< The project's (set before startPhysics()).
};

/// @brief The physics contract in Lua.
class LuaPhysicsTest : public PhysicsTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::Lua;
    }
};

/// @brief The physics contract in C#.
class CSharpPhysicsTest : public PhysicsTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::CSharp;
    }
};
} // namespace

// #278 T1: trailing parameters may be left out (or nil); the count error says the range.
TEST_F(ScriptTest, OptionalParameters)
{
    const entt::entity entity = make("Box");
    ApiContext context{.scene = m_scene,
                       .transforms = m_transforms,
                       .components = m_components,
                       .log = m_log,
                       .input = nullptr,
                       .phase = ScriptPhase::Update,
                       .delta = 0.0F,
                       .seconds = 0.0,
                       .script = {},
                       .physics = {}};
    const ApiFunction* raycast = findApi("physics", "raycast");
    ASSERT_NE(raycast, nullptr);
    const std::vector<double> origin{0.0, 0.0, 0.0};
    const std::vector<double> forward{0.0, 0.0, 1.0};
    const std::vector<ScriptValue> three{origin, forward, 10.0};
    const Result<ScriptValue> withoutIgnore = callApi(*raycast, context, three);
    ASSERT_TRUE(withoutIgnore) << withoutIgnore.error().message;
    EXPECT_TRUE(std::holds_alternative<std::monostate>(*withoutIgnore)) << "no world: nothing is hit";
    const std::vector<ScriptValue> nilIgnore{origin, forward, 10.0, ScriptValue{}};
    EXPECT_TRUE(callApi(*raycast, context, nilIgnore));

    const std::vector<ScriptValue> two{origin, forward};
    const Result<ScriptValue> few = callApi(*raycast, context, two);
    ASSERT_FALSE(few);
    EXPECT_NE(few.error().message.find("takes 3 to 5 arguments, not 2"), std::string::npos) << few.error().message;

    // addForce's z may be left out: the count is accepted, and it fails only because the entity has no body.
    const std::vector<ScriptValue> planar{ScriptEntity{entity}, 1.0, 2.0};
    const Result<ScriptValue> force = callApi(*findApi("entity", "addForce"), context, planar);
    ASSERT_FALSE(force);
    EXPECT_NE(force.error().message.find("no physics body"), std::string::npos) << force.error().message;
}

// #278 T2: property text reads as the default's kind (or is refused), and values print back the same way.
TEST_F(ScriptTest, PropertyValuesByKind)
{
    EXPECT_EQ(*parsePropertyValue("true", ValueKind::Bool), ScriptValue{true});
    EXPECT_EQ(*parsePropertyValue(" false ", ValueKind::Bool), ScriptValue{false});
    EXPECT_FALSE(parsePropertyValue("yes", ValueKind::Bool));
    EXPECT_EQ(*parsePropertyValue(" 42 ", ValueKind::Int), ScriptValue{std::int64_t{42}});
    EXPECT_FALSE(parsePropertyValue("4.5", ValueKind::Int));
    EXPECT_EQ(*parsePropertyValue("-2.5", ValueKind::Number), ScriptValue{-2.5});
    EXPECT_FALSE(parsePropertyValue("fast", ValueKind::Number));
    EXPECT_EQ(*parsePropertyValue(" hi there", ValueKind::String), ScriptValue{std::string{" hi there"}});
    EXPECT_EQ(*parsePropertyValue("1, 2 3", ValueKind::Numbers), (ScriptValue{std::vector<double>{1.0, 2.0, 3.0}}));
    EXPECT_FALSE(parsePropertyValue("1, x", ValueKind::Numbers));
    EXPECT_FALSE(parsePropertyValue("1", ValueKind::Entity));

    EXPECT_EQ(formatPropertyValue(ScriptValue{true}), "true");
    EXPECT_EQ(formatPropertyValue(ScriptValue{std::int64_t{-7}}), "-7");
    EXPECT_EQ(formatPropertyValue(ScriptValue{0.1}), "0.1");
    EXPECT_EQ(formatPropertyValue(ScriptValue{std::vector<double>{1.0, 2.5}}), "1, 2.5");
    EXPECT_EQ(kindOf(*parsePropertyValue(formatPropertyValue(ScriptValue{0.1}), ValueKind::Number)), ValueKind::Number);

    const std::optional<PropertyOverride> property = splitProperty(" speed =5=6");
    ASSERT_TRUE(property);
    EXPECT_EQ(property->name, "speed");
    EXPECT_EQ(property->value, "5=6");
    EXPECT_FALSE(splitProperty("speed"));
    EXPECT_FALSE(splitProperty(" =5"));
}

// #278 T3: Script version 2 saves the property overrides; a version 1 file reads with none, and a file written for
//          version 1 leaves them out.
TEST_F(ScriptTest, ScriptComponentMigrates)
{
    const AssetId script = m_ids.next<IdKind::Asset>();
    const entt::entity entity = make("Hero", {script});
    m_scene.registry().get<Script>(entity).properties = {"speed=5", "label=a b"};
    const Result<std::string> current = Assets::writeScene(m_scene, m_components);
    ASSERT_TRUE(current) << current.error().message;
    EXPECT_NE(current->find("Script = 2"), std::string::npos) << *current;
    EXPECT_NE(current->find("properties = ["), std::string::npos) << *current;

    const Result<std::string> old = Assets::writeScene(m_scene, m_components, {.componentVersions = {{"Script", 1}}});
    ASSERT_TRUE(old) << old.error().message;
    EXPECT_NE(old->find("Script = 1"), std::string::npos) << *old;
    EXPECT_EQ(old->find("properties"), std::string::npos) << *old;

    for (const std::string* text : {&*current, &*old})
    {
        Scene::Scene copy{m_ids, *std::pmr::new_delete_resource(), m_jobs.threadCount()};
        Scene::TransformHierarchy copyTransforms{copy, m_jobs};
        m_components.registerAll(copy);
        const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, copyTransforms, m_components);
        ASSERT_TRUE(read) << read.error().message;
        const std::optional<entt::entity> found = copy.find(m_scene.idOf(entity));
        ASSERT_TRUE(found);
        const Script& loaded = copy.registry().get<Script>(*found);
        EXPECT_EQ(loaded.scripts, (std::vector<AssetId>{script}));
        EXPECT_EQ(loaded.properties,
                  (text == &*current ? std::vector<std::string>{"speed=5", "label=a b"} : std::vector<std::string>{}));
    }
}

// #278 T4: an entity's property overrides start its instance (as the default's kind; a whole-number default takes a
//          fraction too); others keep the defaults; bad text and unknown names are reported and change nothing.
TEST_F(LuaScriptTest, PropertiesOverrideDefaults)
{
    const AssetId mover = addScript("Scripts/Mover.lua", R"(
local Mover = { speed = 2, label = "a", enabled = true, offset = { 1, 2, 3 } }
function Mover:onStart()
    self.entity:setName(string.format("%s|%s|%s|%s|%s", tostring(self.speed), self.label, tostring(self.enabled),
        tostring(self.offset[3]), math.type(self.speed)))
end
return Mover
)");
    const entt::entity tuned = make("Tuned", {mover});
    m_scene.registry().get<Script>(tuned).properties = {"speed=5.5", "label=hello", "enabled=false", "offset=4 5 6"};
    const entt::entity plain = make("Plain", {mover});
    const entt::entity wrong = make("Wrong", {mover});
    m_scene.registry().get<Script>(wrong).properties = {"speed=fast", "missing=1", "nonsense"};

    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    EXPECT_EQ(report.size(), 3U);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(tuned).name, "5.5|hello|false|6.0|float");
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(plain).name, "2|a|true|3|integer");
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(wrong).name, "2|a|true|3|integer");
    EXPECT_TRUE(anyError(*scene, "Scripts/Mover.lua: property speed: 'fast' isn't a number"));
    EXPECT_TRUE(anyError(*scene, "none of its scripts has a property missing"));
    EXPECT_TRUE(anyError(*scene, "\"nonsense\" isn't name=value"));
}

// #278 T5: describeScript() lists a script's properties (sorted, with what it requires; not functions, tables by
//          name or private names), and refuses a script that doesn't load or whose top level never ends.
TEST_F(LuaScriptTest, DescribesProperties)
{
    m_files["Scripts/util.lua"] = "return { scale = 4 }";
    const ReadScriptFile read = [this](std::string_view path) -> Result<std::string>
    {
        const auto found = m_files.find(std::string{path});
        return found != m_files.end() ? Result<std::string>{found->second}
                                      : Result<std::string>{fail(ErrorCode::NotFound, "missing")};
    };
    const Result<std::vector<ScriptProperty>> properties = describeScript({.path = "Scripts/S.lua", .text = R"(
local util = require("util")
local S = { speed = 2.5, count = 3, name = "x", on = true, path = { 1, 2 }, _hidden = 1, nested = { a = 1 },
            empty = {}, scale = util.scale }
function S:onUpdate() end
return S
)"},
                                                                          read);
    ASSERT_TRUE(properties) << properties.error().message;
    std::vector<std::string> names;
    for (const ScriptProperty& property : *properties)
    {
        names.push_back(property.name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"count", "name", "on", "path", "scale", "speed"}));
    EXPECT_EQ((*properties)[0].value, ScriptValue{std::int64_t{3}});
    EXPECT_EQ((*properties)[3].value, (ScriptValue{std::vector<double>{1.0, 2.0}}));
    EXPECT_EQ((*properties)[4].value, ScriptValue{std::int64_t{4}});
    EXPECT_EQ((*properties)[5].value, ScriptValue{2.5});

    const Result<std::vector<ScriptProperty>> endless =
        describeScript({.path = "Scripts/Loop.lua", .text = "while true do end\nreturn {}"}, read);
    ASSERT_FALSE(endless);
    EXPECT_NE(endless.error().message.find("endless loop"), std::string::npos) << endless.error().message;

    const Result<std::vector<ScriptProperty>> broken =
        describeScript({.path = "Scripts/Bad.lua", .text = "return {\n  speed = \n"}, read);
    ASSERT_FALSE(broken);
    EXPECT_NE(broken.error().message.find("Scripts/Bad.lua:"), std::string::npos) << broken.error().message;

    EXPECT_FALSE(describeScript({.path = "Scripts/Thing.py", .text = ""}, read));
}

// #278 T6: require runs a file once (relative to the requiring file, `.lua` optional) and hands every script the same
//          value; going above the mount, a missing file and a cycle are errors with the requiring line.
TEST_F(LuaScriptTest, RequiresModules)
{
    m_files["Scripts/lib/math2.lua"] = R"(
local calls = 0
return { add = function(a, b) calls = calls + 1 return a + b end, calls = function() return calls end }
)";
    m_files["Scripts/shared.lua"] = "return { tag = 'shared' }";
    m_files["Scripts/lib/uses.lua"] = "return require('../shared').tag";
    const AssetId main = addScript("Scripts/Main.lua", R"(
local m = require("lib/math2")
local again = require("./lib/math2.lua")
local tag = require("lib/uses")
local Main = {}
function Main:onStart()
    assert(m == again, "a module runs once")
    self.entity:setName(tag .. ":" .. m.add(1, 2) .. ":" .. m.calls())
end
return Main
)");
    const entt::entity a = make("A", {main});
    const entt::entity b = make("B", {main});
    m_files["Scripts/a.lua"] = "return require('b')";
    m_files["Scripts/b.lua"] = "return require('a')";
    const AssetId outside = addScript("Scripts/Outside.lua", "\nreturn require('../../secret')");
    const AssetId missing = addScript("Scripts/Missing.lua", "\n\nreturn require('nope')");
    const AssetId cycle = addScript("Scripts/Cycle.lua", "return require('a')");
    make("C", {outside, missing, cycle});

    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    EXPECT_EQ(report.size(), 3U);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(a).name, "shared:3:1");
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(b).name, "shared:3:2");
    EXPECT_TRUE(anyError(*scene, "Scripts/Outside.lua:2: require \"../../secret\": goes above its mount"));
    EXPECT_TRUE(anyError(*scene, "Scripts/Missing.lua:3: require \"nope\": Scripts/nope.lua doesn't exist"));
    EXPECT_TRUE(anyError(*scene, "requires itself"));
}

// #278 T7: editing a required file reloads the scripts that use it: they see its new value and keep their state.
TEST_F(LuaScriptTest, HotReloadsRequiredModule)
{
    m_files["Scripts/settings.lua"] = "return { value = 1 }";
    const AssetId script = addScript("Scripts/User.lua", R"(
local settings = require("settings")
local User = {}
function User:onUpdate()
    self.ticks = (self.ticks or 0) + 1
    self.entity:setName("v" .. settings.value .. "#" .. self.ticks)
end
return User
)");
    const entt::entity entity = make("User", {script});
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    scene->update(c_step);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "v1#1");
    EXPECT_TRUE(scene->reloadChanged().empty());
    scene->update(c_step);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "v1#2");

    m_files["Scripts/settings.lua"] = "return { value = 2 }";
    EXPECT_TRUE(scene->reloadChanged().empty());
    scene->update(c_step);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "v2#3");

    m_files.erase("Scripts/settings.lua"); // gone: the script can't load again, and runs on as it was
    EXPECT_EQ(scene->reloadChanged().size(), 1U);
    scene->update(c_step);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "v2#4");
}

// #278 T8: scripts push bodies with forces and impulses, set and read velocities; a body function on an entity
//          without a body stops that instance with a clear error.
TEST_F(LuaPhysicsTest, ForcesAndVelocity)
{
    const AssetId pusher = addScript("Scripts/Pusher.lua", R"(
local Pusher = {}
function Pusher:onStart()
    self.entity:setVelocity(1, 0, 0)
    self.entity:addImpulse(0, 2)
end
function Pusher:onFixedUpdate() self.entity:addForce(0, 0, 10) end
function Pusher:onUpdate()
    local v = self.entity:velocity()
    self.entity:setName(string.format("%.1f,%.1f,%.1f", v[1], v[2], v[3]))
end
return Pusher
)");
    const AssetId bodiless = addScript("Scripts/Bodiless.lua", "return { onStart = function(self) "
                                                               "self.entity:addForce(1, 0, 0) end }");
    const entt::entity ball = makeAt("Ball", {0.0F, 10.0F, 0.0F}, {pusher});
    m_scene.registry().emplace<Physics::RigidBody>(
        ball, Physics::RigidBody{.mass = 1.0F, .linearDamping = 0.0F, .gravityScale = 0.0F});
    m_scene.registry().emplace<Physics::Collider>(ball, Physics::Collider{.shape = Physics::ColliderShape::Sphere});
    makeAt("Ghost", {}, {bodiless});
    startPhysics();

    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_EQ(report.size(), 1U);
    EXPECT_NE(report[0].find("no physics body"), std::string::npos) << report[0];
    play(*scene, 60);
    // 1 m/s along x kept, 2 N·s on 1 kg upwards, 10 N for 1 s along z.
    const Math::Vec3 velocity = m_world->linearVelocity(*m_bodies->bodyOf(ball));
    EXPECT_NEAR(velocity.x, 1.0F, 0.05F);
    EXPECT_NEAR(velocity.y, 2.0F, 0.05F);
    EXPECT_NEAR(velocity.z, 10.0F, 0.3F);
    EXPECT_EQ(nameOf(ball), std::format("{:.1f},{:.1f},{:.1f}", velocity.x, velocity.y, velocity.z));
}

// #325 T18: a script walks a CharacterController: a wall stops it, velocity() tells, it jumps, and setPosition
//           teleports it; on an entity without a controller that's an error.
TEST_F(LuaPhysicsTest, WalksCharacters)
{
    const AssetId steer = addScript("Scripts/Steer.lua", R"(
local Steer = { steps = 0 }
function Steer:onFixedUpdate()
    self.steps = self.steps + 1
    self.entity:walk(4, 0)
    if self.steps == 100 then self.entity:jump() end
    if self.steps == 200 then self.entity:setPosition(5, 0, 0) end
end
function Steer:onUpdate()
    self.entity:setName(string.format("%.1f %s", math.abs(self.entity:velocity()[1]), self.entity:isOnGround()))
end
return Steer
)");
    const AssetId ghost =
        addScript("Scripts/Ghost.lua", "return { onStart = function(self) self.entity:walk(1, 0) end }");
    const entt::entity walker = makeAt("Walker", {}, {steer});
    m_scene.registry().emplace<Physics::CharacterController>(walker, Physics::CharacterController{.moveSpeed = 1.0F});
    const entt::entity floor = makeAt("Floor", {0.0F, -0.5F, 0.0F});
    m_scene.registry().emplace<Physics::Collider>(floor, Physics::Collider{.size = {40.0F, 1.0F, 40.0F}});
    const entt::entity wall = makeAt("Wall", {3.0F, 1.0F, 0.0F});
    m_scene.registry().emplace<Physics::Collider>(wall, Physics::Collider{.size = {0.5F, 4.0F, 10.0F}});
    makeAt("Ghost", {}, {ghost});
    startPhysics();

    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_EQ(report.size(), 1U);
    EXPECT_NE(report[0].find("is no character"), std::string::npos) << report[0];
    const auto position = [this, walker]
    {
        return m_scene.registry().get<Scene::LocalTransform>(walker).value.position;
    };

    // 4 m/s, past its move speed of 1: at the wall within a second, and held there.
    play(*scene, 30);
    EXPECT_NEAR(position().x, 2.0F, 0.2F);
    play(*scene, 60);
    EXPECT_NEAR(position().x, 2.45F, 0.1F) << "a radius from the wall's face at 2.75";
    EXPECT_NEAR(position().y, 0.0F, 0.05F);
    EXPECT_EQ(nameOf(walker), "0.0 true") << "what it really moved at, not what was asked";
    EXPECT_NEAR(m_scene.registry().get<Scene::LocalTransform>(walker).value.rotation.w, 1.0F, 1e-4F)
        << "the script turns it, not the controller";

    // The script jumps at step 100, and at step 200 puts it on the wall's other side, where it walks on.
    play(*scene, 25);
    EXPECT_GT(position().y, 0.6F);
    EXPECT_TRUE(nameOf(walker).ends_with("false")) << nameOf(walker);
    play(*scene, 85 + 30);
    EXPECT_NEAR(position().x, 5.0F + 4.0F * 31.0F / 60.0F, 0.2F) << "teleported by setPosition";
    EXPECT_NEAR(position().y, 0.0F, 0.05F);
    EXPECT_EQ(scene->errors().size(), 1U) << "only the one that is no character";
}

// #325 T18: the same for a CharacterController2D, which walks along x.
TEST_F(LuaPhysicsTest, WalksCharacters2D)
{
    if (!Physics2D::physicsAvailable())
    {
        GTEST_SKIP() << "this build has no 2D physics";
    }
    const AssetId steer = addScript("Scripts/Steer.lua", R"(
local Steer = { steps = 0 }
function Steer:onFixedUpdate()
    self.steps = self.steps + 1
    self.entity:walk(4)
    if self.steps == 100 then self.entity:jump() end
    if self.steps == 200 then self.entity:setPosition(5, 0, 0) end
end
function Steer:onUpdate()
    self.entity:setName(string.format("%.1f %s", math.abs(self.entity:velocity()[1]), self.entity:isOnGround()))
end
return Steer
)");
    const entt::entity walker = makeAt("Walker", {}, {steer});
    m_scene.registry().emplace<Physics2D::CharacterController2D>(walker);
    const entt::entity floor = makeAt("Floor", {0.0F, -0.5F, 0.0F});
    m_scene.registry().emplace<Physics2D::Collider2D>(floor, Physics2D::Collider2D{.width = 40.0F, .height = 1.0F});
    const entt::entity wall = makeAt("Wall", {3.0F, 2.0F, 0.0F});
    m_scene.registry().emplace<Physics2D::Collider2D>(wall, Physics2D::Collider2D{.width = 0.5F, .height = 8.0F});
    startPhysics();
    std::unique_ptr<ScriptScene> scene = scripts();
    EXPECT_TRUE(scene->build().empty());
    const auto position = [this, walker]
    {
        return m_scene.registry().get<Scene::LocalTransform>(walker).value.position;
    };
    play(*scene, 90);
    EXPECT_GT(position().x, 2.0F);
    EXPECT_LT(position().x, 2.75F) << "the wall holds it";
    EXPECT_TRUE(nameOf(walker).ends_with("true")) << nameOf(walker);
    play(*scene, 25);
    EXPECT_GT(position().y, 0.6F) << "jumped";
    play(*scene, 85 + 30);
    EXPECT_NEAR(position().x, 5.0F + 4.0F * 31.0F / 60.0F, 0.2F) << "teleported, and walks on";
    EXPECT_TRUE(scene->errors().empty());
}

// #278 T9: physics.raycast finds the first body (with point, normal and distance; `ignore` skips one; nothing hit is
//          nil) and physics.overlapSphere the entities around a point.
TEST_F(LuaPhysicsTest, QueriesFindEntities)
{
    const AssetId eye = addScript("Scripts/Eye.lua", R"(
local Eye = {}
function Eye:onUpdate()
    local wall = scene.find("Wall")
    local hit = physics.raycast({ 0, 1, 0 }, { 0, 0, 1 }, 100)
    local ignored = physics.raycast({ 0, 1, 0 }, { 0, 0, 1 }, 100, wall)
    local miss = physics.raycast({ 0, 1, 0 }, { 0, 0, -1 }, 100)
    local near = physics.overlapSphere({ 0, 1, 5 }, 1)
    self.entity:setName(string.format("%s|%.2f|%.2f|%.2f|%s|%s|%d|%s", hit.entity:name(), hit.distance,
        hit.point[3], hit.normal[3], tostring(ignored), tostring(miss), #near, near[1]:name()))
end
return Eye
)");
    const entt::entity wall = makeAt("Wall", {0.0F, 1.0F, 5.0F});
    m_scene.registry().emplace<Physics::Collider>(wall, Physics::Collider{.size = {2.0F, 2.0F, 1.0F}});
    const entt::entity viewer = makeAt("Eye", {}, {eye});
    startPhysics();
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    play(*scene, 1);
    EXPECT_EQ(nameOf(viewer), "Wall|4.50|4.50|-1.00|nil|nil|1|Wall") << scene->errors().size();
    EXPECT_EQ(scene->errors().size(), 0U);
}

// #278 T10: contact and sensor events reach both entities' scripts: a ball falls through a sensor (enter, then exit)
//           onto a floor; each side's normal points from itself towards the other.
TEST_F(LuaPhysicsTest, CollisionAndTriggerEvents)
{
    const AssetId listener = addScript("Scripts/Listener.lua", R"(
-- Notes by entity name in a table all instances share (names stay as they are, so `other:name()` reads true).
seen = seen or {}
local Listener = {}
local function note(self, text)
    local name = self.entity:name()
    seen[name] = (seen[name] or "") .. text .. ";"
end
local report -- found once: its name changes
function Listener:onUpdate()
    report = report or scene.find("Report")
    if self.entity:name() == "Floor" then
        report:setName((seen.Ball or "") .. "|" .. (seen.Floor or "") .. "|" .. (seen.Zone or ""))
    end
end
function Listener:onCollisionEnter(other, point, normal)
    note(self, string.format("enter:%s:%.0f:%d", other:name(), normal[2], #point))
end
function Listener:onCollisionExit(other) note(self, "exit:" .. other:name()) end
function Listener:onTriggerEnter(other) note(self, "in:" .. other:name()) end
function Listener:onTriggerExit(other) note(self, "out:" .. other:name()) end
return Listener
)");
    const entt::entity floor = makeAt("Floor", {0.0F, -0.5F, 0.0F}, {listener});
    m_scene.registry().emplace<Physics::Collider>(floor, Physics::Collider{.size = {20.0F, 1.0F, 20.0F}});
    const entt::entity zone = makeAt("Zone", {0.0F, 1.5F, 0.0F}, {listener});
    m_scene.registry().emplace<Physics::Collider>(zone, Physics::Collider{.size = {4.0F, 0.5F, 4.0F}, .sensor = true});
    const entt::entity ball = makeAt("Ball", {0.0F, 3.0F, 0.0F}, {listener});
    m_scene.registry().emplace<Physics::RigidBody>(ball);
    const entt::entity reportEntity = make("Report");
    m_scene.registry().emplace<Physics::Collider>(ball, Physics::Collider{.shape = Physics::ColliderShape::Sphere});
    startPhysics();
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    play(*scene, 120);
    EXPECT_EQ(scene->errors().size(), 0U);
    const std::string report = nameOf(reportEntity);
    const std::string seen = report.substr(0, report.find('|'));
    const std::size_t in = seen.find("in:Zone;");
    const std::size_t out = seen.find("out:Zone;");
    const std::size_t landed = seen.find("enter:Floor:-1:3;");
    ASSERT_NE(in, std::string::npos) << seen;
    ASSERT_NE(out, std::string::npos) << seen;
    ASSERT_NE(landed, std::string::npos) << seen;
    EXPECT_LT(in, out);
    EXPECT_LT(out, landed);
    EXPECT_NE(report.find("|enter:Ball:1:3;"), std::string::npos) << report;
    EXPECT_NE(report.find("|in:Ball;out:Ball;"), std::string::npos) << report;
}

// #278 T11: the same in 2D: an impulse without z, contacts with two-number points and normals, physics2d queries.
TEST_F(LuaPhysicsTest, Physics2D)
{
    if (!m_world2D)
    {
        GTEST_SKIP() << "this build has no 2D physics";
    }
    const AssetId roller = addScript("Scripts/Roller.lua", R"(
local Roller = { seen = "" }
function Roller:onStart() self.entity:addImpulse(1, 0) end
function Roller:onCollisionEnter(other, point, normal)
    self.seen = string.format("%s:%d:%.0f", other:name(), #normal, normal[2])
end
function Roller:onUpdate()
    local below = physics2d.raycast({ 0, 10 }, { 0, -1 }, 20, self.entity)
    local around = physics2d.overlapCircle({ 0, -0.5 }, 0.2)
    self.entity:setName(string.format("%s|%s|%d", self.seen, below and below.entity:name() or "nil", #around))
end
return Roller
)");
    const entt::entity ground = makeAt("Ground", {0.0F, -0.5F, 0.0F});
    m_scene.registry().emplace<Physics2D::Collider2D>(ground, Physics2D::Collider2D{.width = 40.0F});
    const entt::entity ball = makeAt("Ball", {0.0F, 1.0F, 0.0F}, {roller});
    m_scene.registry().emplace<Physics2D::RigidBody2D>(ball);
    m_scene.registry().emplace<Physics2D::Collider2D>(
        ball, Physics2D::Collider2D{.shape = Physics2D::ColliderShape2D::Circle});
    startPhysics();
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    play(*scene, 90);
    EXPECT_EQ(scene->errors().size(), 0U);
    EXPECT_EQ(nameOf(ball), "Ground:2:-1|Ground|1");
    EXPECT_GT(position(ball).x, 0.3F) << "the impulse rolled it along x";
}

// ---- C# (#280): the same contract as Lua, in C# scripts on .NET -----------------------------------------------------

// #280 T1: OnStart once per instance, then OnFixedUpdate and OnUpdate with their deltas, OnDestroy at the end; one
//          script drives two entities with separate state.
TEST_F(CSharpScriptTest, LifecycleOrder)
{
    const AssetId counter = addScript("Scripts/Counter.cs", R"(
public class Counter : Script
{
    string calls = "";
    int fixedSteps;
    public void OnStart() => calls = "start";
    public void OnFixedUpdate(float dt)
    {
        ++fixedSteps;
        calls += ",fixed";
        if (Math.Abs(dt - 1.0f / 60) > 1e-6f) throw new Exception($"fixed delta {dt}");
    }
    public void OnUpdate(float dt)
    {
        calls += ",update";
        Entity.SetName($"{calls}#{fixedSteps}");
    }
    public void OnDestroy() => Log.Info("destroyed " + Entity.Name());
}
)");
    const entt::entity a = make("A", {counter});
    const entt::entity b = make("B", {counter});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    EXPECT_EQ(scene->instanceCount(), 2U);
    scene->fixedUpdate(c_step);
    scene->fixedUpdate(c_step);
    scene->update(0.02F);
    scene->fixedUpdate(c_step);
    scene->update(0.02F);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(a).name, "start,fixed,fixed,update,fixed,update#3");
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(b).name, "start,fixed,fixed,update,fixed,update#3");
    scene->shutdown();
    EXPECT_EQ(scene->instanceCount(), 0U);
    EXPECT_EQ(scene->errors().size(), 0U);
}

// #280 T2: SetPosition and the generic Get/Set of LocalTransform move the entity; the hierarchy follows.
TEST_F(CSharpScriptTest, MovesEntity)
{
    const AssetId mover = addScript("Scripts/Mover.cs", R"(
public class Mover : Script
{
    public double Speed = 2;
    public void OnUpdate(float dt)
    {
        double[] p = Entity.Position();
        Entity.SetPosition(p[0] + Speed * dt, p[1], p[2]);
        var s = (double[])Entity.Get("LocalTransform", "scale")!;
        Entity.Set("LocalTransform", "scale", new double[] { s[0], 3, s[2] });
    }
}
)");
    const entt::entity box = make("Box", {mover});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    scene->update(0.5F);
    scene->update(0.5F);
    EXPECT_FLOAT_EQ(position(box).x, 2.0F);
    EXPECT_FLOAT_EQ(m_scene.registry().get<Scene::LocalTransform>(box).value.scale.y, 3.0F);
    m_transforms.update();
    EXPECT_FLOAT_EQ(m_scene.registry().get<Scene::WorldTransform>(box).matrix._41, 2.0F);
    EXPECT_EQ(scene->errors().size(), 0U);
}

// #280 T3: Input reads held keys and presses per phase; an unknown key is an error with path and line.
TEST_F(CSharpScriptTest, ReadsInput)
{
    const AssetId reader = addScript("Scripts/Reader.cs", R"(
public class Reader : Script
{
    public void OnUpdate() => Entity.SetName($"{Input.IsDown("W")},{Input.WasPressed("space")}".ToLowerInvariant());
    public void OnFixedUpdate()
    {
        if (Input.WasPressed("Space")) Entity.SetName("jump");
    }
}
)");
    const AssetId typo = addScript("Scripts/Typo.cs", "public class Typo : Script\n{\n"
                                                      "    public void OnUpdate() => Input.IsDown(\"Wup\");\n}\n");
    const entt::entity entity = make("Player", {reader});
    make("Other", {typo});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();

    m_input.submit(Input::KeyInput{.key = Input::Key::W, .down = true});
    m_input.submit(Input::KeyInput{.key = Input::Key::Space, .down = true});
    m_input.beginFrame();
    scene->update(c_step);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "true,true");
    scene->fixedUpdate(c_step);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "jump");
    EXPECT_TRUE(anyError(
        *scene, "Scripts/Typo.cs:3: input.isDown: there's no input action, key, mouse button or gamepad control 'Wup'"))
        << (scene->errors().empty() ? std::string{} : scene->errors().front());
}

// #280 T4: scripts create entities, find them by name and ID, re-parent and destroy them.
TEST_F(CSharpScriptTest, ChangesLights)
{
    const AssetId flicker = addScript("Scripts/Flicker.cs", R"(
public class Flicker : Script
{
    public void OnUpdate(float dt)
    {
        Entity.Set("Light", "intensity", (double)Entity.Get("Light", "intensity")! * dt);
        Entity.Set("Light", "color", new double[] { 1, 0.5, 0.25, 1 });
        Entity.Set("Light", "enabled", false);
        Entity.Set("Light", "type", "spot");
    }
}
)");
    const entt::entity lamp = make("Lamp", {flicker});
    m_scene.registry().emplace<Scene::Light>(lamp, Scene::Light{.intensity = 4.0F});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    scene->update(0.5F);
    const Scene::Light& light = m_scene.registry().get<Scene::Light>(lamp);
    EXPECT_FLOAT_EQ(light.intensity, 2.0F);
    EXPECT_FLOAT_EQ(light.color.g, 0.5F);
    EXPECT_FALSE(light.enabled);
    EXPECT_EQ(light.type, Scene::LightType::Spot);
    EXPECT_EQ(scene->errors().size(), 0U);
}

TEST_F(CSharpScriptTest, CreatesAndDestroysEntities)
{
    const AssetId spawnerScript = addScript("Scripts/Spawner.cs", R"(
public class Spawner : Script
{
    public void OnStart()
    {
        Entity bullet = Scene.Create("Bullet");
        bullet.SetPosition(1, 2, 3);
        Check(Scene.Find("Bullet") == bullet, "found by name");
        Check(Scene.FindById(bullet.Id()) == bullet, "found by id");
        Check(Scene.Find("Nobody").IsNone, "nobody is none");
        bullet.SetParent(Entity);
        Check(bullet.Parent() == Entity, "parent");
        Entity old = Scene.Find("Old");
        old.Destroy();
        Check(!old.Valid(), "destroyed");
    }
    static void Check(bool ok, string what)
    {
        if (!ok) throw new Exception(what);
    }
}
)");
    const entt::entity spawner = make("Spawner", {spawnerScript});
    const entt::entity old = make("Old");
    const entt::entity child = m_scene.create("OldChild");
    m_transforms.add(child, {}, old);
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    EXPECT_FALSE(m_scene.contains(old));
    EXPECT_FALSE(m_scene.contains(child));
    entt::entity bullet = entt::null;
    for (const auto [entity, name] : m_scene.registry().view<Scene::NameComponent>().each())
    {
        if (name.name == "Bullet")
        {
            bullet = entity;
        }
    }
    ASSERT_TRUE(bullet != entt::null);
    EXPECT_FLOAT_EQ(position(bullet).z, 3.0F);
    EXPECT_EQ(m_scene.registry().get<Scene::Parent>(bullet).entity, spawner);
}

// #280 T5: a compile error is reported as path:line and makes no instance; the others run.
TEST_F(CSharpScriptTest, CompileErrorHasFileAndLine)
{
    const AssetId broken = addScript("Scripts/Broken.cs", "public class Broken : Script\n{\n"
                                                          "    public void OnStart() { int x = \"text\"; }\n}\n");
    const AssetId fine = addScript("Scripts/Fine.cs", "public class Fine : Script {}");
    make("A", {broken, fine});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_EQ(report.size(), 1U);
    EXPECT_NE(report[0].find("Scripts/Broken.cs:3: error CS"), std::string::npos) << report[0];
    EXPECT_EQ(scene->instanceCount(), 1U);
}

// #280 T6: an exception stops that instance only, once, with path and line; another entity's instance runs on.
TEST_F(CSharpScriptTest, RuntimeErrorStopsInstance)
{
    const AssetId failing = addScript("Scripts/Failing.cs", R"(
public class Failing : Script
{
    int ticks;
    public void OnUpdate()
    {
        ++ticks;
        if (Entity.Name() == "Bad")
        {
            string? nothing = null;
            _ = nothing!.Length;
        }
        Entity.Set("LocalTransform", "position", new double[] { ticks, 0, 0 });
    }
}
)");
    const entt::entity bad = make("Bad", {failing});
    const entt::entity good = make("Good", {failing});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    for (int i = 0; i < 3; ++i)
    {
        scene->update(c_step);
    }
    EXPECT_EQ(scene->stoppedCount(), 1U);
    ASSERT_EQ(scene->errors().size(), 1U) << "logged once, not every frame";
    EXPECT_NE(scene->errors()[0].find("Scripts/Failing.cs:11: NullReferenceException"), std::string::npos)
        << scene->errors()[0];
    EXPECT_NE(scene->errors()[0].find("onUpdate"), std::string::npos) << scene->errors()[0];
    EXPECT_FLOAT_EQ(position(good).x, 3.0F);
    EXPECT_FLOAT_EQ(position(bad).x, 0.0F);
}

// #294 T5: a script compiled ahead of time (as packGame does) runs from its assembly in a host made from the packed API
//          image, with no source; its errors still say path and line; an API image of another engine is refused.
TEST_F(CSharpScriptTest, RunsPrecompiled)
{
    const std::string path = "game/Scripts/Packed.cs";
    const std::string text = R"(
public class Packed : Script
{
    public double Speed = 2;
    public void OnUpdate(float dt)
    {
        double[] p = Entity.Position();
        Entity.SetPosition(p[0] + Speed * dt, p[1], p[2]);
        if (Entity.Name() == "Bad")
        {
            string? nothing = null;
            _ = nothing!.Length;
        }
    }
}
)";
    const AssetId id = m_ids.next<IdKind::Asset>();
    // The packer's side: compile the script and take the API's assembly.
    Result<std::vector<std::byte>> image = m_dotnet->compile(id, path, text);
    ASSERT_TRUE(image) << image.error().message;
    Result<std::vector<std::byte>> api = m_dotnet->apiImage();
    ASSERT_TRUE(api) << api.error().message;
    EXPECT_FALSE(m_dotnet->compile(id, path, "public class Broken : Script { int x = ; }"))
        << "a script that doesn't compile is an error";

    // The game's side: a host on the packed API, and the script as an assembly only.
    m_dotnet.reset();
    m_dotnet = std::make_unique<DotNetLibrary>(m_log, DotNetLibrary::defaultFolder(), *api);
    m_sources[id] = ScriptSource{.path = path, .text = {}, .image = *image};
    const entt::entity good = make("Good", {id});
    make("Bad", {id}); // throws in onUpdate
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    scene->update(0.5F);
    scene->update(0.5F);
    EXPECT_FLOAT_EQ(position(good).x, 2.0F);
    EXPECT_EQ(scene->stoppedCount(), 1U);
    ASSERT_EQ(scene->errors().size(), 1U);
    EXPECT_NE(scene->errors()[0].find("game/Scripts/Packed.cs:12: NullReferenceException"), std::string::npos)
        << scene->errors()[0];
    scene.reset();

    // An API assembly that isn't this engine's (here: not an assembly at all) is refused when the host starts.
    std::vector<std::byte> stale = *api;
    stale.resize(stale.size() / 2);
    DotNetLibrary other{m_log, DotNetLibrary::defaultFolder(), std::move(stale)};
    EXPECT_FALSE(other.start());
}

// #280 T7: a changed script keeps its instances' field values and uses the new code, a stopped one starts again;
//          an edit that doesn't compile keeps the old code running.
TEST_F(CSharpScriptTest, HotReloadKeepsState)
{
    const AssetId script = addScript("Scripts/Tick.cs", R"(
public class Tick : Script
{
    int count;
    public void OnUpdate() { ++count; Entity.SetName("v1:" + count); }
}
)");
    const entt::entity entity = make("Ticker", {script});
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    scene->update(c_step);
    scene->update(c_step);
    EXPECT_TRUE(scene->reloadChanged().empty()) << "nothing changed";

    m_sources[script].text =
        "public class Tick : Script { int count; public void OnUpdate() => throw new Exception(\"broken\" + count); }";
    EXPECT_TRUE(scene->reloadChanged().empty());
    scene->update(c_step);
    EXPECT_EQ(scene->stoppedCount(), 1U);
    EXPECT_TRUE(anyError(*scene, "Exception: broken2")) << "the field moved to the new code";

    m_sources[script].text = "public class Tick : Script\n{ public void OnUpdate( }\n";
    const std::vector<std::string> broken = scene->reloadChanged();
    ASSERT_EQ(broken.size(), 1U);
    EXPECT_NE(broken[0].find("Scripts/Tick.cs:2:"), std::string::npos) << broken[0];

    m_sources[script].text = R"(
public class Tick : Script
{
    int count;
    public void OnUpdate() { count += 10; Entity.SetName("v2:" + count); }
}
)";
    EXPECT_TRUE(scene->reloadChanged().empty());
    EXPECT_EQ(scene->stoppedCount(), 0U);
    scene->update(c_step);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "v2:12");
}

// #280 T8: public fields are properties; an entity's overrides apply before OnStart, others keep the defaults, and
//          bad text and unknown names are reported.
TEST_F(CSharpScriptTest, PropertiesOverrideDefaults)
{
    const AssetId mover = addScript("Scripts/Mover.cs", R"(
public class Mover : Script
{
    public float Speed = 2;
    public string Label = "a";
    public bool Enabled = true;
    public Vector3 Offset = new(1, 2, 3);
    public int Count = 3;
    public void OnStart() => Entity.SetName(FormattableString.Invariant($"{Speed}|{Label}|{Enabled}|{Offset.Z}|{Count}"));
}
)");
    const entt::entity tuned = make("Tuned", {mover});
    m_scene.registry().get<Script>(tuned).properties = {"Speed=5.5", "Label=hello", "Enabled=false", "Offset=4 5 6",
                                                        "Count=7"};
    const entt::entity plain = make("Plain", {mover});
    const entt::entity wrong = make("Wrong", {mover});
    m_scene.registry().get<Script>(wrong).properties = {"Speed=fast", "Missing=1", "nonsense"};

    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    EXPECT_EQ(report.size(), 3U);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(tuned).name, "5.5|hello|False|6|7");
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(plain).name, "2|a|True|3|3");
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(wrong).name, "2|a|True|3|3");
    EXPECT_TRUE(anyError(*scene, "Scripts/Mover.cs: property Speed: 'fast' isn't a number"));
    EXPECT_TRUE(anyError(*scene, "none of its scripts has a property Missing"));
}

// #280 T9: describeScript() lists the public fields of plain types with their defaults, sorted; not private, readonly,
//          static or `_` ones, nor other types; a script that doesn't compile is refused with path and line.
TEST_F(CSharpScriptTest, DescribesProperties)
{
    const Result<std::vector<ScriptProperty>> properties = describeScript({.path = "Scripts/S.cs", .text = R"(
public class S : Script
{
    public double Speed = 2.5;
    public int Count = 3;
    public string Name = "x";
    public bool On = true;
    public double[] Path = { 1, 2 };
    public Vector3 Dir = new(0, 1, 0);
    public readonly int Fixed = 1;
    public int _private = 1;
    public static int Shared = 1;
    public List<int> Things = new();
    int hidden = 1;
    public int Hidden => hidden;
}
)"},
                                                                          {}, m_dotnet.get());
    ASSERT_TRUE(properties) << properties.error().message;
    std::vector<std::string> names;
    for (const ScriptProperty& property : *properties)
    {
        names.push_back(property.name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"Count", "Dir", "Name", "On", "Path", "Speed"}));
    ASSERT_EQ(properties->size(), 6U);
    EXPECT_EQ((*properties)[0].value, ScriptValue{std::int64_t{3}});
    EXPECT_EQ((*properties)[1].value, (ScriptValue{std::vector<double>{0.0, 1.0, 0.0}}));
    EXPECT_EQ((*properties)[2].value, ScriptValue{std::string{"x"}});
    EXPECT_EQ((*properties)[3].value, ScriptValue{true});
    EXPECT_EQ((*properties)[4].value, (ScriptValue{std::vector<double>{1.0, 2.0}}));
    EXPECT_EQ((*properties)[5].value, ScriptValue{2.5});

    const Result<std::vector<ScriptProperty>> broken =
        describeScript({.path = "Scripts/Bad.cs", .text = "public class Bad : Script\n{\n    public int X = ;\n}\n"},
                       {}, m_dotnet.get());
    ASSERT_FALSE(broken);
    EXPECT_NE(broken.error().message.find("Scripts/Bad.cs:3:"), std::string::npos) << broken.error().message;
}

// #280 T11: every scriptApi() function has a generated C# member: a static class per module (Pascal case), the entity
//           module's as extension methods; read by a script through reflection.
TEST_F(CSharpScriptTest, EveryApiFunctionBound)
{
    const AssetId lister = addScript("Scripts/Lister.cs", R"(
using System.Reflection;
public class Lister : Script
{
    public void OnStart()
    {
        var names = new List<string>();
        foreach (Type type in typeof(EntityFunctions).Assembly.GetExportedTypes())
        {
            if (type.Namespace != "Meow2" || !type.IsAbstract || !type.IsSealed) continue; // static classes
            string module = type == typeof(EntityFunctions) ? "entity" : type.Name.ToLowerInvariant();
            foreach (MethodInfo method in type.GetMethods(BindingFlags.Public | BindingFlags.Static | BindingFlags.DeclaredOnly))
            {
                names.Add(module + "." + char.ToLowerInvariant(method.Name[0]) + method.Name[1..]);
            }
        }
        names.Sort(StringComparer.Ordinal);
        Entity.SetName(string.Join(" ", names));
    }
}
)");
    const entt::entity entity = make("Lister", {lister});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    std::set<std::string> expected;
    for (const ApiFunction& function : scriptApi())
    {
        expected.insert(std::format("{}.{}", function.module, function.name));
    }
    std::set<std::string> bound;
    const std::string& names = m_scene.registry().get<Scene::NameComponent>(entity).name;
    for (std::size_t at = 0; at < names.size();)
    {
        const std::size_t end = std::min(names.find(' ', at), names.size());
        bound.insert(names.substr(at, end - at));
        at = end + 1;
    }
    EXPECT_EQ(bound, expected);
}

// #280 T12: a .lua and a .cs script on one entity both run, in list order, on the same API.
TEST_F(CSharpScriptTest, SideBySideWithLua)
{
    if (!scriptLanguageAvailable(ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "this build has no Lua";
    }
    const AssetId lua = addScript("Scripts/First.lua", R"(
return { onStart = function(self) self.entity:setName(self.entity:name() .. "+lua") end }
)");
    const AssetId cs = addScript("Scripts/Second.cs", R"(
public class Second : Script
{
    public void OnStart() => Entity.SetName(Entity.Name() + "+cs");
}
)");
    const entt::entity entity = make("Both", {lua, cs});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    EXPECT_EQ(scene->instanceCount(), 2U);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "Both+lua+cs");
}

// #280 T13: without a DotNetLibrary (an app that runs no C#), a .cs script is reported and skipped; the rest runs.
TEST_F(ScriptTest, CSharpWithoutLibrary)
{
    const AssetId cs = addScript("Scripts/Thing.cs", "public class Thing : Script {}");
    make("A", {cs});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_EQ(report.size(), 1U);
    EXPECT_NE(report[0].find("Scripts/Thing.cs: this app runs no C# scripts"), std::string::npos) << report[0];
    EXPECT_EQ(scene->instanceCount(), 0U) << "a script that doesn't load makes no instances";
    EXPECT_FALSE(describeScript({.path = "Scripts/Thing.cs", .text = ""}, {}));
}

// #325 T18: WalksCharacters in C#.
TEST_F(CSharpPhysicsTest, WalksCharacters)
{
    const AssetId steer = addScript("Scripts/Steer.cs", R"(
public class Steer : Script
{
    int steps = 0;
    public void OnFixedUpdate()
    {
        steps++;
        Entity.Walk(4, 0);
        if (steps == 100) Entity.Jump();
        if (steps == 200) Entity.SetPosition(5, 0, 0);
    }
    public void OnUpdate() => Entity.SetName(FormattableString.Invariant(
        $"{Math.Abs(Entity.Velocity()[0]):0.0} {(Entity.IsOnGround() ? "true" : "false")}"));
}
)");
    const AssetId ghost =
        addScript("Scripts/Ghost.cs", "public class Ghost : Script { public void OnStart() => Entity.Walk(1, 0); }");
    const entt::entity walker = makeAt("Walker", {}, {steer});
    m_scene.registry().emplace<Physics::CharacterController>(walker, Physics::CharacterController{.moveSpeed = 1.0F});
    const entt::entity floor = makeAt("Floor", {0.0F, -0.5F, 0.0F});
    m_scene.registry().emplace<Physics::Collider>(floor, Physics::Collider{.size = {40.0F, 1.0F, 40.0F}});
    const entt::entity wall = makeAt("Wall", {3.0F, 1.0F, 0.0F});
    m_scene.registry().emplace<Physics::Collider>(wall, Physics::Collider{.size = {0.5F, 4.0F, 10.0F}});
    makeAt("Ghost", {}, {ghost});
    startPhysics();

    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_EQ(report.size(), 1U);
    EXPECT_NE(report[0].find("is no character"), std::string::npos) << report[0];
    const auto position = [this, walker]
    {
        return m_scene.registry().get<Scene::LocalTransform>(walker).value.position;
    };

    // 4 m/s, past its move speed of 1: at the wall within a second, and held there.
    play(*scene, 30);
    EXPECT_NEAR(position().x, 2.0F, 0.2F);
    play(*scene, 60);
    EXPECT_NEAR(position().x, 2.45F, 0.1F) << "a radius from the wall's face at 2.75";
    EXPECT_NEAR(position().y, 0.0F, 0.05F);
    EXPECT_EQ(nameOf(walker), "0.0 true") << "what it really moved at, not what was asked";
    EXPECT_NEAR(m_scene.registry().get<Scene::LocalTransform>(walker).value.rotation.w, 1.0F, 1e-4F)
        << "the script turns it, not the controller";

    // The script jumps at step 100, and at step 200 puts it on the wall's other side, where it walks on.
    play(*scene, 25);
    EXPECT_GT(position().y, 0.6F);
    EXPECT_TRUE(nameOf(walker).ends_with("false")) << nameOf(walker);
    play(*scene, 85 + 30);
    EXPECT_NEAR(position().x, 5.0F + 4.0F * 31.0F / 60.0F, 0.2F) << "teleported by setPosition";
    EXPECT_NEAR(position().y, 0.0F, 0.05F);
    EXPECT_EQ(scene->errors().size(), 1U) << "only the one that is no character";
}

// #280 T10: forces and velocities from C#, and contact and sensor callbacks on both entities (a ball falls through a
//           sensor onto a floor); a body function without a body is an error.
TEST_F(CSharpPhysicsTest, CollisionsAndForces)
{
    const AssetId pusher = addScript("Scripts/Pusher.cs", R"(
public class Pusher : Script
{
    public void OnStart()
    {
        Entity.SetVelocity(1, 0, 0);
        Entity.AddImpulse(0, 2);
    }
    public void OnFixedUpdate() => Entity.AddForce(0, 0, 10);
}
)");
    const AssetId bodiless = addScript("Scripts/Bodiless.cs", "public class Bodiless : Script { public void "
                                                              "OnStart() => Entity.AddForce(1, 0, 0); }");
    const AssetId listener = addScript("Scripts/Listener.cs", R"(
public class Listener : Script
{
    static readonly Dictionary<string, string> s_seen = new();
    Entity report = Entity.None;
    void Note(string text)
    {
        string name = Entity.Name();
        s_seen[name] = s_seen.GetValueOrDefault(name, "") + text + ";";
    }
    public void OnUpdate()
    {
        if (report.IsNone) report = Scene.Find("Report");
        if (Entity.Name() == "Floor")
        {
            report.SetName($"{s_seen.GetValueOrDefault("Ball")}|{s_seen.GetValueOrDefault("Floor")}|{s_seen.GetValueOrDefault("Zone")}");
        }
    }
    public void OnCollisionEnter(Entity other, double[] point, double[] normal) =>
        Note(FormattableString.Invariant($"enter:{other.Name()}:{normal[1]:0}:{point.Length}"));
    public void OnCollisionExit(Entity other) => Note("exit:" + other.Name());
    public void OnTriggerEnter(Entity other) => Note("in:" + other.Name());
    public void OnTriggerExit(Entity other) => Note("out:" + other.Name());
}
)");
    const entt::entity pushed = makeAt("Pushed", {20.0F, 10.0F, 0.0F}, {pusher});
    m_scene.registry().emplace<Physics::RigidBody>(
        pushed, Physics::RigidBody{.mass = 1.0F, .linearDamping = 0.0F, .gravityScale = 0.0F});
    m_scene.registry().emplace<Physics::Collider>(pushed, Physics::Collider{.shape = Physics::ColliderShape::Sphere});
    makeAt("Ghost", {}, {bodiless});
    const entt::entity floor = makeAt("Floor", {0.0F, -0.5F, 0.0F}, {listener});
    m_scene.registry().emplace<Physics::Collider>(floor, Physics::Collider{.size = {20.0F, 1.0F, 20.0F}});
    const entt::entity zone = makeAt("Zone", {0.0F, 1.5F, 0.0F}, {listener});
    m_scene.registry().emplace<Physics::Collider>(zone, Physics::Collider{.size = {4.0F, 0.5F, 4.0F}, .sensor = true});
    const entt::entity ball = makeAt("Ball", {0.0F, 3.0F, 0.0F}, {listener});
    m_scene.registry().emplace<Physics::RigidBody>(ball);
    m_scene.registry().emplace<Physics::Collider>(ball, Physics::Collider{.shape = Physics::ColliderShape::Sphere});
    const entt::entity reportEntity = make("Report");
    startPhysics();

    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_EQ(report.size(), 1U);
    EXPECT_NE(report[0].find("no physics body"), std::string::npos) << report[0];
    play(*scene, 120);
    EXPECT_EQ(scene->errors().size(), 1U) << "only the bodiless one";

    // 1 m/s along x kept, 2 N·s on 1 kg upwards, 10 N for 2 s along z.
    const Math::Vec3 velocity = m_world->linearVelocity(*m_bodies->bodyOf(pushed));
    EXPECT_NEAR(velocity.x, 1.0F, 0.05F);
    EXPECT_NEAR(velocity.y, 2.0F, 0.05F);
    EXPECT_NEAR(velocity.z, 20.0F, 0.5F);

    const std::string seen = nameOf(reportEntity);
    const std::string ballSeen = seen.substr(0, seen.find('|'));
    const std::size_t in = ballSeen.find("in:Zone;");
    const std::size_t out = ballSeen.find("out:Zone;");
    const std::size_t landed = ballSeen.find("enter:Floor:-1:3;");
    ASSERT_NE(in, std::string::npos) << seen;
    ASSERT_NE(out, std::string::npos) << seen;
    ASSERT_NE(landed, std::string::npos) << seen;
    EXPECT_LT(in, out);
    EXPECT_LT(out, landed);
    EXPECT_NE(seen.find("|enter:Ball:1:3;"), std::string::npos) << seen;
    EXPECT_NE(seen.find("|in:Ball;out:Ball;"), std::string::npos) << seen;
}

// #280 T10: physics queries from C#: a raycast's Record (entity, distance, normal; `ignore` skips one) and an overlap.
TEST_F(CSharpPhysicsTest, QueriesFindEntities)
{
    const AssetId eye = addScript("Scripts/Eye.cs", R"(
public class Eye : Script
{
    public void OnUpdate()
    {
        Entity wall = Scene.Find("Wall");
        Record? hit = Physics.Raycast(new double[] { 0, 1, 0 }, new double[] { 0, 0, 1 }, 100);
        Record? ignored = Physics.Raycast(new double[] { 0, 1, 0 }, new double[] { 0, 0, 1 }, 100, wall);
        Entity[] near = Physics.OverlapSphere(new double[] { 0, 1, 5 }, 1);
        Entity.SetName(FormattableString.Invariant(
            $"{hit!.GetEntity("entity").Name()}|{hit.GetNumber("distance"):0.00}|{hit.GetNumbers("normal")[2]:0.00}|{ignored == null}|{near.Length}"));
    }
}
)");
    const entt::entity wall = makeAt("Wall", {0.0F, 1.0F, 5.0F});
    m_scene.registry().emplace<Physics::Collider>(wall, Physics::Collider{.size = {2.0F, 2.0F, 1.0F}});
    const entt::entity viewer = makeAt("Eye", {}, {eye});
    startPhysics();
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    play(*scene, 1);
    EXPECT_EQ(scene->errors().size(), 0U);
    EXPECT_EQ(nameOf(viewer), "Wall|4.50|-1.00|True|1");
}

// #282 T13: a callback that destroys the entity another callback is about to be told about: the later listener gets
//           nil (an earlier version handed it a dead entity, every use of which failed).
TEST_F(LuaPhysicsTest, DestroyedInCallbackIsNil)
{
    const AssetId killer = addScript("Scripts/Killer.lua", R"(
local Killer = {}
function Killer:onCollisionEnter(other) if other then other:destroy() end end
return Killer
)");
    const AssetId witness = addScript("Scripts/Witness.lua", R"(
local Witness = {}
function Witness:onCollisionEnter(other) scene.find("Report"):setName(tostring(other)) end
return Witness
)");
    const entt::entity floor = makeAt("Floor", {0.0F, -0.5F, 0.0F}, {killer, witness});
    m_scene.registry().emplace<Physics::Collider>(floor, Physics::Collider{.size = {20.0F, 1.0F, 20.0F}});
    const entt::entity ball = makeAt("Ball", {0.0F, 1.0F, 0.0F});
    m_scene.registry().emplace<Physics::RigidBody>(ball);
    m_scene.registry().emplace<Physics::Collider>(ball, Physics::Collider{.shape = Physics::ColliderShape::Sphere});
    const entt::entity report = make("Report");
    startPhysics();
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    play(*scene, 90);
    EXPECT_FALSE(m_scene.contains(ball));
    EXPECT_EQ(nameOf(report), "nil");
    EXPECT_EQ(scene->errors().size(), 0U);
}

// #282 T13: the same in C#: the later listener gets Entity.None.
TEST_F(CSharpPhysicsTest, DestroyedInCallbackIsNone)
{
    const AssetId killer =
        addScript("Scripts/Killer.cs",
                  "public class Killer : Script { public void OnCollisionEnter(Entity other) { if (!other.IsNone) "
                  "other.Destroy(); } }");
    const AssetId witness =
        addScript("Scripts/Witness.cs", "public class Witness : Script { public void OnCollisionEnter(Entity other) => "
                                        "Scene.Find(\"Report\").SetName(other.IsNone ? \"None\" : \"alive\"); }");
    const entt::entity floor = makeAt("Floor", {0.0F, -0.5F, 0.0F}, {killer, witness});
    m_scene.registry().emplace<Physics::Collider>(floor, Physics::Collider{.size = {20.0F, 1.0F, 20.0F}});
    const entt::entity ball = makeAt("Ball", {0.0F, 1.0F, 0.0F});
    m_scene.registry().emplace<Physics::RigidBody>(ball);
    m_scene.registry().emplace<Physics::Collider>(ball, Physics::Collider{.shape = Physics::ColliderShape::Sphere});
    const entt::entity report = make("Report");
    startPhysics();
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    play(*scene, 90);
    EXPECT_FALSE(m_scene.contains(ball));
    EXPECT_EQ(nameOf(report), "None");
    EXPECT_EQ(scene->errors().size(), 0U);
}

namespace
{
/// @brief A mono 16-bit WAV file of `frames` frames at 48 kHz, every sample `value` (-1..1).
std::vector<std::byte> constantWav(std::uint32_t frames, float value)
{
    constexpr std::uint32_t c_rate = 48000;
    std::vector<std::byte> bytes;
    const auto put = [&bytes](std::uint32_t number, int size)
    {
        for (int i = 0; i < size; ++i)
        {
            bytes.push_back(static_cast<std::byte>((number >> (8 * i)) & 0xFFU));
        }
    };
    const auto tag = [&bytes](std::string_view text)
    {
        for (const char c : text)
        {
            bytes.push_back(static_cast<std::byte>(c));
        }
    };
    const std::uint32_t dataBytes = frames * 2;
    tag("RIFF");
    put(36 + dataBytes, 4);
    tag("WAVEfmt ");
    put(16, 4);
    put(1, 2); // PCM
    put(1, 2); // mono
    put(c_rate, 4);
    put(c_rate * 2, 4);
    put(2, 2);
    put(16, 2);
    tag("data");
    put(dataBytes, 4);
    const auto sample =
        static_cast<std::uint32_t>(static_cast<std::uint16_t>(static_cast<std::int16_t>(value * 32767.0F)));
    for (std::uint32_t frame = 0; frame < frames; ++frame)
    {
        put(sample, 2);
    }
    return bytes;
}

/// @brief Scripts with sound: an AudioSystem on its Manual output (no device, nothing mixes unless asked), the sound
///        assets in a temporary folder, and an AudioScene handed to scripts(). Skipped in a build without sound.
class AudioScriptTest : public ScriptTest
{
protected:
    void SetUp() override
    {
        ScriptTest::SetUp();
        if (IsSkipped())
        {
            return;
        }
        if (!Audio::audioAvailable())
        {
            GTEST_SKIP() << "this build has no sound (MEOW2_AUDIO_BACKEND=None)";
        }
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        m_directory = std::filesystem::temp_directory_path() /
                      std::format("meow2-scriptaudio-{}-{}-{}", c_configName, info->test_suite_name(), info->name());
        std::error_code ignored;
        std::filesystem::remove_all(m_directory, ignored);
        std::filesystem::create_directories(m_directory);
        ASSERT_TRUE(m_files.mountDirectory("assets", m_directory, FileSystem::MountAccess::ReadWrite));
        Result<std::unique_ptr<Audio::AudioSystem>> audio =
            Audio::AudioSystem::create(m_log, {.output = Audio::AudioOutput::Manual});
        ASSERT_TRUE(audio) << audio.error().message;
        m_audio = std::move(*audio);
        m_sounds = std::make_unique<Audio::SoundBank>(*m_audio, m_assets, m_log);
        m_audioScene = std::make_unique<Audio::AudioScene>(
            Audio::AudioSceneDeps{.scene = m_scene, .audio = *m_audio, .sounds = *m_sounds, .log = m_log});
        m_scriptAudio = ScriptAudio{.scene = m_audioScene.get(), .system = m_audio.get()};
    }

    void TearDown() override
    {
        m_audioScene.reset(); // its voices, then the sounds, then the system
        m_sounds.reset();
        m_audio.reset();
        if (!m_directory.empty())
        {
            std::error_code ignored;
            std::filesystem::remove_all(m_directory, ignored);
        }
    }

    void registerMore() override
    {
        Audio::registerAudioComponents(m_components);
    }

    /// @brief A one-second sound asset, and an entity named "Speaker" with an AudioSource playing it (not on start).
    std::pair<AssetId, entt::entity> speaker(AssetId script)
    {
        EXPECT_TRUE(m_files.writeFile("assets/Beep.wav", constantWav(48000, 0.25F)));
        const Result<AssetId> sound = m_assets.importSource("assets/Beep.wav");
        EXPECT_TRUE(sound) << (sound ? "" : sound.error().message);
        const entt::entity entity = make("Speaker", {script});
        m_scene.registry().emplace<Audio::AudioSource>(
            entity, Audio::AudioSource{.sound = sound.value_or(AssetId{}), .playOnStart = false, .spatial = false});
        return {sound.value_or(AssetId{}), entity};
    }

    std::filesystem::path m_directory;
    FileSystem::FileSystem m_files{m_log};
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    std::unique_ptr<Audio::AudioSystem> m_audio;
    std::unique_ptr<Audio::SoundBank> m_sounds;
    std::unique_ptr<Audio::AudioScene> m_audioScene;
};

/// @brief The sound contract in Lua.
class LuaAudioTest : public AudioScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::Lua;
    }
};

/// @brief The sound contract in C#.
class CSharpAudioTest : public AudioScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::CSharp;
    }
};
} // namespace

// #282 T12: a script plays its entity's AudioSource and a one-shot with options, sets a bus's volume, is refused an
//           unknown option, then stops both.
TEST_F(LuaAudioTest, ScriptsPlaySounds)
{
    const AssetId script = addScript("Scripts/Speaker.lua", "");
    const auto [sound, entity] = speaker(script);
    m_sources[script].text = std::format(R"(
local Speaker = {{}}
function Speaker:onStart()
    self.voice = self.entity:playSound()
    self.shot = audio.play("{0}", {{ bus = "ui", volume = 0.5, loop = true, at = self.entity }})
    audio.setBusVolume("music", 0.25)
    local bad = pcall(audio.play, "{0}", {{ bogus = 1 }})
    local notId = pcall(audio.play, "nonsense")
    self.entity:setName(string.format("%s|%s|%s|%.2f|%s|%s", tostring(self.voice > 0), tostring(audio.isPlaying(self.shot)),
        tostring(self.entity:isPlayingSound()), audio.busVolume("music"), tostring(bad), tostring(notId)))
end
function Speaker:onUpdate()
    if self.stopped then return end
    self.stopped = true
    self.entity:stopSound()
    audio.stop(self.shot)
end
return Speaker
)",
                                         sound.uuid().toString());
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    scene->update(c_step);
    EXPECT_EQ(scene->errors().size(), 0U);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "true|true|true|0.25|false|false");
    EXPECT_FLOAT_EQ(m_audio->busVolume(Audio::Bus::Music), 0.25F);
    m_audioScene->update();
    EXPECT_FALSE(m_audioScene->isPlaying(entity));
    EXPECT_EQ(m_audio->stats().voices, 0U);
}

// #381 T6: music: asked for twice it goes on, `music` names it, a wrong option is refused, and stopMusic ends it.
TEST_F(LuaAudioTest, PlaysMusic)
{
    const AssetId script = addScript("Scripts/Dj.lua", "");
    const auto [sound, entity] = speaker(script);
    m_sources[script].text = std::format(R"(
local Dj = {{}}
function Dj:onStart()
    local silent = audio.music() == ""
    local first = audio.playMusic("{0}", {{ volume = 0.5, fade = 0 }})
    local again = audio.playMusic("{0}", {{ volume = 0.25 }})
    local bad = pcall(audio.playMusic, "{0}", {{ bus = "ui" }})
    local negative = pcall(audio.playMusic, "{0}", {{ fade = -1 }})
    local restarted = audio.playMusic("{0}", {{ restart = true, fade = 0 }})
    local name = audio.music()
    audio.stopMusic(0)
    self.entity:setName(string.format("%s|%s|%s|%s|%s|%s|%s", tostring(silent), tostring(first == again), tostring(bad),
        tostring(negative), tostring(restarted ~= first), tostring(name == "{0}"), tostring(audio.music() == "")))
end
return Dj
)",
                                         sound.uuid().toString());
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    scene->update(c_step);
    for (const auto& error : scene->errors())
    {
        ADD_FAILURE() << error;
    }
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "true|true|false|false|true|true|true");
    EXPECT_EQ(m_audio->stats().voices, 0U);
}

// #381 T6: the same in C#.
TEST_F(CSharpAudioTest, PlaysMusic)
{
    const AssetId script = addScript("Scripts/Dj.cs", "");
    const auto [sound, entity] = speaker(script);
    m_sources[script].text = std::format(R"(
public class Dj : Script
{{
    public void OnStart()
    {{
        bool silent = Audio.Music() == "";
        var first = Audio.PlayMusic("{0}", new Record {{ {{ "volume", 0.5 }} }});
        var again = Audio.PlayMusic("{0}");
        bool named = Audio.Music() == "{0}";
        Audio.StopMusic(0);
        Entity.SetName($"{{silent}}|{{first == again}}|{{named}}|{{Audio.Music().Length == 0}}");
    }}
}}
)",
                                         sound.uuid().toString());
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    scene->update(c_step);
    for (const auto& error : scene->errors())
    {
        ADD_FAILURE() << error;
    }
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "True|True|True|True");
}

// #282 T12: the same in C#, options as a Record built with a collection initializer; a refused call throws.
TEST_F(CSharpAudioTest, ScriptsPlaySounds)
{
    const AssetId script = addScript("Scripts/Speaker.cs", "");
    const auto [sound, entity] = speaker(script);
    m_sources[script].text = std::format(R"(
public class Speaker : Script
{{
    long voice, shot;
    bool stopped;
    public void OnStart()
    {{
        voice = Entity.PlaySound();
        shot = Audio.Play("{0}", new Record {{ {{ "bus", "ui" }}, {{ "volume", 0.5 }}, {{ "loop", true }}, {{ "at", Entity }} }});
        Audio.SetBusVolume("music", 0.25);
        bool bad = false;
        try {{ Audio.Play("{0}", new Record {{ {{ "bogus", 1 }} }}); }} catch (ScriptException) {{ bad = true; }}
        Entity.SetName(FormattableString.Invariant(
            $"{{voice > 0}}|{{Audio.IsPlaying(shot)}}|{{Entity.IsPlayingSound()}}|{{Audio.BusVolume("music"):0.00}}|{{bad}}"));
    }}
    public void OnUpdate()
    {{
        if (stopped) return;
        stopped = true;
        Entity.StopSound();
        Audio.Stop(shot);
    }}
}}
)",
                                         sound.uuid().toString());
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    scene->update(c_step);
    EXPECT_EQ(scene->errors().size(), 0U);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "True|True|True|0.25|True");
    EXPECT_FLOAT_EQ(m_audio->busVolume(Audio::Bus::Music), 0.25F);
    m_audioScene->update();
    EXPECT_FALSE(m_audioScene->isPlaying(entity));
    EXPECT_EQ(m_audio->stats().voices, 0U);
}

// #284 T13: a script fades a bus, reads its level, changes its mix by the fields it names and reads the mix back;
//           an unknown bus, field or ducking trigger is refused.
TEST_F(LuaAudioTest, BusFunctions)
{
    const AssetId script = addScript("Scripts/Mixer.lua", "");
    const auto [sound, entity] = speaker(script);
    static_cast<void>(sound);
    m_sources[script].text = R"(
local Mixer = {}
function Mixer:onStart()
    audio.fadeBus("music", 0, 0)
    audio.setBusMix("music", { duckedBy = "voice", duckVolume = 0.5 })
    audio.setBusMix("music", { lowPass = true, lowPassCutoff = 800 })
    local mix = audio.busMix("music")
    local badBus = pcall(audio.fadeBus, "drums", 0)
    local badField = pcall(audio.setBusMix, "music", { loudness = 2 })
    local badDuck = pcall(audio.setBusMix, "music", { duckedBy = "nobody" })
    self.entity:setName(string.format("%s|%.1f|%s|%.0f|%s|%.1f|%s|%s|%s", mix.duckedBy, mix.duckVolume,
        tostring(mix.lowPass), mix.lowPassCutoff, tostring(mix.reverb), audio.busLevel("effects"),
        tostring(badBus), tostring(badField), tostring(badDuck)))
end
return Mixer
)";
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    scene->update(c_step);
    EXPECT_EQ(scene->errors().size(), 0U);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name,
              "voice|0.5|true|800|false|1.0|false|false|false");
    const Audio::BusMix mix = m_audio->busMix(Audio::Bus::Music);
    EXPECT_EQ(mix.duckedBy, Audio::DuckBy::Voice) << "the second call kept what the first set";
    EXPECT_TRUE(mix.lowPass);
    m_audio->update();
    EXPECT_NEAR(m_audio->busLevel(Audio::Bus::Music), 0.0F, 1e-4F);
}

namespace
{
/// @brief Scripts that change UI text, in one language each.
class UiScriptTest : public ScriptTest
{
protected:
    void registerMore() override
    {
        GameUi::registerUiComponents(m_components);
    }

    /// @brief A label with a UiText, and a plain entity.
    void makeEntities(AssetId script)
    {
        m_label = make("Label", {script});
        m_scene.registry().emplace<GameUi::UiText>(m_label, GameUi::UiText{.text = "Score: 0"});
        m_plain = make("Plain", {script});
    }

    entt::entity m_label = entt::null; ///< Has a UiText.
    entt::entity m_plain = entt::null; ///< Hasn't.
};

/// @brief In Lua.
class LuaUi : public UiScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::Lua;
    }
};

/// @brief In C#.
class CSharpUi : public UiScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::CSharp;
    }
};
} // namespace

// #286 T11: entity:setText changes a UiText and entity:text reads it back; on an entity without one both are errors
//           that stop that instance only.
TEST_F(LuaUi, SetText)
{
    const AssetId counter = addScript("Scripts/Counter.lua", R"(
local Counter = {}
function Counter:onUpdate()
    self.count = (self.count or 0) + 1
    self.entity:setText("Score: " .. self.count .. "\nBest: 9")
    self.read = self.entity:text()
    self.entity:setName(self.read)
end
return Counter
)");
    makeEntities(counter);
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    scene->update(c_step);
    scene->update(c_step);
    EXPECT_EQ(m_scene.registry().get<GameUi::UiText>(m_label).text, "Score: 2\nBest: 9");
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(m_label).name, "Score: 2\nBest: 9") << "read back";
    EXPECT_EQ(scene->stoppedCount(), 1U) << "the plain entity's instance";
    ASSERT_EQ(scene->errors().size(), 1U);
    EXPECT_NE(scene->errors()[0].find("no UiText"), std::string::npos) << scene->errors()[0];
}

// #286 T11 in C#: the same through Entity.SetText and Entity.Text.
TEST_F(CSharpUi, SetText)
{
    const AssetId counter = addScript("Scripts/Counter.cs", R"(
public class Counter : Script
{
    int count;
    public void OnUpdate(float dt)
    {
        count++;
        Entity.SetText("Score: " + count);
        Entity.SetName(Entity.Text());
    }
}
)");
    makeEntities(counter);
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    scene->update(c_step);
    scene->update(c_step);
    EXPECT_EQ(m_scene.registry().get<GameUi::UiText>(m_label).text, "Score: 2");
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(m_label).name, "Score: 2");
    EXPECT_EQ(scene->stoppedCount(), 1U);
}

namespace
{
/// @brief A button, a slider and a progress bar with one script each, and the widgets' events to send them.
struct UiWidgetEntities
{
    entt::entity button = entt::null; ///< Has a UiButton.
    entt::entity slider = entt::null; ///< Has a UiSlider, 0..10.
    entt::entity bar = entt::null;    ///< Has a UiProgressBar.
};
} // namespace

// #288 T14: a click calls the button's onClick, a value change the slider's onValueChanged(value); scripts read and
//           set widget values (clamped, without calling onValueChanged back) and turn widgets off.
TEST_F(LuaUi, WidgetEvents)
{
    const AssetId script = addScript("Scripts/Widget.lua", R"(
local Widget = {}
function Widget:onClick()
    self.entity:setName("clicked")
    self.entity:setInteractable(false)
end
function Widget:onValueChanged(value)
    self.entity:setName("value " .. value)
    local bar = scene.find("Bar")
    bar:setUiValue(value / 5)
    self.entity:setUiValue(value + 1)
end
return Widget
)");
    UiWidgetEntities ui;
    ui.button = make("Button", {script});
    m_scene.registry().emplace<GameUi::UiButton>(ui.button);
    ui.slider = make("Slider", {script});
    m_scene.registry().emplace<GameUi::UiSlider>(ui.slider, GameUi::UiSlider{.maxValue = 10.0F});
    ui.bar = make("Bar", {});
    m_scene.registry().emplace<GameUi::UiProgressBar>(ui.bar);
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());
    const std::array<GameUi::UiEvent, 2> events{
        GameUi::UiEvent{.kind = GameUi::UiEventKind::Click, .entity = ui.button},
        GameUi::UiEvent{.kind = GameUi::UiEventKind::ValueChanged, .entity = ui.slider, .value = 4.0}};
    scene->dispatchUiEvents(events);
    EXPECT_EQ(scene->errors().size(), 0U);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(ui.button).name, "clicked");
    EXPECT_FALSE(m_scene.registry().get<GameUi::UiButton>(ui.button).interactable);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(ui.slider).name, "value 4.0");
    EXPECT_EQ(m_scene.registry().get<GameUi::UiSlider>(ui.slider).value, 5.0F);
    EXPECT_EQ(m_scene.registry().get<GameUi::UiProgressBar>(ui.bar).value, 0.8F);
}

// #288 T14 in C#: OnClick and OnValueChanged(double), Entity.UiValue, SetUiValue and SetInteractable; a widget call on
//           an entity without a widget is an error.
TEST_F(CSharpUi, WidgetEvents)
{
    const AssetId script = addScript("Scripts/Widget.cs", R"(
public class Widget : Script
{
    public void OnClick()
    {
        Entity.SetName("clicked");
        Entity.SetInteractable(false);
    }
    public void OnValueChanged(double value)
    {
        Entity.SetUiValue(20);
        Entity.SetName("value " + value + " now " + Entity.UiValue());
        Entity.SetUiValue(value);
    }
}
)");
    UiWidgetEntities ui;
    ui.button = make("Button", {script});
    m_scene.registry().emplace<GameUi::UiButton>(ui.button);
    ui.slider = make("Slider", {script});
    m_scene.registry().emplace<GameUi::UiSlider>(ui.slider, GameUi::UiSlider{.maxValue = 10.0F});
    ui.bar = make("Bar", {script});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    const std::array<GameUi::UiEvent, 3> events{
        GameUi::UiEvent{.kind = GameUi::UiEventKind::Click, .entity = ui.button},
        GameUi::UiEvent{.kind = GameUi::UiEventKind::ValueChanged, .entity = ui.slider, .value = 3.0},
        GameUi::UiEvent{.kind = GameUi::UiEventKind::Click, .entity = ui.bar}}; // not a widget: SetInteractable fails
    scene->dispatchUiEvents(events);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(ui.button).name, "clicked");
    EXPECT_FALSE(m_scene.registry().get<GameUi::UiButton>(ui.button).interactable);
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(ui.slider).name, "value 3 now 10") << "clamped to 10";
    EXPECT_EQ(m_scene.registry().get<GameUi::UiSlider>(ui.slider).value, 3.0F);
    EXPECT_EQ(scene->stoppedCount(), 1U) << "the bar's instance";
    ASSERT_EQ(scene->errors().size(), 1U);
    EXPECT_NE(scene->errors()[0].find("no UiButton"), std::string::npos) << scene->errors()[0];
}

// #290 T17: Lua's regex module (test, match with groups, findAll, replace, split, flags) agrees with the engine's
//           regex; an input field calls onTextChanged and onSubmit with its text, scripts read and set its text, and
//           read and replace a drop-down's options; a bad pattern is an error with the compiler's message.
TEST_F(LuaUi, RegexApi)
{
    const AssetId script = addScript("Scripts/Form.lua", R"lua(
local Form = {}
function Form:onTextChanged(text)
    local m = regex.match("(\\w+)@(\\w+)\\.com", text)
    self.entity:setName(#m .. " " .. (m[2] or "-") .. " " .. (m[3] or "-"))
end
function Form:onSubmit(text)
    local words = regex.findAll("[a-z]+", text, "i")
    local parts = regex.split("\\s*,\\s*", "a , b,c")
    local swapped = regex.replace("(\\w+)@(\\w+)", text, "$2 at $1")
    self.entity:setText(table.concat(words, "+") .. "|" .. table.concat(parts, "/") .. "|" .. swapped)
    local menu = scene.find("Menu")
    local options = menu:options()
    options[#options + 1] = "Extra"
    menu:setOptions(options)
    self.entity:setName(tostring(regex.test("^\\d+$", "123")) .. " " .. tostring(regex.test("^\\d+$", "12a")) ..
                        " " .. menu:uiValue() .. " " .. #menu:options())
end
function Form:onClick()
    regex.test("(unclosed", "x")
end
return Form
)lua");
    const entt::entity field = make("Field", {script});
    m_scene.registry().emplace<GameUi::UiInputField>(field);
    const entt::entity menu = make("Menu", {});
    m_scene.registry().emplace<GameUi::UiDropdown>(menu, GameUi::UiDropdown{.options = {"A", "B"}, .value = 1});
    std::unique_ptr<ScriptScene> scene = scripts();
    ASSERT_TRUE(scene->build().empty());

    std::array<GameUi::UiEvent, 1> events{
        GameUi::UiEvent{.kind = GameUi::UiEventKind::TextChanged, .entity = field, .text = "me@example.com"}};
    scene->dispatchUiEvents(events);
    ASSERT_EQ(scene->errors().size(), 0U) << scene->errors()[0];
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(field).name, "3 me example");

    events[0] = GameUi::UiEvent{.kind = GameUi::UiEventKind::Copy, .entity = field, .text = "ignored"};
    scene->dispatchUiEvents(events); // not for scripts
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(field).name, "3 me example");

    events[0] = GameUi::UiEvent{.kind = GameUi::UiEventKind::Submit, .entity = field, .text = "Ann@Home x"};
    scene->dispatchUiEvents(events);
    ASSERT_EQ(scene->errors().size(), 0U) << scene->errors()[0];
    EXPECT_EQ(m_scene.registry().get<GameUi::UiInputField>(field).text, "Ann+Home+x|a/b/c|Home at Ann x");
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(field).name, "true false 1.0 3");
    EXPECT_EQ(m_scene.registry().get<GameUi::UiDropdown>(menu).options, (std::vector<std::string>{"A", "B", "Extra"}));

    events[0] = GameUi::UiEvent{.kind = GameUi::UiEventKind::Click, .entity = field};
    scene->dispatchUiEvents(events);
    ASSERT_EQ(scene->errors().size(), 1U);
    EXPECT_NE(scene->errors()[0].find("Form.lua"), std::string::npos) << scene->errors()[0];
}

// #290 T17 in C#: Regex.Test, Match, FindAll, Replace and Split from Meow2's regex (not .NET's), OnTextChanged and
//           OnSubmit with the text, Entity.Text and SetText on an input field.
TEST_F(CSharpUi, RegexApi)
{
    const AssetId script = addScript("Scripts/Form.cs", R"cs(
public class Form : Script
{
    public void OnTextChanged(string text)
    {
        string[] m = Regex.Match(@"(\w+)@(\w+)\.com", text);
        Entity.SetName(m.Length + " " + m[1] + " " + m[2]);
    }
    public void OnSubmit(string text)
    {
        string words = string.Join("+", Regex.FindAll("[a-z]+", text, "i"));
        string parts = string.Join("/", Regex.Split(@"\s*,\s*", "a , b,c"));
        Entity.SetText(words + "|" + parts + "|" + Regex.Replace(@"(\w+)@(\w+)", Entity.Text(), "$2 at $1"));
        Entity.SetName(Regex.Test(@"^\d+$", "123") + " " + Regex.Test(@"^\d+$", "12a"));
    }
}
)cs");
    const entt::entity field = make("Field", {script});
    m_scene.registry().emplace<GameUi::UiInputField>(field, GameUi::UiInputField{.text = "Ann@Home x"});
    std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    const std::array<GameUi::UiEvent, 2> events{
        GameUi::UiEvent{.kind = GameUi::UiEventKind::TextChanged, .entity = field, .text = "me@example.com"},
        GameUi::UiEvent{.kind = GameUi::UiEventKind::Submit, .entity = field, .text = "Ann@Home x"}};
    scene->dispatchUiEvents(std::span{events}.first(1));
    ASSERT_EQ(scene->errors().size(), 0U) << scene->errors()[0];
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(field).name, "3 me example");
    scene->dispatchUiEvents(std::span{events}.subspan(1));
    ASSERT_EQ(scene->errors().size(), 0U) << scene->errors()[0];
    EXPECT_EQ(m_scene.registry().get<GameUi::UiInputField>(field).text, "Ann+Home+x|a/b/c|Home at Ann x");
    EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(field).name, "True False");
}

// #296 T7: a .NET runtime in the host's own folder (an exported game's) wins over the PC's; within a folder the newest
//          hostfxr and the newest framework of the right major version are taken.
TEST(DotNetRuntime, FindsTheOneBesideTheHostFirst)
{
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / std::format("meow2-dotnet-{}", Meow2::c_configName);
    std::error_code ignored;
    fs::remove_all(root, ignored);
#if MEOW2_PLATFORM_WINDOWS
    const fs::path hostFxr = "hostfxr.dll";
#else
    const fs::path hostFxr = "libhostfxr.so";
#endif
    const auto touch = [&root](const fs::path& path)
    {
        fs::create_directories((root / path).parent_path());
        std::ofstream{root / path} << "x";
    };
    EXPECT_EQ(Meow2::Scripting::dotNetRuntimeIn(root).error().code, Meow2::ErrorCode::NotFound);
    touch("host/fxr/9.0.1" / hostFxr);
    touch("shared/Microsoft.NETCore.App/9.0.1/System.Private.CoreLib.dll");
    EXPECT_EQ(Meow2::Scripting::dotNetRuntimeIn(root).error().code, Meow2::ErrorCode::NotFound) << "too old";

    touch("host/fxr/10.0.9" / hostFxr);
    touch("host/fxr/10.0.12" / hostFxr);
    touch("shared/Microsoft.NETCore.App/10.0.9/System.Private.CoreLib.dll");
    touch("shared/Microsoft.NETCore.App/10.0.12/System.Private.CoreLib.dll");
    touch("shared/Microsoft.NETCore.App/11.0.0/System.Private.CoreLib.dll");
    fs::create_directories(root / "shared/Microsoft.NETCore.App/10.0.20"); // left empty by an uninstall
    const Meow2::Result<Meow2::Scripting::DotNetRuntimeFiles> found = Meow2::Scripting::findDotNetRuntime(root);
    ASSERT_TRUE(found.has_value()) << std::format("{}", found.error());
    EXPECT_EQ(found->root, root);
    EXPECT_EQ(found->version, "10.0.12");
    EXPECT_EQ(found->hostFxr, root / "host/fxr/10.0.12" / hostFxr);
    EXPECT_EQ(found->framework, root / "shared/Microsoft.NETCore.App/10.0.12");

    // Without one there, whatever is found is the PC's.
    const Meow2::Result<Meow2::Scripting::DotNetRuntimeFiles> installed =
        Meow2::Scripting::findDotNetRuntime(root / "nothing");
    EXPECT_TRUE(!installed.has_value() || installed->root != root);
}

// ---- effects (#349) -------------------------------------------------------------------------------------------------

namespace
{
/// @brief Scripts with an EffectScene.
class EffectScriptTest : public ScriptTest
{
protected:
    void registerMore() override
    {
        Effects::registerEffectComponents(m_components);
        m_scriptEffects = &m_effects;
    }

    /// @brief What both languages' scripts must do: the script says in its entity's name what it was refused and saw.
    void check(AssetId script)
    {
        const entt::entity entity = make("Gun", {script});
        m_scene.registry().emplace<Effects::ParticleEmitter>(
            entity,
            Effects::ParticleEmitter{.playing = false, .rate = 100.0F, .lifetimeMin = 0.15F, .lifetimeMax = 0.15F});
        make("Plain", {});
        std::unique_ptr<ScriptScene> scene = scripts();
        const std::vector<std::string> report = scene->build();
        ASSERT_TRUE(report.empty()) << report.front();
        std::vector<std::uint64_t> made;
        for (int i = 0; i < 6; ++i)
        {
            scene->update(0.1F);
            m_effects.update(m_scene, {.seconds = 0.1F, .playing = true});
            made.push_back(m_effects.frame().emitters.empty() ? 0 : m_effects.frame().emitters.front().spawned);
        }
        EXPECT_TRUE(scene->errors().empty());
        // It plays on the 1st frame, stops on the 2nd, and emits 5 on the 3rd.
        EXPECT_EQ(made[0], 10U);
        EXPECT_EQ(made[1], 10U);
        EXPECT_EQ(made[2], 15U);
        EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name,
                  "refused:true before:false after:true end:false");
    }

    Effects::EffectScene m_effects;
};

/// @brief The effect contract in Lua.
class LuaEffectTest : public EffectScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::Lua;
    }
};

/// @brief The effect contract in C#.
class CSharpEffectTest : public EffectScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::CSharp;
    }
};
} // namespace

// #349 T11: a script starts, stops and asks after effects and makes particles, and is refused where there are none.
TEST_F(LuaEffectTest, ScriptsPlayEffects)
{
    check(addScript("Scripts/Gun.lua", R"(
local Gun = {}
function Gun:onStart()
    self.frame = 0
    local plain = scene.find("Plain")
    local none = pcall(plain.playEffect, plain)
    local bad = pcall(self.entity.emitParticles, self.entity, 0)
    self.seen = string.format("refused:%s before:%s", tostring(not none and not bad),
        tostring(self.entity:isPlayingEffect()))
end
function Gun:onUpdate()
    self.frame = self.frame + 1
    if self.frame == 1 then self.entity:playEffect() end
    if self.frame == 2 then
        self.seen = self.seen .. " after:" .. tostring(self.entity:isPlayingEffect())
        self.entity:stopEffect()
    end
    if self.frame == 3 then self.entity:emitParticles(5) end
    if self.frame == 6 then
        self.entity:setName(self.seen .. " end:" .. tostring(self.entity:isPlayingEffect()))
    end
end
return Gun
)"));
}

TEST_F(CSharpEffectTest, ScriptsPlayEffects)
{
    check(addScript("Scripts/Gun.cs", R"(
public class Gun : Script
{
    string seen = "";
    int frame;
    static bool Fails(Action action)
    {
        try { action(); return false; } catch (Exception) { return true; }
    }
    static string Say(bool value) => value ? "true" : "false";
    public void OnStart()
    {
        var plain = Scene.Find("Plain");
        bool refused = Fails(() => plain.PlayEffect()) && Fails(() => Entity.EmitParticles(0));
        seen = $"refused:{Say(refused)} before:{Say(Entity.IsPlayingEffect())}";
    }
    public void OnUpdate(float dt)
    {
        ++frame;
        if (frame == 1) Entity.PlayEffect();
        if (frame == 2) { seen += " after:" + Say(Entity.IsPlayingEffect()); Entity.StopEffect(); }
        if (frame == 3) Entity.EmitParticles(5);
        if (frame == 6) Entity.SetName(seen + " end:" + Say(Entity.IsPlayingEffect()));
    }
}
)"));
}

// ---- nebulas (#360) -------------------------------------------------------------------------------------------------

namespace
{
/// @brief Scripts with a NebulaScene.
class NebulaScriptTest : public ScriptTest
{
protected:
    void registerMore() override
    {
        Effects::registerEffectComponents(m_components);
        m_scriptNebulas = &m_nebulas;
    }

    /// @brief What both languages' scripts must do: ask for a strike in the first frame, and write into the entity's
    ///        name what they were refused, saw and heard.
    void check(AssetId script)
    {
        const entt::entity ship = make("Ship", {script});
        const entt::entity cloud = make("Cloud", {});
        for (const entt::entity entity : {ship, cloud})
        {
            Scene::WorldTransform world{};
            DirectX::XMStoreFloat4x4(&world.matrix, DirectX::XMMatrixIdentity());
            m_scene.registry().emplace_or_replace<Scene::WorldTransform>(entity, world);
        }
        m_scene.registry().emplace<Effects::Nebula>(cloud, Effects::Nebula{.size = {400.0F, 400.0F, 400.0F},
                                                                           .visibility = 10.0F,
                                                                           .coverage = 1.0F,
                                                                           .strikeStrength = 2.0F});
        m_nebulas.update(m_scene, {.seconds = 0.0F, .playing = true});
        std::unique_ptr<ScriptScene> scene = scripts();
        const std::vector<std::string> report = scene->build();
        ASSERT_TRUE(report.empty()) << report.front();
        for (int i = 0; i < 4; ++i)
        {
            scene->dispatchLightning();
            scene->update(0.1F);
            m_nebulas.update(m_scene, {.seconds = 0.1F, .playing = true});
        }
        EXPECT_TRUE(scene->errors().empty());
        EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(ship).name,
                  "refused:true seen:true struck:true hit:1 by:Cloud strength:2 at:0");
    }

    Effects::NebulaScene m_nebulas;
};

/// @brief The nebula contract in Lua.
class LuaNebulaTest : public NebulaScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::Lua;
    }
};

/// @brief The nebula contract in C#.
class CSharpNebulaTest : public NebulaScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::CSharp;
    }
};
} // namespace

// #360 T6: scripts ask how thick a nebula is and what it hides, call lightning, and hear what it hit.
TEST_F(LuaNebulaTest, ScriptsMeetNebulas)
{
    check(addScript("Scripts/Ship.lua", R"(
local Ship = {}
function Ship:onStart()
    self.hits = 0
    local bad = pcall(nebula.density, {1, 2})
    local worse = pcall(nebula.visibility, {0, 0, 0}, {0, 0 / 0, 0})
    local seen = nebula.density({900, 0, 0}) == 0 and nebula.visibility({-300, 0, 0}, {300, 0, 0}) < 0.5
        and nebula.visibility({300, 0, 0}, {900, 0, 0}) == 1
    self.said = string.format("refused:%s seen:%s struck:%s", tostring(not bad and not worse), tostring(seen),
        tostring(nebula.strike(self.entity)))
end
function Ship:onLightning(point, strength, cloud)
    self.hits = self.hits + 1
    self.entity:setName(string.format("%s hit:%d by:%s strength:%d at:%d", self.said, self.hits, cloud:name(),
        math.floor(strength), math.floor(point[1] + 0.5)))
end
return Ship
)"));
}

TEST_F(CSharpNebulaTest, ScriptsMeetNebulas)
{
    check(addScript("Scripts/Ship.cs", R"(
public class Ship : Script
{
    string said = "";
    int hits;
    static bool Fails(Action action)
    {
        try { action(); return false; } catch (Exception) { return true; }
    }
    static string Say(bool value) => value ? "true" : "false";
    public void OnStart()
    {
        bool refused = Fails(() => Nebula.Density(new double[] { 1, 2 }))
            && Fails(() => Nebula.Visibility(new double[] { 0, 0, 0 }, new double[] { 0, double.NaN, 0 }));
        bool seen = Nebula.Density(new double[] { 900, 0, 0 }) == 0
            && Nebula.Visibility(new double[] { -300, 0, 0 }, new double[] { 300, 0, 0 }) < 0.5
            && Nebula.Visibility(new double[] { 300, 0, 0 }, new double[] { 900, 0, 0 }) == 1;
        said = $"refused:{Say(refused)} seen:{Say(seen)} struck:{Say(Nebula.Strike(Entity))}";
    }
    public void OnLightning(double[] point, double strength, Entity cloud)
    {
        ++hits;
        Entity.SetName($"{said} hit:{hits} by:{cloud.Name()} strength:{(int)strength} at:{(int)Math.Round(point[0])}");
    }
}
)"));
}

// ---- slow motion and camera shake (#356) ----------------------------------------------------------------------------

namespace
{
/// @brief Scripts with a TimeScale and a CameraShake.
class FeelScriptTest : public ScriptTest
{
protected:
    void registerMore() override
    {
        m_scriptTime = &m_time;
        m_scriptShake = &m_shake;
    }

    /// @brief What both languages' scripts must do: slow the game, shake the camera, and be refused bad values.
    void check(AssetId script)
    {
        const entt::entity entity = make("Feel", {script});
        std::unique_ptr<ScriptScene> scene = scripts();
        const std::vector<std::string> report = scene->build();
        ASSERT_TRUE(report.empty()) << report.front();
        EXPECT_FLOAT_EQ(m_time.scale(), 0.25F);
        ASSERT_EQ(m_shake.count(), 2U);
        Math::Transform beside;
        beside.position = {10.0F, 0.0F, 0.0F};
        EXPECT_NEAR(m_shake.strengthAt(beside, {}), 0.7F, 1e-4F) << "0.2 everywhere, and 1 half as strong here";
        scene->update(m_time.scaled(0.1F));
        EXPECT_TRUE(scene->errors().empty());
        EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name, "refused:8 scale:0.25 delta:25 real:100");
        m_time.advance(1.0F);
        EXPECT_NEAR(m_time.scale(), 0.625F, 1e-4F) << "half way back";
        m_time.advance(2.0F);
        scene->update(0.1F);
        EXPECT_FLOAT_EQ(m_time.scale(), 0.5F) << "setScale stays";
    }

    Time::TimeScale m_time;
    Scene::CameraShake m_shake;
};

/// @brief The contract in Lua.
class LuaFeelTest : public FeelScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::Lua;
    }
};

/// @brief The contract in C#.
class CSharpFeelTest : public FeelScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::CSharp;
    }
};
} // namespace

// #356 T4: scripts slow the game down and shake the camera; values out of range and unknown options are refused.
TEST_F(LuaFeelTest, ScriptsSlowTimeAndShakeTheCamera)
{
    check(addScript("Scripts/Feel.lua", R"(
local Feel = {}
function Feel:onStart()
    self.frame = 0
    self.refused = 0
    local function refuse(f, ...) if not pcall(f, ...) then self.refused = self.refused + 1 end end
    refuse(time.slow, 2, 1)
    refuse(time.slow, 0.5, -1)
    refuse(time.setScale, -0.1)
    refuse(camera.shake, 3)
    refuse(camera.shake, 1, { second = 1 })
    refuse(camera.shake, 1, { seconds = 0 })
    refuse(camera.shake, 1, { radius = 5 })
    refuse(camera.shake, 1, { position = { 1 } })
    time.slow(0.25, 0.5, 1)
    camera.shake(0.2)
    camera.shake(1, { position = { 0, 0, 0 }, radius = 20, seconds = 2, frequency = 8 })
end
function Feel:onUpdate(dt)
    self.frame = self.frame + 1
    if self.frame == 1 then
        self.entity:setName(string.format("refused:%d scale:%.2f delta:%.0f real:%.0f", self.refused, time.scale(),
            time.delta() * 1000, time.realDelta() * 1000))
    else
        time.setScale(0.5)
    end
end
return Feel
)"));
}

TEST_F(CSharpFeelTest, ScriptsSlowTimeAndShakeTheCamera)
{
    check(addScript("Scripts/Feel.cs", R"(
public class Feel : Script
{
    int frame, refused;
    void Refuse(Action action)
    {
        try { action(); } catch (Exception) { ++refused; }
    }
    public void OnStart()
    {
        Refuse(() => Time.Slow(2, 1));
        Refuse(() => Time.Slow(0.5, -1));
        Refuse(() => Time.SetScale(-0.1));
        Refuse(() => Camera.Shake(3));
        Refuse(() => Camera.Shake(1, new Record { { "second", 1.0 } }));
        Refuse(() => Camera.Shake(1, new Record { { "seconds", 0.0 } }));
        Refuse(() => Camera.Shake(1, new Record { { "radius", 5.0 } }));
        Refuse(() => Camera.Shake(1, new Record { { "position", new[] { 1.0 } } }));
        Time.Slow(0.25, 0.5, 1);
        Camera.Shake(0.2);
        Camera.Shake(1, new Record { { "position", new[] { 0.0, 0.0, 0.0 } }, { "radius", 20.0 }, { "seconds", 2.0 } });
    }
    public void OnUpdate(float dt)
    {
        if (++frame == 1)
        {
            Entity.SetName(FormattableString.Invariant(
                $"refused:{refused} scale:{Time.Scale():F2} delta:{Time.Delta() * 1000:F0} real:{Time.RealDelta() * 1000:F0}"));
        }
        else
        {
            Time.SetScale(0.5);
        }
    }
}
)"));
}

// ---- animation (#314) -----------------------------------------------------------------------------------------------

namespace
{
/// @brief Scripts with an AnimationSystem and a model that has the animations "Walk" and "Jump", a second each.
class AnimationScriptTest : public ScriptTest
{
protected:
    void registerMore() override
    {
        Animation::registerAnimationComponents(m_components);
        Assets::ImportedModel model;
        model.nodes.push_back({.name = "Hip"});
        model.animations.push_back({.name = "Walk", .duration = 1.0F});
        model.animations.push_back({.name = "Jump", .duration = 1.0F});
        m_walk = AssetId{m_ids.next<IdKind::Asset>()};
        m_jump = AssetId{m_ids.next<IdKind::Asset>()};
        m_library.addModel(model, {}, std::array{m_walk, m_jump});
        m_library.setEvents(m_walk, {{.time = 0.5F, .name = "step"}});
        m_scriptAnimation = ScriptAnimation{.system = &m_animations, .library = &m_library};
    }

    /// @brief One frame as GameSession runs it.
    void frame(ScriptScene& scene, float seconds)
    {
        scene.update(seconds);
        m_animations.update(seconds);
        scene.dispatchAnimationEvents(m_animations.events());
    }

    /// @brief An entity's name, which the scripts write what they saw into.
    std::string nameOf(entt::entity entity)
    {
        return m_scene.registry().get<Scene::NameComponent>(entity).name;
    }

    /// @brief What both languages' scripts must do.
    void check(AssetId script)
    {
        const entt::entity entity = make("Hero", {script});
        m_scene.registry().emplace<Animation::Animator>(entity, Animation::Animator{.animation = m_walk});
        m_scene.registry().emplace<Animation::AnimationBlend>(entity);
        std::unique_ptr<ScriptScene> scene = scripts();
        const std::vector<std::string> report = scene->build();
        ASSERT_TRUE(report.empty()) << report.front();
        const auto& animator = m_scene.registry().get<Animation::Animator>(entity);
        EXPECT_FLOAT_EQ(m_scene.registry().get<Animation::AnimationBlend>(entity).value, 1.5F);
        frame(*scene, 0.25F);
        frame(*scene, 0.25F);
        EXPECT_EQ(animator.animation, m_walk);
        frame(*scene, 0.25F); // passes 0.5 s: the script answers the step with a jump
        EXPECT_EQ(animator.animation, m_jump);
        EXPECT_FLOAT_EQ(animator.speed, 2.0F);
        EXPECT_FLOAT_EQ(animator.fade, 0.5F);
        EXPECT_FALSE(animator.loop);
        frame(*scene, 0.25F);
        frame(*scene, 0.5F);
        EXPECT_EQ(nameOf(entity), "bad:true length:1 playing:true step Jump");
        EXPECT_TRUE(scene->errors().empty());
    }

    Animation::AnimationLibrary m_library;
    Animation::AnimationSystem m_animations{m_scene, m_transforms, m_library, m_jobs};
    AssetId m_walk;
    AssetId m_jump;
};

/// @brief The animation contract in Lua.
class LuaAnimationTest : public AnimationScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::Lua;
    }
};

/// @brief The animation contract in C#.
class CSharpAnimationTest : public AnimationScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::CSharp;
    }
};
} // namespace

// #314 T9: a script plays animations by name with options, is refused unknown names and options, and hears of named
//          moments and ends.
TEST_F(LuaAnimationTest, PlaysAnimations)
{
    check(addScript("Scripts/Hero.lua", R"(
local Hero = {}
function Hero:onStart()
    self.entity:setAnimationBlend(1.5)
    local fine = pcall(self.entity.playAnimation, self.entity, "Fly")
    local option = pcall(self.entity.playAnimation, self.entity, "Walk", { bogus = 1 })
    self.seen = string.format("bad:%s length:%d playing:%s", tostring(not fine and not option),
        self.entity:animationLength("Jump"),
        tostring(self.entity:isPlayingAnimation("Walk") and not self.entity:isPlayingAnimation("Jump")))
end
function Hero:onUpdate()
    if not self.jumped then self.entity:playAnimation("Walk") end
end
function Hero:onAnimationEvent(name)
    self.jumped = true
    self.seen = self.seen .. " " .. name
    self.entity:playAnimation("Jump", { fade = 0.5, speed = 2, loop = false })
end
function Hero:onAnimationEnd(name)
    self.entity:setName(self.seen .. " " .. name)
end
return Hero
)"));
}

TEST_F(CSharpAnimationTest, PlaysAnimations)
{
    check(addScript("Scripts/Hero.cs", R"(
public class Hero : Script
{
    string seen = "";
    bool jumped;
    static bool Fails(Action action)
    {
        try { action(); return false; } catch (Exception) { return true; }
    }
    public void OnStart()
    {
        Entity.SetAnimationBlend(1.5);
        bool bad = Fails(() => Entity.PlayAnimation("Fly")) &&
                   Fails(() => Entity.PlayAnimation("Walk", new Record { { "bogus", 1 } }));
        bool playing = Entity.IsPlayingAnimation("Walk") && !Entity.IsPlayingAnimation("Jump");
        seen = $"bad:{(bad ? "true" : "false")} length:{Entity.AnimationLength("Jump")} playing:{(playing ? "true" : "false")}";
    }
    public void OnUpdate(float dt)
    {
        if (!jumped) Entity.PlayAnimation("Walk");
    }
    public void OnAnimationEvent(string name)
    {
        jumped = true;
        seen += " " + name;
        Entity.PlayAnimation("Jump", new Record { { "fade", 0.5 }, { "speed", 2 }, { "loop", false } });
    }
    public void OnAnimationEnd(string name) => Entity.SetName(seen + " " + name);
}
)"));
}

// #343 T8: a spawned copy's scripts start after the function that spawned it, and before their first update.
TEST_F(LuaScriptTest, SpawnedEntitiesRunTheirScripts)
{
    const AssetId prefab = m_ids.next<IdKind::Asset>();
    const AssetId bullet = addScript("Scripts/Bullet.lua", R"(
local Bullet = {}
function Bullet:onStart()
    self.updates = 0
    self.entity:setName(self.entity:name() .. " started")
end
function Bullet:onUpdate(dt)
    self.updates = self.updates + 1
    self.entity:setName(self.entity:name() .. " " .. self.updates)
end
return Bullet
)");
    const AssetId gun = addScript("Scripts/Gun.lua", std::format(R"(
local Gun = {{}}
function Gun:onStart() scene.preload("{0}") end
function Gun:onUpdate(dt)
    if scene.find("done") then return end
    local made = scene.spawn("{0}", {{ position = {{0, 0, 2}}, at = self.entity }})
    assert(made:name() == "Bullet", "its script started inside the running function")
    scene.create("done")
end
return Gun
)",
                                                                 prefab.uuid()));
    const entt::entity holder = make("Gun", {gun});
    m_scene.registry().get<Scene::LocalTransform>(holder).value = {
        .position = {10.0F, 0.0F, 0.0F},
        .rotation = Math::fromEuler({0.0F, Math::toRadians(90.0F), 0.0F}),
        .scale = {3.0F, 3.0F, 3.0F}};
    std::unique_ptr<ScriptScene> scene;
    entt::entity made = entt::null;
    PrefabPlace asked;
    int preloads = 0;
    m_prefabs = {.spawn = [&](AssetId id, const PrefabPlace& place) -> Result<entt::entity>
                 {
                     EXPECT_EQ(id, prefab);
                     asked = place;
                     made = make("Bullet", {bullet});
                     scene->add(std::vector<entt::entity>{made});
                     return made;
                 },
                 .preload = [&](AssetId id) -> Result<void>
                 {
                     EXPECT_EQ(id, prefab);
                     ++preloads;
                     return {};
                 }};
    scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    EXPECT_EQ(preloads, 1);
    const auto name = [&]
    {
        return m_scene.registry().get<Scene::NameComponent>(made).name;
    };
    scene->update(c_step);
    ASSERT_TRUE(made != entt::null) << (scene->errors().empty() ? "" : scene->errors().front());
    EXPECT_EQ(name(), "Bullet started") << "onStart once the running functions are done, no onUpdate in this one";
    scene->update(c_step);
    EXPECT_EQ(name(), "Bullet started 1");
    EXPECT_EQ(scene->instanceCount(), 2U);
    // Two in front of the gun, which looks along +X: its scale of 3 isn't taken over.
    ASSERT_TRUE(asked.position && asked.rotation);
    EXPECT_NEAR(asked.position->x, 12.0F, 1e-4F);
    EXPECT_NEAR(asked.position->z, 0.0F, 1e-4F);
    EXPECT_NEAR(Math::toEuler(*asked.rotation).y, Math::toRadians(90.0F), 1e-4F);
    m_scene.destroy(made);
    scene->update(c_step);
    EXPECT_EQ(scene->instanceCount(), 1U);
    EXPECT_TRUE(scene->errors().empty());
}

TEST_F(CSharpScriptTest, SpawnedEntitiesRunTheirScripts)
{
    const AssetId prefab = m_ids.next<IdKind::Asset>();
    const AssetId bullet = addScript("Scripts/Bullet.cs", R"(
public class Bullet : Script
{
    int updates;
    public void OnStart() => Entity.SetName(Entity.Name() + " started");
    public void OnUpdate(float dt)
    {
        updates++;
        Entity.SetName(Entity.Name() + " " + updates);
    }
}
)");
    const AssetId gun = addScript("Scripts/Gun.cs", std::format(R"(
public class Gun : Script
{{
    public void OnStart() => Scene.Preload("{0}");
    public void OnUpdate(float dt)
    {{
        if (!Scene.Find("done").IsNone) return;
        Entity made = Scene.Spawn("{0}", new Record {{ {{ "position", new[] {{ 0.0, 0.0, 2.0 }} }}, {{ "at", Entity }} }});
        if (made.Name() != "Bullet") throw new Exception("its script started inside the running function");
        Scene.Create("done");
    }}
}}
)",
                                                                prefab.uuid()));
    const entt::entity holder = make("Gun", {gun});
    m_scene.registry().get<Scene::LocalTransform>(holder).value = {
        .position = {10.0F, 0.0F, 0.0F},
        .rotation = Math::fromEuler({0.0F, Math::toRadians(90.0F), 0.0F}),
        .scale = {3.0F, 3.0F, 3.0F}};
    std::unique_ptr<ScriptScene> scene;
    entt::entity made = entt::null;
    PrefabPlace asked;
    int preloads = 0;
    m_prefabs = {.spawn = [&](AssetId id, const PrefabPlace& place) -> Result<entt::entity>
                 {
                     EXPECT_EQ(id, prefab);
                     asked = place;
                     made = make("Bullet", {bullet});
                     scene->add(std::vector<entt::entity>{made});
                     return made;
                 },
                 .preload = [&](AssetId id) -> Result<void>
                 {
                     EXPECT_EQ(id, prefab);
                     ++preloads;
                     return {};
                 }};
    scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    EXPECT_EQ(preloads, 1);
    const auto name = [&]
    {
        return m_scene.registry().get<Scene::NameComponent>(made).name;
    };
    scene->update(c_step);
    ASSERT_TRUE(made != entt::null) << (scene->errors().empty() ? "" : scene->errors().front());
    EXPECT_EQ(name(), "Bullet started") << "onStart once the running functions are done, no onUpdate in this one";
    scene->update(c_step);
    EXPECT_EQ(name(), "Bullet started 1");
    EXPECT_EQ(scene->instanceCount(), 2U);
    // Two in front of the gun, which looks along +X: its scale of 3 isn't taken over.
    ASSERT_TRUE(asked.position && asked.rotation);
    EXPECT_NEAR(asked.position->x, 12.0F, 1e-4F);
    EXPECT_NEAR(asked.position->z, 0.0F, 1e-4F);
    EXPECT_NEAR(Math::toEuler(*asked.rotation).y, Math::toRadians(90.0F), 1e-4F);
    m_scene.destroy(made);
    scene->update(c_step);
    EXPECT_EQ(scene->instanceCount(), 1U);
    EXPECT_TRUE(scene->errors().empty());
}

// #343: what scene.spawn refuses, and why.
TEST_F(ScriptTest, SpawnChecksItsArguments)
{
    const entt::entity entity = make("Box");
    ApiContext context{.scene = m_scene,
                       .transforms = m_transforms,
                       .components = m_components,
                       .log = m_log,
                       .input = nullptr,
                       .phase = ScriptPhase::Update,
                       .delta = 0.0F,
                       .seconds = 0.0,
                       .script = {}};
    const std::string id = m_ids.next<IdKind::Asset>().uuid().toString();
    const auto error = [&](std::vector<ScriptValue> arguments)
    {
        const Result<ScriptValue> result = callApi(*findApi("scene", "spawn"), context, arguments);
        return result ? std::string{} : result.error().message;
    };
    const auto option = [](std::string name, ScriptValue value)
    {
        return ScriptValue{ScriptRecord{{{.name = std::move(name), .value = std::move(value)}}}};
    };
    EXPECT_NE(error({std::string{"Bullet"}}).find("isn't a prefab asset's ID"), std::string::npos);
    EXPECT_NE(error({id}).find("while a game runs"), std::string::npos);
    context.prefabs.spawn = [entity](AssetId, const PrefabPlace&) -> Result<entt::entity>
    {
        return entity;
    };
    EXPECT_EQ(error({id}), "");
    EXPECT_EQ(error({id, option("rotation", std::vector<double>{0.0, 90.0, 0.0})}), "");
    EXPECT_NE(error({id, option("place", 1.0)}).find("no option \"place\""), std::string::npos);
    EXPECT_NE(error({id, option("position", std::vector<double>{1.0})}).find("3 numbers"), std::string::npos);
    EXPECT_NE(error({id, option("rotation", std::vector<double>{0.0, 0.0, 0.0, 0.0})}).find("zeros"),
              std::string::npos);
    EXPECT_NE(error({id, option("parent", 1.0)}).find("must be an entity"), std::string::npos);
    EXPECT_NE(error({id, ScriptRecord{{{.name = "parent", .value = ScriptEntity{entity}},
                                       {.name = "at", .value = ScriptEntity{entity}}}}})
                  .find("don't go together"),
              std::string::npos);
}

// #325 T12: callFunction() returns what a script's function returned, tells apart a missing function and an error, and
// finds the function on whichever of the entity's scripts has it.
TEST_F(LuaScriptTest, CallsReturnValues)
{
    const AssetId other = addScript("Scripts/Other.lua", "return { onStart = function(self) end }");
    const AssetId script = addScript("Scripts/Guard.lua", R"(
local Guard = {}
function Guard:patrol(dt, args) return "speed " .. args.speed .. " dt " .. dt end
function Guard:sees() return true end
function Guard:quiet() end
function Guard:breaks() error("ouch") end
return Guard
)");
    const entt::entity guard = make("Guard", {other, script});
    const std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    const auto call = [&](std::string_view function, std::vector<ScriptValue> arguments = {})
    {
        return scene->callFunction(guard, function, arguments, c_step);
    };
    const ScriptValue record{ScriptRecord{{{.name = "speed", .value = 2.5}}}};
    Result<std::optional<ScriptValue>> answer = call("patrol", {ScriptValue{0.5}, record});
    ASSERT_TRUE(answer.has_value()) << answer.error().message;
    ASSERT_TRUE(answer->has_value());
    EXPECT_EQ(**answer, ScriptValue{std::string{"speed 2.5 dt 0.5"}});
    answer = call("sees");
    ASSERT_TRUE(answer.has_value() && answer->has_value());
    EXPECT_EQ(**answer, ScriptValue{true});
    answer = call("quiet");
    ASSERT_TRUE(answer.has_value() && answer->has_value());
    EXPECT_EQ(**answer, ScriptValue{});
    answer = call("dance");
    ASSERT_TRUE(answer.has_value()) << answer.error().message;
    EXPECT_FALSE(answer->has_value()) << "no script has it";
    answer = scene->callFunction(make("Nobody"), "patrol", {}, c_step);
    ASSERT_TRUE(answer.has_value());
    EXPECT_FALSE(answer->has_value());

    EXPECT_FALSE(call("breaks").has_value());
    EXPECT_TRUE(anyError(*scene, "Guard.lua")) << "reported with its file";
    const std::size_t errors = scene->errors().size();
    EXPECT_EQ(call("patrol", {ScriptValue{0.5}, record}).error().code, ErrorCode::Cancelled) << "it stopped";
    EXPECT_EQ(scene->errors().size(), errors) << "and is reported once";
}

// #325 T12, in C#.
TEST_F(CSharpScriptTest, CallsReturnValues)
{
    const AssetId other = addScript("Scripts/Other.cs", "public class Other : Script { public void OnStart() { } }");
    const AssetId script = addScript("Scripts/Guard.cs", R"(
public class Guard : Script
{
    public string Patrol(float dt, Record args) => FormattableString.Invariant($"speed {args["speed"]} dt {dt}");
    public bool Sees() => true;
    public void Quiet() { }
    public string Breaks() => throw new Exception("ouch");
}
)");
    const entt::entity guard = make("Guard", {other, script});
    const std::unique_ptr<ScriptScene> scene = scripts();
    const std::vector<std::string> report = scene->build();
    ASSERT_TRUE(report.empty()) << report.front();
    const auto call = [&](std::string_view function, std::vector<ScriptValue> arguments = {})
    {
        return scene->callFunction(guard, function, arguments, c_step);
    };
    const ScriptValue record{ScriptRecord{{{.name = "speed", .value = 2.5}}}};
    Result<std::optional<ScriptValue>> answer = call("patrol", {ScriptValue{0.5}, record});
    ASSERT_TRUE(answer.has_value()) << answer.error().message;
    ASSERT_TRUE(answer->has_value());
    EXPECT_EQ(**answer, ScriptValue{std::string{"speed 2.5 dt 0.5"}});
    answer = call("sees");
    ASSERT_TRUE(answer.has_value() && answer->has_value());
    EXPECT_EQ(**answer, ScriptValue{true});
    answer = call("quiet");
    ASSERT_TRUE(answer.has_value() && answer->has_value());
    EXPECT_EQ(**answer, ScriptValue{});
    answer = call("dance");
    ASSERT_TRUE(answer.has_value()) << answer.error().message;
    EXPECT_FALSE(answer->has_value()) << "no script has it";
    answer = scene->callFunction(make("Nobody"), "patrol", {}, c_step);
    ASSERT_TRUE(answer.has_value());
    EXPECT_FALSE(answer->has_value());

    EXPECT_FALSE(call("breaks").has_value());
    EXPECT_TRUE(anyError(*scene, "Guard.cs")) << "reported with its file";
    const std::size_t errors = scene->errors().size();
    EXPECT_EQ(call("patrol", {ScriptValue{0.5}, record}).error().code, ErrorCode::Cancelled) << "it stopped";
    EXPECT_EQ(scene->errors().size(), errors) << "and is reported once";
}

// #345 T9: scripts read actions, sticks and the mouse, lock it, shake the gamepad and change an action's controls.
TEST_F(LuaScriptTest, ActionsAndGamepads)
{
    const AssetId script = addScript("Scripts/Pad.lua", R"(
local Pad = {}
function Pad:onUpdate(dt)
    local v = input.vector("A", "D", "S", "W")
    local m = input.mouseDelta()
    local out = { tostring(input.isDown("Fire")), tostring(input.wasPressed("fire")),
        string.format("%.1f", input.value("Fire")), string.format("%.0f", input.axis("PadLeftStickLeft", "PadLeftStickRight")),
        string.format("%.2f", v[1]), string.format("%.0f", m[1]), string.format("%.0f", m[2]),
        string.format("%.0f", input.wheel()), tostring(input.gamepadConnected()), tostring(input.isMouseLocked()),
        input.pressedControl() }
    input.lockMouse(true)
    input.rumble(1, 0.5, 0.25)
    input.setControls("Fire", { "F2" })
    out[#out + 1] = table.concat(input.controls("Fire"), ",")
    input.resetControls("Fire")
    out[#out + 1] = table.concat(input.controls("Fire"), ",")
    input.setControls("Fire", { "F2" })
    self.entity:setName(table.concat(out, " "))
end
return Pad
)");
    runActionScript(script);
}

TEST_F(CSharpScriptTest, ActionsAndGamepads)
{
    const AssetId script = addScript("Scripts/Pad.cs", R"(using System.Globalization;
public class Pad : Script
{
    static string Text(double value, string format) => value.ToString(format, CultureInfo.InvariantCulture);
    public void OnUpdate()
    {
        var v = Input.Vector("A", "D", "S", "W");
        var m = Input.MouseDelta();
        string text = string.Join(" ", Input.IsDown("Fire").ToString().ToLower(),
            Input.WasPressed("fire").ToString().ToLower(), Text(Input.Value("Fire"), "F1"),
            Text(Input.Axis("PadLeftStickLeft", "PadLeftStickRight"), "F0"), Text(v[0], "F2"), Text(m[0], "F0"),
            Text(m[1], "F0"), Text(Input.Wheel(), "F0"), Input.GamepadConnected().ToString().ToLower(),
            Input.IsMouseLocked().ToString().ToLower(), Input.PressedControl());
        Input.LockMouse(true);
        Input.Rumble(1, 0.5, 0.25);
        Input.SetControls("Fire", new[] { "F2" });
        text += " " + string.Join(",", Input.Controls("Fire"));
        Input.ResetControls("Fire");
        text += " " + string.Join(",", Input.Controls("Fire"));
        Input.SetControls("Fire", new[] { "F2" });
        Entity.SetName(text);
    }
}
)");
    runActionScript(script);
}

// ---- Script helpers (#362): turning, spin, sweeps with layers, and world to screen
// -----------------------------------

// #362 T6: reading and changing which way an entity faces, under a turned parent, and in a 2D scene.
TEST_F(LuaScriptTest, TurnsEntities)
{
    runTurningScript(addScript("Scripts/TurnsEntities.lua", R"(
local function r(v) return math.floor(v * 10 + 0.5) end
local function t(v) return r(v[1]) .. "," .. r(v[2]) .. "," .. r(v[3]) end
return { onStart = function(self)
    local e, out = self.entity, {}
    local function add(text) out[#out + 1] = text end
    add(t(e:worldPosition()))
    add(t(e:forward()))
    add(t(e:localDirection(1, 0, 0)))
    e:lookAt(12, 0, 5)
    add(t(e:forward()))
    add(t(e:rotation()))
    add(r(e:turnTowards(22, 0, 0, 30)))
    add(r(e:turnTowards(22, 0, 0, 90)))
    e:setRotation(0, 0, 0)
    for _ = 1, 9 do e:rotate(0, 10, 0) end
    add(t(e:rotation()))
    e:lookAt(12, 9, 0)
    add(t(e:forward()))
    e:lookAt(12, 0, 0)
    add(t(e:worldDirection(0, 0, 1)))
    local refused = 0
    if not pcall(e.turnTowards, e, 0, 0, 0, -1) then refused = refused + 1 end
    if not pcall(e.setRotation, e, 0 / 0, 0, 0) then refused = refused + 1 end
    add("refused:" .. refused)
    e:setName(table.concat(out, " "))
end }
)"));
}

TEST_F(CSharpScriptTest, TurnsEntities)
{
    runTurningScript(addScript("Scripts/TurnsEntities.cs", R"(
public class TurnsEntities : Script
{
    static int R(double v) => (int)Math.Floor(v * 10 + 0.5);
    static string T(double[] v) => $"{R(v[0])},{R(v[1])},{R(v[2])}";
    public void OnStart()
    {
        var o = new List<string>();
        o.Add(T(Entity.WorldPosition()));
        o.Add(T(Entity.Forward()));
        o.Add(T(Entity.LocalDirection(1, 0, 0)));
        Entity.LookAt(12, 0, 5);
        o.Add(T(Entity.Forward()));
        o.Add(T(Entity.Rotation()));
        o.Add(R(Entity.TurnTowards(22, 0, 0, 30)).ToString());
        o.Add(R(Entity.TurnTowards(22, 0, 0, 90)).ToString());
        Entity.SetRotation(0, 0, 0);
        for (int i = 0; i < 9; ++i) { Entity.Rotate(0, 10, 0); }
        o.Add(T(Entity.Rotation()));
        Entity.LookAt(12, 9, 0);
        o.Add(T(Entity.Forward()));
        Entity.LookAt(12, 0, 0);
        o.Add(T(Entity.WorldDirection(0, 0, 1)));
        int refused = 0;
        try { Entity.TurnTowards(0, 0, 0, -1); } catch (Exception) { ++refused; }
        try { Entity.SetRotation(double.NaN, 0, 0); } catch (Exception) { ++refused; }
        o.Add($"refused:{refused}");
        Entity.SetName(string.Join(" ", o));
    }
}
)"));
}

TEST_F(LuaScriptTest, TurnsEntitiesIn2D)
{
    runTurningScript2D(addScript("Scripts/Turn2D.lua", R"(
local function r(v) return math.floor(v * 10 + 0.5) end
local function t(v) return r(v[1]) .. "," .. r(v[2]) .. "," .. r(v[3]) end
return { onStart = function(self)
    local e = self.entity
    e:lookAt(0, 5)
    local out = { t(e:rotation()), t(e:right()), r(e:turnTowards(5, 0, 7, 45)) }
    out[4] = t(e:rotation())
    e:setName(table.concat(out, " "))
end }
)"));
}

// #362 T7: setting a spin, an impulse, a torque held for a second, and a turn given to an entity with a body.
TEST_F(LuaPhysicsTest, SpinsBodies)
{
    runSpinScript(addScript("Scripts/SpinsBodies.lua", R"(
local Spin = {}
function Spin:onStart()
    self.kind = self.entity:name()
    if self.kind == "Set" then self.entity:setAngularVelocity(0, 90, 0) end
    if self.kind == "Flat" then self.entity:setAngularVelocity(0, 0, 90) end
    if self.kind == "Kicked" then self.entity:addAngularImpulse(0.1, 0, 0) end
    if self.kind == "Aimed" then self.entity:lookAt(-100, 0, 0) end
end
function Spin:onFixedUpdate()
    if self.kind == "Pushed" then self.entity:addTorque(0, 0, 0.1) end
end
function Spin:onUpdate()
    local v = self.entity:angularVelocity()
    self.entity:setName(string.format("%d,%d,%d", math.floor(v[1] + 0.5), math.floor(v[2] + 0.5), math.floor(v[3] + 0.5)))
end
return Spin
)"));
}

TEST_F(CSharpPhysicsTest, SpinsBodies)
{
    runSpinScript(addScript("Scripts/SpinsBodies.cs", R"(
public class SpinsBodies : Script
{
    string kind = "";
    static int R(double v) => (int)Math.Floor(v + 0.5);
    public void OnStart()
    {
        kind = Entity.Name();
        if (kind == "Set") { Entity.SetAngularVelocity(0, 90, 0); }
        if (kind == "Flat") { Entity.SetAngularVelocity(0, 0, 90); }
        if (kind == "Kicked") { Entity.AddAngularImpulse(0.1, 0); }
        if (kind == "Aimed") { Entity.LookAt(-100, 0); }
    }
    public void OnFixedUpdate()
    {
        if (kind == "Pushed") { Entity.AddTorque(0, 0, 0.1); }
    }
    public void OnUpdate()
    {
        double[] v = Entity.AngularVelocity();
        Entity.SetName($"{R(v[0])},{R(v[1])},{R(v[2])}");
    }
}
)"));
}

// #362 T8: spheres, circles and boxes swept through space, overlapping boxes, and queries limited to layers.
TEST_F(LuaPhysicsTest, SweepsAndLayers)
{
    runSweepScript(addScript("Scripts/SweepsAndLayers.lua", R"(
local function show(hit) return hit and hit.entity:name() .. " " .. math.floor(hit.distance * 10 + 0.5) or "nil" end
return { onUpdate = function(self)
    local enemies, o, z = { "Enemies" }, { 0, 0, 0 }, { 0, 0, 1 }
    local friend, friend2 = scene.find("Friend"), scene.find("Friend2D")
    local refused = 0
    local function refuse(f, ...) if not pcall(f, ...) then refused = refused + 1 end end
    refuse(physics.raycast, o, z, 10, nil, { "Nobody" })
    refuse(physics.sweepSphere, o, 0, z, 10)
    refuse(physics.sweepBox, o, { 1, -1, 1 }, o, z, 10)
    refuse(physics2d.sweepBox, { 0, 0 }, { 1, 1 }, 0, { 0, 0 }, 10)
    local three = table.concat({ show(physics.raycast(o, z, 100)), show(physics.raycast(o, z, 100, nil, enemies)),
        show(physics.sweepSphere(o, 0.5, z, 100, nil, enemies)),
        show(physics.sweepBox(o, { 1, 1, 1 }, { 0, 0, 0 }, z, 100, nil, enemies)),
        #physics.overlapBox({ 0, 0, 5 }, { 1, 1, 1 }, { 0, 45, 0 }),
        #physics.overlapBox({ 0, 0, 5 }, { 1, 1, 1 }, { 0, 0, 0 }, friend),
        #physics.overlapSphere({ 0, 0, 5 }, 1, nil, enemies) }, ",")
    local p, x = { 0, 0 }, { 1, 0 }
    local two = table.concat({ show(physics2d.raycast(p, x, 100)), show(physics2d.raycast(p, x, 100, nil, enemies)),
        show(physics2d.sweepCircle(p, 0.5, x, 100, nil, enemies)),
        show(physics2d.sweepBox(p, { 1, 1 }, 0, x, 100, nil, enemies)),
        #physics2d.overlapBox({ 5, 0 }, { 1, 1 }, 45), #physics2d.overlapBox({ 5, 0 }, { 1, 1 }, 0, friend2),
        #physics2d.overlapCircle({ 5, 0 }, 1, nil, enemies) }, ",")
    self.entity:setName(three .. " " .. two .. " refused:" .. refused)
end }
)"));
}

TEST_F(CSharpPhysicsTest, SweepsAndLayers)
{
    runSweepScript(addScript("Scripts/SweepsAndLayers.cs", R"(
public class SweepsAndLayers : Script
{
    static string Show(Record? hit) =>
        hit == null ? "nil" : $"{hit.GetEntity("entity").Name()} {(int)Math.Floor(hit.GetNumber("distance") * 10 + 0.5)}";
    int refused;
    void Refuse(Action action)
    {
        try { action(); } catch (Exception) { ++refused; }
    }
    public void OnUpdate()
    {
        refused = 0;
        string[] enemies = { "Enemies" };
        double[] o = { 0, 0, 0 }, z = { 0, 0, 1 }, one = { 1, 1, 1 };
        Entity friend = Scene.Find("Friend"), friend2 = Scene.Find("Friend2D");
        Refuse(() => Physics.Raycast(o, z, 10, null, new[] { "Nobody" }));
        Refuse(() => Physics.SweepSphere(o, 0, z, 10));
        Refuse(() => Physics.SweepBox(o, new double[] { 1, -1, 1 }, o, z, 10));
        Refuse(() => Physics2D.SweepBox(new double[] { 0, 0 }, new double[] { 1, 1 }, 0, new double[] { 0, 0 }, 10));
        string three = string.Join(",", Show(Physics.Raycast(o, z, 100)),
            Show(Physics.Raycast(o, z, 100, null, enemies)), Show(Physics.SweepSphere(o, 0.5, z, 100, null, enemies)),
            Show(Physics.SweepBox(o, one, o, z, 100, null, enemies)),
            Physics.OverlapBox(new double[] { 0, 0, 5 }, one, new double[] { 0, 45, 0 }).Length,
            Physics.OverlapBox(new double[] { 0, 0, 5 }, one, o, friend).Length,
            Physics.OverlapSphere(new double[] { 0, 0, 5 }, 1, null, enemies).Length);
        double[] p = { 0, 0 }, x = { 1, 0 }, five = { 5, 0 }, unit = { 1, 1 };
        string two = string.Join(",", Show(Physics2D.Raycast(p, x, 100)),
            Show(Physics2D.Raycast(p, x, 100, null, enemies)), Show(Physics2D.SweepCircle(p, 0.5, x, 100, null, enemies)),
            Show(Physics2D.SweepBox(p, unit, 0, x, 100, null, enemies)), Physics2D.OverlapBox(five, unit, 45).Length,
            Physics2D.OverlapBox(five, unit, 0, friend2).Length, Physics2D.OverlapCircle(five, 1, null, enemies).Length);
        Entity.SetName($"{three} {two} refused:{refused}");
    }
}
)"));
}

// #362 T9: where points are in the picture: in it, beside it and behind the camera; nil without a camera.
TEST_F(LuaScriptTest, WorldToScreen)
{
    runScreenScript(addScript("Scripts/WorldToScreen.lua", R"(
local function r(v) return math.floor(v + 0.5) end
local function show(position, margin)
    local s = camera.worldToScreen(position, margin)
    if not s then return "nil" end
    return string.format("%d,%d,%d,%d %s %s %d %d", r(s.x * 100), r(s.y * 100), r(s.edgeX * 100), r(s.edgeY * 100),
        s.visible and "in" or "out", s.behind and "behind" or "front", r(s.angle), r(s.distance))
end
return { onUpdate = function(self)
    if show({ 0, 0, 0 }) == "nil" then
        self.entity:setName("nil")
        return
    end
    self.entity:setName(table.concat({ show({ 10, 5, 0 }), show({ 40, 0, 0 }, 0.1), show({ 0, 5, -20 }, 0.1),
        show({ 0, 0, -20 }, 0.1) }, " | "))
end }
)"));
}

TEST_F(CSharpScriptTest, WorldToScreen)
{
    runScreenScript(addScript("Scripts/WorldToScreen.cs", R"(
public class WorldToScreen : Script
{
    static int R(double v) => (int)Math.Floor(v + 0.5);
    static string Show(double[] position, double margin = 0)
    {
        Record? s = Camera.WorldToScreen(position, margin);
        if (s == null) { return "nil"; }
        string seen = s.GetBool("visible") ? "in" : "out", side = s.GetBool("behind") ? "behind" : "front";
        return $"{R(s.GetNumber("x") * 100)},{R(s.GetNumber("y") * 100)},{R(s.GetNumber("edgeX") * 100)},"
            + $"{R(s.GetNumber("edgeY") * 100)} {seen} {side} {R(s.GetNumber("angle"))} {R(s.GetNumber("distance"))}";
    }
    public void OnUpdate()
    {
        if (Show(new double[] { 0, 0, 0 }) == "nil") { Entity.SetName("nil"); return; }
        Entity.SetName(string.Join(" | ", Show(new double[] { 10, 5, 0 }), Show(new double[] { 40, 0, 0 }, 0.1),
            Show(new double[] { 0, 5, -20 }, 0.1), Show(new double[] { 0, 0, -20 }, 0.1)));
    }
}
)"));
}

// ---- compute shaders (#366) -----------------------------------------------------------------------------------------

namespace
{
/// @brief Scripts with a ComputeScene whose one program has a number, a vector and a buffer to read.
class ComputeScriptTest : public ScriptTest
{
protected:
    void registerMore() override
    {
        Effects::registerEffectComponents(m_components);
        m_scriptCompute = &m_compute;
    }

    /// @brief What both languages' scripts must do; the script says in its entity's name what it was refused and read.
    void check(AssetId script)
    {
        const Result<Assets::ComputeProgram> program = Assets::parseComputeProgram(R"(version = 1
shader = "Swarm.hlsl"
[[buffer]]
name = "hits"
count = 2
read = "uint"
write = "uint"
[[buffer]]
name = "hidden"
[[value]]
name = "speed"
[[value]]
name = "target"
type = "float3"
[[step]]
entry = "csMove"
groups = 1
)",
                                                                                   "Swarm.m2compute");
        ASSERT_TRUE(program) << program.error().message;
        m_program = std::make_shared<const Assets::ComputeProgram>(program.value());
        const entt::entity entity = make("Swarm", {script});
        make("Plain", {});
        m_scene.registry().emplace_or_replace<Scene::WorldTransform>(entity);
        m_scene.registry().emplace<Effects::ComputeEffect>(
            entity, Effects::ComputeEffect{.program = m_ids.next<IdKind::Asset>()});
        m_compute.update(m_scene, {.seconds = 0.1F, .playing = true});
        std::unique_ptr<ScriptScene> scene = scripts();
        const std::vector<std::string> report = scene->build();
        ASSERT_TRUE(report.empty()) << report.front();
        std::vector<float> values(4);
        const std::uint32_t starts = m_compute.runs()[0].starts;
        for (int i = 0; i < 3; ++i)
        {
            scene->update(0.1F);
            m_compute.update(m_scene, {.seconds = 0.1F, .playing = true});
            const Effects::ComputeRun& run = m_compute.runs()[0];
            if (i == 0)
            {
                ASSERT_EQ(run.values.size(), values.size() * sizeof(float));
                std::memcpy(values.data(), run.values.data(), run.values.size());
                m_compute.setResults(std::array{Effects::ComputeResult{
                    .key = run.key, .starts = run.starts, .time = run.time, .buffer = "hits", .words = {3, 4}}});
            }
            if (i == 1)
            {
                EXPECT_TRUE(run.writes.empty()) << "the restart after it forgets it";
            }
        }
        EXPECT_TRUE(scene->errors().empty());
        EXPECT_EQ(values, (std::vector{2.5F, 1.0F, 2.0F, 3.0F}));
        EXPECT_NE(m_compute.runs()[0].starts, starts) << "restarted";
        EXPECT_EQ(m_scene.registry().get<Scene::NameComponent>(entity).name,
                  "refused:true none:true read:3,4 gone:true");
        ASSERT_EQ(m_compute.runs()[0].writes.size(), 1U);
        EXPECT_EQ(m_compute.runs()[0].writes[0].word, 1U);
        EXPECT_EQ(m_compute.runs()[0].writes[0].words, std::vector<std::uint32_t>{9});
    }

    std::shared_ptr<const Assets::ComputeProgram> m_program;
    Effects::ComputeScene m_compute{[this](AssetId)
                                    {
                                        return Effects::ComputeSource{m_program, nullptr};
                                    }};
};

/// @brief The compute contract in Lua.
class LuaComputeTest : public ComputeScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::Lua;
    }
};

/// @brief The compute contract in C#.
class CSharpComputeTest : public ComputeScriptTest
{
protected:
    [[nodiscard]] std::optional<ScriptLanguage> language() const override
    {
        return ScriptLanguage::CSharp;
    }
};
} // namespace

// #366 T12: a script sets values, reads what the shader wrote once it has come, restarts it, and is told what's wrong.
TEST_F(LuaComputeTest, ComputeFunctions)
{
    check(addScript("Scripts/Swarm.lua", R"(
local Swarm = {}
function Swarm:onUpdate()
    local e = self.entity
    self.frame = (self.frame or 0) + 1
    if self.frame == 1 then
        local plain = scene.find("Plain")
        local refused = not pcall(plain.restartCompute, plain) and not pcall(e.setComputeValue, e, "sped", 1)
            and not pcall(e.setComputeValue, e, "target", 1) and not pcall(e.setComputeValue, e, "speed", "fast")
            and not pcall(e.readCompute, e, "hidden") and not pcall(e.writeCompute, e, "hidden", 0, { 1 })
            and not pcall(e.writeCompute, e, "hits", 2, { 1 }) and not pcall(e.writeCompute, e, "hits", 0.5, { 1 })
            and not pcall(e.computeAge, e, "hidden") and e:computeAge("hits") == nil
        e:setComputeValue("speed", 2.5)
        e:setComputeValue("target", { 1, 2, 3 })
        self.seen = "refused:" .. tostring(refused) .. " none:" .. tostring(e:readCompute("hits") == nil)
    elseif self.frame == 2 then
        local hits = e:readCompute("hits")
        self.seen = self.seen .. string.format(" read:%d,%d", hits[1], hits[2])
        assert(e:computeAge("hits") == 0, "computeAge")
        e:writeCompute("hits", 0, { 8 })
        e:restartCompute()
    else
        e:writeCompute("hits", 1, { 9 })
        e:setName(self.seen .. " gone:" .. tostring(e:readCompute("hits") == nil))
    end
end
return Swarm
)"));
}

TEST_F(CSharpComputeTest, ComputeFunctions)
{
    check(addScript("Scripts/Swarm.cs", R"(
public class Swarm : Script
{
    string seen = "";
    int frame;
    static bool Fails(Action action)
    {
        try { action(); return false; } catch (Exception) { return true; }
    }
    static string Say(bool value) => value ? "true" : "false";
    public void OnUpdate()
    {
        ++frame;
        if (frame == 1)
        {
            var plain = Scene.Find("Plain");
            bool refused = Fails(() => plain.RestartCompute()) && Fails(() => Entity.SetComputeValue("sped", 1))
                && Fails(() => Entity.SetComputeValue("target", 1))
                && Fails(() => Entity.SetComputeValue("speed", "fast")) && Fails(() => Entity.ReadCompute("hidden"))
                && Fails(() => Entity.WriteCompute("hidden", 0, new double[] { 1 }))
                && Fails(() => Entity.WriteCompute("hits", 2, new double[] { 1 }));
            Entity.SetComputeValue("speed", 2.5);
            Entity.SetComputeValue("target", new double[] { 1, 2, 3 });
            seen = $"refused:{Say(refused)} none:{Say(Entity.ReadCompute("hits").Length == 0)}";
        }
        else if (frame == 2)
        {
            var hits = Entity.ReadCompute("hits");
            seen += $" read:{hits[0]},{hits[1]}";
            if (Entity.ComputeAge("hits") != 0) throw new Exception("ComputeAge");
            Entity.WriteCompute("hits", 0, new double[] { 8 });
            Entity.RestartCompute();
        }
        else { Entity.WriteCompute("hits", 1, new double[] { 9 }); Entity.SetName(seen + " gone:" + Say(Entity.ReadCompute("hits").Length == 0)); }
    }
}
)"));
}
