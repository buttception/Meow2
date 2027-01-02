/// @file
/// @brief Tests for GameRun: changing scenes, kept values, loading screens and saves, as the editor's Play and
///        Meow2Player run them.

#include "Assets/SkinnedBar.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Audio/AudioComponents.h>
#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Game/GameRun.h>
#include <Meow2/Game/GameSession.h>
#include <Meow2/Game/GameWorld.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsLibrary.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>
#include <Meow2/Scripting/DotNetLibrary.h>
#include <Meow2/Scripting/SaveFiles.h>
#include <Meow2/Scripting/ScriptComponents.h>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using Meow2::AssetId;
using Meow2::Scripting::ScriptLanguage;

/// @brief A project whose scenes each have one scripted entity, mounted as `game`.
class GameRunTest : public ::testing::Test
{
protected:
    GameRunTest()
    {
        m_root = fs::temp_directory_path() / std::format("meow2-run-{}", m_ids.next<Meow2::IdKind::Asset>().uuid());
        fs::create_directories(m_root / "Assets");
        fs::create_directories(m_root / "Scenes");
        Meow2::Scene::registerSceneComponents(m_components);
        Meow2::Renderer::registerRenderComponents(m_components);
        Meow2::Physics::registerPhysicsComponents(m_components);
        Meow2::Scripting::registerScriptComponents(m_components);
        Meow2::Audio::registerAudioComponents(m_components);
    }

    ~GameRunTest() override
    {
        std::error_code error;
        fs::remove_all(m_root, error);
    }

    GameRunTest(const GameRunTest&) = delete;            ///< Not copyable.
    GameRunTest& operator=(const GameRunTest&) = delete; ///< Not copyable.

    void SetUp() override
    {
        ASSERT_TRUE(m_files.mountDirectory("game", m_root, Meow2::FileSystem::MountAccess::ReadWrite));
    }

    static void write(const fs::path& path, const std::string& text)
    {
        std::ofstream{path, std::ios::binary} << text;
    }

    /// @brief Adds a script; `extension` picks its language.
    AssetId addScript(const std::string& name, const std::string& text, const std::string& extension = "lua")
    {
        const AssetId id = m_ids.next<Meow2::IdKind::Asset>();
        write(m_root / "Assets" / std::format("{}.{}", name, extension), text);
        write(m_root / "Assets" / std::format("{}.{}.meta", name, extension), std::format("id = \"{}\"\n", id.uuid()));
        EXPECT_TRUE(m_assets.scan("game").has_value());
        return id;
    }

    /// @brief A Lua script from the bodies of its functions.
    AssetId addLua(const std::string& name, const std::string& onStart, const std::string& onUpdate = "")
    {
        return addScript(name, std::format("local S = {{}}\nfunction S:onStart()\n{}\nend\n"
                                           "function S:onUpdate(dt)\n{}\nend\n"
                                           "function S:onDestroy() game.set(\"destroyed\", scene.current()) end\n"
                                           "return S\n",
                                           onStart, onUpdate));
    }

    /// @brief Makes the world's scene one entity named like the scene, with a script.
    entt::entity fill(const std::string& name, AssetId script)
    {
        m_world.newScene();
        const entt::entity entity = m_world.scene().create(name);
        m_world.hierarchy().add(entity);
        m_world.scene().registry().emplace<Meow2::Scripting::Script>(entity,
                                                                     Meow2::Scripting::Script{.scripts = {script}});
        return entity;
    }

    /// @brief Saves a scene of fill() as `Scenes/<name>.m2scene`.
    void addScene(const std::string& name, AssetId script)
    {
        fill(name, script);
        saveAs(name);
    }

    void saveAs(const std::string& name)
    {
        const Meow2::Result<std::string> text = m_world.snapshot();
        ASSERT_TRUE(text.has_value());
        write(m_root / "Scenes" / (name + ".m2scene"), *text);
    }

    /// @brief Plays the world's scene, or a file opened first.
    std::unique_ptr<Meow2::Game::GameRun> start(const std::string& scene, std::optional<std::string> text = {},
                                                ScriptLanguage language = ScriptLanguage::Lua)
    {
        const std::string path = std::format("game/Scenes/{}.m2scene", scene);
        if (!text)
        {
            EXPECT_TRUE(m_world.openScene(path).has_value());
        }
        Meow2::Result<std::unique_ptr<Meow2::Game::GameRun>> run =
            Meow2::Game::GameRun::start({.session = {.world = m_world,
                                                     .jobs = m_jobs,
                                                     .log = m_log,
                                                     .physics = &m_physics,
                                                     .physics2D = &m_physics2D,
                                                     .dotnet = &m_dotnet,
                                                     .audio = m_audio.get(),
                                                     .sounds = m_sounds.get(),
                                                     .projectLanguage = language,
                                                     .reloadScripts = false},
                                         .saves = &m_saves,
                                         .project = "game",
                                         .startScene = path,
                                         .startText = std::move(text),
                                         .loadingScene = m_loadingScene,
                                         .sessionChanged = [this](Meow2::Game::GameSession* session)
                                         {
                                             m_sessions.push_back(session != nullptr);
                                         }});
        EXPECT_TRUE(run.has_value());
        return run ? std::move(*run) : nullptr;
    }

    /// @brief Runs one frame.
    void frame(Meow2::Game::GameRun& run)
    {
        run.fixedUpdate(c_step);
        run.update(c_step);
        m_world.update(nullptr);
    }

    /// @brief Runs frames until the scene has changed this many times in all. Loading threads take as long as they
    /// take.
    void playUntil(Meow2::Game::GameRun& run, std::size_t sceneChanges)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        while (run.sceneChanges() < sceneChanges && std::chrono::steady_clock::now() < deadline)
        {
            frame(run);
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        EXPECT_EQ(run.sceneChanges(), sceneChanges);
    }

    /// @brief The names of the scene's entities, joined; not the camera every new scene has.
    std::string names()
    {
        std::string text;
        for (const auto [entity, name] : m_world.scene().registry().view<Meow2::Scene::NameComponent>().each())
        {
            if (name.name != "Main camera")
            {
                text += (text.empty() ? "" : ", ") + name.name;
            }
        }
        return text;
    }

    static void expectNoErrors(const Meow2::Game::GameRun& run)
    {
        ASSERT_NE(run.session(), nullptr);
        for (const std::string& error : run.session()->scriptErrors())
        {
            ADD_FAILURE() << error;
        }
        EXPECT_EQ(run.session()->stoppedScripts(), 0U);
    }

    static constexpr float c_step = 1.0F / 60.0F;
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
    Meow2::Scripting::DotNetLibrary m_dotnet{m_log, Meow2::Scripting::DotNetLibrary::defaultFolder(), {}};
    Meow2::Game::GameWorld m_world{
        {.ids = m_ids, .jobs = m_jobs, .components = m_components, .assets = m_assets, .log = m_log, .uiFont = {}}};
    Meow2::Scripting::SaveFiles m_saves{m_files, m_root / "Saves"};
    std::unique_ptr<Meow2::Audio::AudioSystem> m_audio; ///< Null unless a test makes one, as is the next.
    std::unique_ptr<Meow2::Audio::SoundBank> m_sounds;
    std::string m_loadingScene;   ///< The project's.
    std::vector<bool> m_sessions; ///< What sessionChanged was told: a scene started (true) or is going (false).
};

#define MEOW2_NEEDS_LUA()                                                                                              \
    if (!Meow2::Scripting::scriptLanguageAvailable(ScriptLanguage::Lua))                                               \
    {                                                                                                                  \
        GTEST_SKIP() << "built without Lua";                                                                           \
    }                                                                                                                  \
    static_assert(true)

// #347 T1: a script opens another scene: the frame ends first, onDestroy runs in the old scene, and the new one plays
// with its own time; the last of two asked for in a frame wins.
TEST_F(GameRunTest, ChangesScenes)
{
    MEOW2_NEEDS_LUA();
    const AssetId leaving = addLua("Leaving", "", R"(
        if time.seconds() > 0.05 then
            scene.open("Third")
            scene.open("Scenes/Second.m2scene")
            self.entity:setName("still here")
            game.set("name", self.entity:name())
        end)");
    const AssetId arriving = addLua("Arriving", R"(
        assert(scene.current() == "Scenes/Second.m2scene")
        assert(game.get("destroyed") == "Scenes/First.m2scene", "onDestroy ran before")
        assert(game.get("name") == "still here", "the frame was finished")
        assert(time.seconds() == 0))");
    addScene("First", leaving);
    addScene("Second", arriving);
    addScene("Third", leaving);
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First");
    ASSERT_NE(run, nullptr);
    for (int i = 0; i < 20 && run->sceneChanges() == 0; ++i)
    {
        frame(*run);
    }
    EXPECT_EQ(run->sceneChanges(), 1U);
    EXPECT_EQ(run->scene(), "game/Scenes/Second.m2scene");
    EXPECT_EQ(names(), "Second");
    EXPECT_EQ(m_sessions, (std::vector<bool>{true, false, true}));
    frame(*run);
    expectNoErrors(*run);
    EXPECT_NEAR(run->session()->seconds(), c_step, 1e-4);
    EXPECT_GT(run->seconds(), 0.05 + static_cast<double>(c_step)) << "all scenes together";
    EXPECT_TRUE(m_world.playing());
}

// #347 T1: a scene in a folder of Scenes/ is found by the path after it, or by its whole path.
TEST_F(GameRunTest, FindsScenesInFolders)
{
    MEOW2_NEEDS_LUA();
    fs::create_directories(m_root / "Scenes/Boss");
    addScene("First", addLua("ToBoss", "scene.open(\"Boss/Arena\")"));
    addScene("Boss/Arena", addLua("ToOther", "scene.open(\"Scenes/Boss/Other\")"));
    addScene("Boss/Other", addLua("Staying", ""));
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First");
    ASSERT_NE(run, nullptr);
    frame(*run);
    EXPECT_EQ(run->scene(), "game/Scenes/Boss/Arena.m2scene");
    frame(*run);
    EXPECT_EQ(run->scene(), "game/Scenes/Boss/Other.m2scene");
    expectNoErrors(*run);
}

// #347 T2: values of every kind but entities are kept between scenes; nil removes one, a default answers for a missing
// one, clear forgets all.
TEST_F(GameRunTest, KeepsValues)
{
    MEOW2_NEEDS_LUA();
    const AssetId giving = addLua("Giving", R"(
        game.set("score", 12)
        game.set("ship", { name = "Vanguard", weapons = { { id = "laser", level = 2 }, { id = "missile", level = 1 } } })
        game.set("gone", true)
        game.set("gone", nil)
        assert(game.get("gone") == nil)
        assert(game.get("lives", 3) == 3)
        assert(not pcall(game.set, "me", self.entity))
        assert(not pcall(game.set, "me", { deep = { self.entity } }))
        assert(not pcall(game.set, "me", { list = { { who = self.entity } } }))
        local loop = {}
        loop.self = loop
        assert(not pcall(game.set, "loop", loop), "a table that holds itself")
        scene.open("Second"))");
    const AssetId taking = addLua("Taking", R"(
        assert(game.get("score") == 12 and math.type(game.get("score")) == "integer")
        local ship = game.get("ship")
        assert(ship.name == "Vanguard" and #ship.weapons == 2)
        assert(ship.weapons[1].id == "laser" and ship.weapons[2].level == 1)
        assert(game.get("me") == nil)
        game.clear()
        assert(game.get("score") == nil))");
    addScene("First", giving);
    addScene("Second", taking);
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First");
    ASSERT_NE(run, nullptr);
    frame(*run);
    frame(*run);
    EXPECT_EQ(names(), "Second");
    expectNoErrors(*run);
}

// #347 T3: a scene that isn't there is an error where the script asks; one that can't be read leaves the playing one.
TEST_F(GameRunTest, RefusesBadScenes)
{
    MEOW2_NEEDS_LUA();
    const AssetId asking = addLua("Asking", R"(
        local ok, message = pcall(scene.open, "Nowhere")
        assert(not ok and string.find(message, "Nowhere"))
        assert(not pcall(scene.open, ""))
        assert(not pcall(scene.open, "../First"))
        assert(not pcall(scene.open, "Damaged", { loading = "Nowhere" }))
        assert(not pcall(scene.open, "Damaged", { lodaing = "First" }))
        self.asked = 0)",
                                  R"(
        self.asked = self.asked + 1
        if self.asked == 1 then scene.open("Damaged") end
        if self.asked == 2 then scene.open("Damaged", { loading = "First" }) end)");
    addScene("First", asking);
    write(m_root / "Scenes/Damaged.m2scene", "not a scene [");
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First");
    ASSERT_NE(run, nullptr);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    int frames = 0;
    for (; (frames < 4 || run->loadingProgress() < 1.0) && std::chrono::steady_clock::now() < deadline; ++frames)
    {
        frame(*run);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    EXPECT_EQ(run->sceneChanges(), 0U);
    EXPECT_FALSE(run->ended());
    EXPECT_EQ(names(), "First");
    expectNoErrors(*run);
}

// #347 T4: with a loading scene, that one plays while the next one's models are read, then the next one is there with
// its models.
TEST_F(GameRunTest, ShowsALoadingScreen)
{
    MEOW2_NEEDS_LUA();
    write(m_root / "Assets/Bar.gltf", Meow2::Assets::Testing::skinnedBarGltf());
    const std::string open = "scene.open(\"Level\", { loading = \"Loading\" })";
    const AssetId leaving = addLua("Leaving", open, open);
    const AssetId waiting = addLua("Waiting", R"(
        assert(scene.current() == "Scenes/Loading.m2scene")
        game.set("waited", true))",
                                   R"(
        local done = scene.loadingProgress()
        assert(done >= (self.done or 0) and done <= 1, "only upwards")
        self.done = done)");
    const AssetId arriving = addLua("Arriving", "assert(game.get(\"waited\")) assert(scene.loadingProgress() == 1)");
    addScene("First", leaving);
    addScene("Loading", waiting);
    fill("Level", arriving);
    ASSERT_TRUE(m_world.importModel("game/Assets/Bar.gltf", nullptr).has_value());
    saveAs("Level");
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First");
    ASSERT_NE(run, nullptr);
    frame(*run);
    EXPECT_EQ(names(), "First") << "plays on until the loading scene is ready, whatever the script asks again";
    playUntil(*run, 1);
    EXPECT_EQ(run->scene(), "game/Scenes/Loading.m2scene");
    EXPECT_EQ(names(), "Loading");
    expectNoErrors(*run);
    playUntil(*run, 2);
    EXPECT_EQ(run->scene(), "game/Scenes/Level.m2scene");
    EXPECT_EQ(run->loadingProgress(), 1.0);
    frame(*run);
    expectNoErrors(*run);
    std::size_t meshes = 0;
    for (const auto [entity, mesh] : m_world.scene().registry().view<Meow2::Renderer::MeshRenderer>().each())
    {
        EXPECT_FALSE(m_world.meshName(mesh.mesh).empty()) << "its model was read";
        ++meshes;
    }
    EXPECT_GT(meshes, 0U);
}

// #381 T5: music plays on through a loading screen and plain changes of scene, from a script or an AudioSource, as one
// voice that never starts again; what else was playing stops, and the music ends with the game.
TEST_F(GameRunTest, MusicPlaysAcrossScenes)
{
    MEOW2_NEEDS_LUA();
    Meow2::Result<std::unique_ptr<Meow2::Audio::AudioSystem>> audio =
        Meow2::Audio::AudioSystem::create(m_log, {.output = Meow2::Audio::AudioOutput::Manual});
    if (!audio)
    {
        GTEST_SKIP() << "this build has no sound";
    }
    m_audio = std::move(*audio);
    m_sounds = std::make_unique<Meow2::Audio::SoundBank>(*m_audio, m_assets, m_log);
    // One second of silence as 16-bit mono: what matters is how far the voice has got.
    const std::uint32_t c_rate = 48000;
    const auto little = [](std::uint32_t value, std::size_t bytes)
    {
        std::string text;
        for (std::size_t i = 0; i < bytes; ++i)
        {
            text += static_cast<char>((value >> (8U * i)) & 0xFFU);
        }
        return text;
    };
    const std::string wav = "RIFF" + little(36 + c_rate * 2, 4) + "WAVEfmt " + little(16, 4) + little(1, 2) +
                            little(1, 2) + little(c_rate, 4) + little(c_rate * 2, 4) + little(2, 2) + little(16, 2) +
                            "data" + little(c_rate * 2, 4) + std::string(std::size_t{c_rate} * 2, '\0');
    write(m_root / "Assets/Theme.wav", wav);
    const Meow2::Result<AssetId> theme = m_assets.importSource("game/Assets/Theme.wav");
    ASSERT_TRUE(theme.has_value());
    const std::string id = theme->uuid().toString();

    addScene("Menu", addLua("Menu", std::format("audio.playMusic(\"{0}\") audio.play(\"{0}\", {{ loop = true }})\n"
                                                "scene.open(\"Level\", {{ loading = \"Loading\" }})",
                                                id)));
    addScene("Loading", addLua("Loading", std::format("assert(audio.music() == \"{}\")", id)));
    const AssetId level = addLua("Level", "", "scene.open(\"End\")");
    const entt::entity speaker = fill("Level", level);
    m_world.scene().registry().emplace<Meow2::Audio::AudioSource>(
        speaker, Meow2::Audio::AudioSource{
                     .sound = *theme, .bus = Meow2::Audio::SourceBus::Music, .loop = true, .keepPlaying = true});
    saveAs("Level");
    addScene("End", addLua("End", std::format("assert(audio.playMusic(\"{}\") > 0)", id)));

    std::unique_ptr<Meow2::Game::GameRun> run = start("Menu");
    ASSERT_NE(run, nullptr);
    const std::vector<Meow2::Audio::VoiceInfo> before = m_audio->voices();
    ASSERT_EQ(before.size(), 2U);
    std::vector<float> mixed(std::size_t{c_rate} / 10 * m_audio->stats().channels);
    std::size_t frames = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    while (run->sceneChanges() < 3 && std::chrono::steady_clock::now() < deadline)
    {
        frame(*run);
        expectNoErrors(*run);
        if (frames < 8) // 0.8 seconds at most: it must not wrap around
        {
            m_audio->readFrames(mixed);
            ++frames;
        }
    }
    EXPECT_EQ(run->scene(), "game/Scenes/End.m2scene");
    const std::vector<Meow2::Audio::VoiceInfo> after = m_audio->voices();
    ASSERT_EQ(after.size(), 1U) << "the other sound stopped with its scene";
    EXPECT_EQ(after.front().id, before.front().id);
    EXPECT_NEAR(after.front().seconds, 0.1 * static_cast<double>(frames), 0.02) << "never started again";
    run.reset();
    EXPECT_EQ(m_audio->stats().voices, 0U);
}

// #347 T5: ending the game while a scene loads, or asking for another one, drops the loading.
// A project's own loading scene shows for every scene.open that names none; false leaves it out.
TEST_F(GameRunTest, ProjectLoadingScreen)
{
    MEOW2_NEEDS_LUA();
    addScene("First", addLua("Leaving", "scene.open(\"Second\")"));
    addScene("Waiting", addLua("Waits", "game.set(\"waited\", (game.get(\"waited\") or 0) + 1)"));
    addScene("Second", addLua("Passing", "scene.open(\"Third\", { loading = false })"));
    addScene("Third", addLua("Arriving", "assert(game.get(\"waited\") == 1)\nassert(not pcall(scene.open, \"First\", "
                                         "{ loading = true }))\nscene.open(\"Waiting\")"));
    m_loadingScene = "Scenes/Waiting.m2scene";
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First");
    ASSERT_NE(run, nullptr);
    playUntil(*run, 1);
    EXPECT_EQ(names(), "Waiting");
    playUntil(*run, 2);
    EXPECT_EQ(names(), "Second");
    frame(*run);
    EXPECT_EQ(names(), "Third") << "without a loading scene the change is at the end of the same frame";
    expectNoErrors(*run);
    frame(*run);
    EXPECT_EQ(names(), "Waiting") << "the loading scene itself needs none";
    EXPECT_EQ(run->sceneChanges(), 4U);

    // One that's gone isn't the script's mistake: scenes change without it.
    m_loadingScene = "Scenes/Gone.m2scene";
    const std::unique_ptr<Meow2::Game::GameRun> without = start("First");
    ASSERT_NE(without, nullptr);
    frame(*without);
    EXPECT_EQ(names(), "Second");
}

// A loading scene that can't be shown: the old scene plays on until the next one is ready.
TEST_F(GameRunTest, DamagedLoadingScreen)
{
    MEOW2_NEEDS_LUA();
    addScene("First", addLua("Leaving", "scene.open(\"Second\", { loading = \"Damaged\" })"));
    addScene("Second", addLua("Arriving", ""));
    write(m_root / "Scenes/Damaged.m2scene", "not a scene [");
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First");
    ASSERT_NE(run, nullptr);
    frame(*run);
    EXPECT_EQ(names(), "First");
    playUntil(*run, 1);
    EXPECT_EQ(names(), "Second");
}

// Another scene asked for while one loads: the last one is shown, the first never plays.
TEST_F(GameRunTest, AnotherSceneReplacesOne)
{
    MEOW2_NEEDS_LUA();
    addScene("First", addLua("Leaving", "scene.open(\"Second\", { loading = \"Waiting\" })"));
    addScene("Waiting", addLua("Waits", "self.asked = false", R"(
        if not self.asked then self.asked = true scene.open("Third") end)"));
    addScene("Second", addLua("Wrong", "game.set(\"second\", true)"));
    addScene("Third", addLua("Arriving", "assert(not game.get(\"second\"), \"nobody wants this one any more\")"));
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First");
    ASSERT_NE(run, nullptr);
    playUntil(*run, 2);
    EXPECT_EQ(names(), "Third");
    frame(*run);
    expectNoErrors(*run);
}

// scene.holdLoading keeps the loading scene until it says so, with the next one ready.
TEST_F(GameRunTest, HoldsTheFinishedScene)
{
    MEOW2_NEEDS_LUA();
    addScene("First", addLua("Leaving", "scene.holdLoading(true) scene.open(\"Second\", { loading = \"Waiting\" })"));
    addScene("Waiting", addLua("Waits", "scene.holdLoading(true) self.ready = 0", R"(
        if scene.loadingProgress() == 1 then self.ready = self.ready + 1 end
        game.set("ready", self.ready)
        if self.ready == 20 then scene.holdLoading(false) end)"));
    addScene("Second", addLua("Arriving", "assert(game.get(\"ready\") == 20)"));
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First");
    ASSERT_NE(run, nullptr);
    playUntil(*run, 1);
    EXPECT_EQ(names(), "Waiting") << "only the scene that loads is held, and by the scene that plays";
    playUntil(*run, 2);
    EXPECT_EQ(names(), "Second");
    frame(*run);
    expectNoErrors(*run);
}

// C# has the same functions.
TEST_F(GameRunTest, LoadingFromCSharp)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(ScriptLanguage::CSharp))
    {
        GTEST_SKIP() << "built without .NET";
    }
    addScene("First", addScript("Leaving", R"(
using Meow2;
public class Leaving : Script
{
    public void OnStart() { Scene.Open("Second", new Record { { "loading", false } }); }
}
)",
                                "cs"));
    addScene("Second", addScript("Passing", R"(
using Meow2;
public class Passing : Script
{
    public void OnStart() { Scene.Open("Third"); }
}
)",
                                 "cs"));
    addScene("Waiting", addScript("Waits", R"(
using Meow2;
public class Waits : Script
{
    public void OnStart() { Scene.HoldLoading(true); }
    public void OnUpdate(float dt)
    {
        if (Scene.LoadingProgress() == 1.0) { Scene.HoldLoading(false); }
    }
}
)",
                                  "cs"));
    addScene("Third", addScript("Arriving", "using Meow2;\npublic class Arriving : Script\n{\n}\n", "cs"));
    m_loadingScene = "Waiting";
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First", {}, ScriptLanguage::CSharp);
    ASSERT_NE(run, nullptr);
    frame(*run);
    EXPECT_EQ(names(), "Second");
    playUntil(*run, 2);
    EXPECT_EQ(names(), "Waiting");
    playUntil(*run, 3);
    EXPECT_EQ(names(), "Third");
    expectNoErrors(*run);
}

TEST_F(GameRunTest, EndsWhileLoading)
{
    MEOW2_NEEDS_LUA();
    write(m_root / "Assets/Bar.gltf", Meow2::Assets::Testing::skinnedBarGltf());
    const AssetId leaving = addLua("Leaving", "scene.open(\"Level\", { loading = \"Loading\" })");
    const AssetId changing = addLua("Changing", "if game.get(\"other\") then scene.open(\"Other\") end");
    addScene("First", leaving);
    addScene("Loading", changing);
    addScene("Other", changing);
    fill("Level", changing);
    ASSERT_TRUE(m_world.importModel("game/Assets/Bar.gltf", nullptr).has_value());
    saveAs("Level");
    std::unique_ptr<Meow2::Game::GameRun> run = start("First");
    ASSERT_NE(run, nullptr);
    frame(*run);
    run.reset(); // waits for the thread that reads the file
    EXPECT_FALSE(m_world.playing());
    run = start("First");
    ASSERT_NE(run, nullptr);
    playUntil(*run, 1);
    EXPECT_EQ(names(), "Loading");
    frame(*run);
    run.reset(); // waits for the thread that reads the models
    EXPECT_FALSE(m_world.playing());

    addScene("First", addLua("Leaving2", "game.set(\"other\", true) scene.open(\"Level\", { loading = \"Loading\" })"));
    run = start("First");
    ASSERT_NE(run, nullptr);
    playUntil(*run, 2);
    // The scene that finished loading may come first only if the loading scene hadn't asked yet; it asks in its first
    // onStart, so Level is never shown.
    EXPECT_EQ(run->scene(), "game/Scenes/Other.m2scene");
    EXPECT_EQ(run->sceneChanges(), 2U);
    EXPECT_EQ(run->loadingProgress(), 1.0);
}

// #347 T6: starting the start scene again uses its unsaved edits, and quitting only says so.
TEST_F(GameRunTest, RestartsTheUnsavedScene)
{
    MEOW2_NEEDS_LUA();
    const AssetId script = addLua("Again", R"(
        if game.get("round", 1) == 1 then
            game.set("round", 2)
            self.entity:setName("changed while playing")
            scene.open(scene.current())
        else
            game.quit()
        end)");
    addScene("First", script);
    fill("Edited", script);
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First", m_world.snapshot().value());
    ASSERT_NE(run, nullptr);
    frame(*run);
    EXPECT_EQ(run->sceneChanges(), 1U);
    EXPECT_EQ(names(), "Edited");
    EXPECT_TRUE(run->ended()) << "the second round's onStart runs as soon as it's shown";
    expectNoErrors(*run);
}

// #347 T11: a Lua script writes, reads, lists and deletes saves.
TEST_F(GameRunTest, SavesFromLua)
{
    MEOW2_NEEDS_LUA();
    addScene("First", addLua("Saving", R"(
        assert(save.read("slot") == nil and save.version("slot") == 0 and not save.exists("slot"))
        save.write("slot", { x = 3 })
        assert(save.read("slot").x == 3, "single-letter names stay names")
        save.write("slot", { level = 4, health = 0.5, name = "A\0B", done = { "one", "two" }, at = { 1, 2, 3 },
                             items = { { id = "laser" }, { id = "shield", count = 2 } }, nothing = {} }, 7)
        local saved = save.read("slot")
        assert(saved.level == 4 and saved.health == 0.5 and saved.name == "A\0B")
        assert(saved.done[2] == "two" and saved.at[3] == 3 and saved.items[2].count == 2 and #saved.nothing == 0)
        assert(save.version("slot") == 7 and save.exists("slot"))
        assert(#save.list() == 1 and save.list()[1] == "slot")
        assert(not pcall(save.write, "../slot", {}))
        assert(not pcall(save.write, "slot", { who = self.entity }))
        assert(not pcall(save.write, "slot", { 1, 2, name = "both" }))
        assert(save.delete("slot") and not save.delete("slot")))"));
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First");
    ASSERT_NE(run, nullptr);
    frame(*run);
    expectNoErrors(*run);
}

// #347 T11: the same from C#, with changing scenes and kept values.
TEST_F(GameRunTest, SavesFromCSharp)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(ScriptLanguage::CSharp))
    {
        GTEST_SKIP() << "built without .NET";
    }
    addScene("First", addScript("Saving", R"(
using Meow2;
public class Saving : Script
{
    private static void Check(bool ok, string what)
    {
        if (!ok) { throw new System.InvalidOperationException(what); }
    }
    public void OnStart()
    {
        if (Game.Get("round") != null)
        {
            Record[] kept = ((Record)Game.Get("round")!).GetRecords("weapons");
            Check(kept.Length == 2 && kept[1].GetString("id") == "missile", "kept");
            Check(Scene.Current() == "Scenes/First.m2scene", "current");
            Entity.SetName("second round");
            return;
        }
        Check(Save.Read("slot") == null && Save.Version("slot") == 0, "nothing yet");
        var laser = new Record { { "id", "laser" }, { "on", true } };
        var missile = new Record { { "id", "missile" } };
        var values = new Record { { "level", 4 }, { "names", new[] { "a", "b" } }, { "best", laser },
                                  { "weapons", new[] { laser, missile } } };
        Save.Write("slot", values, 2);
        Record saved = Save.Read("slot")!;
        Check(saved.GetNumber("level") == 4 && saved.GetStrings("names")[1] == "b", "values");
        Check(saved.GetRecord("best")!.GetBool("on") && saved.GetRecords("weapons").Length == 2, "records");
        Check(Save.Version("slot") == 2 && Save.List().Length == 1, "list");
        Check(Save.Delete("slot") && !Save.Exists("slot"), "delete");
        bool refused = false;
        try { Save.Write("a/b", values); } catch (ScriptException) { refused = true; }
        Check(refused, "a bad name");
        var loop = new Record();
        loop.Add("self", loop);
        refused = false;
        try { Game.Set("loop", loop); } catch (ScriptException) { refused = true; }
        Check(refused, "a record that holds itself");
        Game.Set("round", new Record { { "weapons", new[] { laser, missile } } });
        Scene.Open("First");
    }
}
)",
                                "cs"));
    const std::unique_ptr<Meow2::Game::GameRun> run = start("First", {}, ScriptLanguage::CSharp);
    ASSERT_NE(run, nullptr);
    frame(*run);
    expectNoErrors(*run);
    EXPECT_EQ(run->sceneChanges(), 1U);
    frame(*run);
    expectNoErrors(*run);
    EXPECT_EQ(names(), "second round");
}
} // namespace
