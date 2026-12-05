/// @file
/// @brief Tests for scripting: the language-neutral API table and the Script component, and the contract every
///        language passes (Lua now; .NET later runs the same scenarios). Language tests skip in a build without it.

#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Platform/Input/InputSystem.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>
#include <Meow2/Scripting/ScriptApi.h>
#include <Meow2/Scripting/ScriptComponents.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <memory_resource>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Scripting;

constexpr float c_step = 1.0F / 60.0F;

/// @brief A scene with transforms and the Script component, scripts kept in memory, and input.
class ScriptTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        Scene::registerSceneComponents(m_components);
        registerScriptComponents(m_components);
        m_components.registerAll(m_scene);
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
        return std::make_unique<ScriptScene>(ScriptSceneDeps{.scene = m_scene,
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
                                                             .input = &m_input});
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
    std::map<AssetId, ScriptSource> m_sources;
};

/// @brief The contract in Lua: skipped in a build without it.
class LuaScriptTest : public ScriptTest
{
protected:
    void SetUp() override
    {
        if (!scriptLanguageAvailable(ScriptLanguage::Lua))
        {
            GTEST_SKIP() << "this build has no Lua (MEOW2_SCRIPTING_LUA)";
        }
        ScriptTest::SetUp();
    }
};
} // namespace

// #276 T1: every API function has a module, a unique name, a description and named parameters; entity functions
//          take the entity first, so every language can bind them as methods.
TEST(ScriptApi, EveryFunctionDescribed)
{
    std::set<std::pair<std::string_view, std::string_view>> names;
    const std::set<std::string_view> modules{"entity", "scene", "input", "time", "log"};
    ASSERT_FALSE(scriptApi().empty());
    for (const ApiFunction& function : scriptApi())
    {
        EXPECT_TRUE(modules.contains(function.module)) << function.module;
        EXPECT_FALSE(function.name.empty());
        EXPECT_FALSE(function.description.empty()) << function.name;
        EXPECT_NE(function.call, nullptr) << function.name;
        EXPECT_TRUE(names.emplace(function.module, function.name).second)
            << function.module << "." << function.name << " twice";
        for (const ApiParam& param : function.params)
        {
            EXPECT_FALSE(param.name.empty()) << function.name;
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
    EXPECT_TRUE(scene->errors().empty()) << scene->errors().front();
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
    EXPECT_TRUE(scene->errors().empty()) << scene->errors().front();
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
    EXPECT_TRUE(anyError(*scene, "Scripts/Typo.lua:1: input.isDown: there's no key or mouse button 'Wup'"))
        << (scene->errors().empty() ? std::string{} : scene->errors().front());
}

// #276 T6: scripts create entities (with a transform), find them by name and ID, re-parent and destroy them (with
//          their children).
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
for _, name in ipairs({ "io", "os", "package", "debug", "load", "dofile", "loadfile", "require" }) do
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
