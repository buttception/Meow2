/// @file
/// @brief Tests for the Packaging module: the project file, the package manifest, and packing a project into a game
///        package.

#include <Meow2/Assets/Shader/ComputeProgram.h>
#include <Meow2/Assets/Shader/ShaderCooker.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Core/Version.h>
#include <Meow2/Graphics/Shader/ShaderCompiler.h>
#include <Meow2/Packaging/GamePackage.h>
#include <Meow2/Packaging/GamePackager.h>
#include <Meow2/Packaging/ProjectFile.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Platform/FileSystem/Package.h>
#include <Meow2/Platform/FileSystem/PackageWriter.h>
#include <Meow2/Scripting/DotNetLibrary.h>

#include <gtest/gtest.h>

#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using Meow2::ErrorCode;
using Meow2::FileSystem::Package;
using Meow2::FileSystem::PackageCompression;
using Meow2::Packaging::GamePackageDesc;
using Meow2::Packaging::ProjectFile;
using Meow2::Scripting::ScriptLanguage;

/// @brief Writes a file, making its folders.
void writeNative(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream stream{path, std::ios::binary};
    stream << text;
}

/// @brief A small project on disk, mounted as `proj`, with fake cooked shaders mounted as `cooked`.
class GamePackagerTest : public ::testing::Test
{
protected:
    GamePackagerTest()
        : m_root(makeRoot())
    {
        writeProject({.name = "Cat Game", .scriptLanguage = ScriptLanguage::Lua, .startScene = "Scenes/Main.m2scene"});
        writeNative(m_root / "proj/Scenes/Main.m2scene", std::string(4000, 's'));
        writeNative(m_root / "proj/Assets/Scripts/Player.lua", "return {}");
        writeNative(m_root / "proj/Assets/Sprites/cat.png", "\x89PNG not really");
        writeNative(m_root / "proj/Assets/Sprites/cat.png.meta", "id = \"x\"\n");
        writeNative(m_root / "proj/Assets/Prefabs/Crate.m2prefab", "a prefab");
        writeNative(m_root / "proj/Assets/.DS_Store", "hidden");
        writeNative(m_root / "proj/Assets/half.m2scene.tmp", "an interrupted save");
        writeNative(m_root / "proj/Previews/thumb.png", "preview");
        writeNative(m_root / "proj/Builds/old.m2pak", "an old build");
        writeNative(m_root / "cooked/Pbr.m2shader", std::string(2000, 'c'));
    }

    void SetUp() override
    {
        ASSERT_TRUE(m_files.mountDirectory("proj", m_root / "proj").has_value());
        ASSERT_TRUE(m_files.mountDirectory("cooked", m_root / "cooked").has_value());
    }

    void writeProject(const ProjectFile& project)
    {
        writeNative(m_root / "proj/Cat.m2project", Meow2::Packaging::writeProjectFile(project));
    }

    GamePackageDesc desc() const
    {
        return {.projectFolder = "proj",
                .projectFile = "Cat.m2project",
                .cookedFolder = "cooked",
                .output = m_root / "out/Cat.m2pak",
                .compressionLevel = 3};
    }

    fs::path m_root;
    Meow2::Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Meow2::Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Meow2::Jobs::JobSystem m_jobs{{.threadCount = 4}, m_log};
    Meow2::FileSystem::FileSystem m_files{m_log};

private:
    static fs::path makeRoot()
    {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        const fs::path root =
            fs::temp_directory_path() / std::format("meow2-pack-{}-{}", Meow2::c_configName, info->name());
        std::error_code ignored;
        fs::remove_all(root, ignored);
        fs::create_directories(root);
        return root;
    }
};
} // namespace

// T6: the project file keeps its name, language and start scene; old files (no language) still read; bad ones don't.
TEST(ProjectFile, ReadsAndWrites)
{
    const ProjectFile full{.name = "Cat \"Game\"",
                           .scriptLanguage = ScriptLanguage::CSharp,
                           .startScene = "Scenes/A.m2scene",
                           .loadingScene = "Scenes/B.m2scene"};
    EXPECT_EQ(Meow2::Packaging::parseProjectFile(Meow2::Packaging::writeProjectFile(full)).value(), full);

    // A project made before the language existed (what the editor wrote up to 0.13).
    const Meow2::Result<ProjectFile> old =
        Meow2::Packaging::parseProjectFile("format = \"meow2-project\"\nversion = 1\nname = \"Old\"\n");
    ASSERT_TRUE(old.has_value());
    EXPECT_EQ(old->name, "Old");
    EXPECT_FALSE(old->scriptLanguage.has_value());
    EXPECT_TRUE(old->startScene.empty());
    EXPECT_TRUE(old->loadingScene.empty());
    EXPECT_EQ(Meow2::Packaging::writeProjectFile(*old).find("scriptLanguage"), std::string::npos);

    for (const char* bad :
         {"not toml [", "format = \"other\"\nversion = 1\n", "format = \"meow2-project\"\nversion = 4\n",
          "format = \"meow2-project\"\nversion = 1\nscriptLanguage = \"python\"\n",
          "format = \"meow2-project\"\nversion = 1\nstartScene = \"../outside.m2scene\"\n",
          "format = \"meow2-project\"\nversion = 1\nloadingScene = \"../outside.m2scene\"\n"})
    {
        EXPECT_EQ(Meow2::Packaging::parseProjectFile(bad).error().code, ErrorCode::ParseError) << bad;
    }
    EXPECT_NE(Meow2::Packaging::parseProjectFile("format = \"meow2-project\"\nversion = 4\n")
                  .error()
                  .message.find("newer engine"),
              std::string::npos);
}

// #345 T8: input actions are kept, make the file version 2, and are refused with a reason when they're wrong.
TEST(ProjectFile, ActionsRoundTrip)
{
    ProjectFile project{.name = "Cat", .actions = Meow2::Input::commonActions()};
    project.actions[0].deadZone = 0.0F;
    project.actions[1].controls.clear();
    const std::string text = Meow2::Packaging::writeProjectFile(project);
    EXPECT_NE(text.find("version = 2"), std::string::npos);
    EXPECT_NE(text.find("controls = [\"MouseLeft\", \"PadRightTrigger\"]"), std::string::npos) << text;
    const Meow2::Result<ProjectFile> read = Meow2::Packaging::parseProjectFile(text);
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_EQ(*read, project);
    project.actions.clear();
    EXPECT_NE(Meow2::Packaging::writeProjectFile(project).find("version = 1"), std::string::npos)
        << "older engines still read a project without actions";

    const std::string head = "format = \"meow2-project\"\nversion = 2\nname = \"Cat\"\n";
    for (const auto& [bad, why] : std::vector<std::pair<std::string, std::string>>{
             {"actions = [1]", "isn't a table"},
             {"[[actions]]\nname = \"Fire\"\ncontrols = [\"Nope\"]", "Nope"},
             {"[[actions]]\nname = \"Fire\"\ncontrols = [3]", "Fire"},
             {"[[actions]]\nname = \"Fire\"\ndeadZone = 2.0", "dead zone"},
             {"[[actions]]\nname = \"W\"", "another"},
             {"[[actions]]\nname = \"Fire\"\n[[actions]]\nname = \"fire\"", "two actions"}})
    {
        const Meow2::Result<ProjectFile> refused = Meow2::Packaging::parseProjectFile(head + bad);
        ASSERT_FALSE(refused) << bad;
        EXPECT_NE(refused.error().message.find(why), std::string::npos) << refused.error().message;
    }
}

// #362 T5: collision layers are kept, make the file version 3, and are refused with a reason when they're wrong.
TEST(ProjectFile, CollisionLayers)
{
    ProjectFile project{.name = "Cat",
                        .collisionLayers = {{.name = "Ships", .ignores = {}},
                                            {.name = "My \"shots\"", .ignores = {"Ships", "Default"}}}};
    const std::string text = Meow2::Packaging::writeProjectFile(project);
    EXPECT_NE(text.find("version = 3"), std::string::npos) << text;
    const Meow2::Result<ProjectFile> read = Meow2::Packaging::parseProjectFile(text);
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_EQ(*read, project);
    const std::string head = "format = \"meow2-project\"\nversion = 3\nname = \"Cat\"\n";
    for (const auto& [bad, why] : std::vector<std::pair<std::string, std::string>>{
             {"collisionLayers = [1]", "isn't a table"},
             {"[[collisionLayers]]\nignores = []", "needs a name"},
             {"[[collisionLayers]]\nname = \"Ships\"\nignores = [\"Nope\"]", "Nope"}})
    {
        const Meow2::Result<ProjectFile> refused = Meow2::Packaging::parseProjectFile(head + bad);
        ASSERT_FALSE(refused) << bad;
        EXPECT_NE(refused.error().message.find(why), std::string::npos) << refused.error().message;
    }
}

// #298 T3: the game's version, publisher and ID are kept, and bad ones refused.
TEST(ProjectFile, KeepsGameDetails)
{
    Meow2::UuidGenerator ids;
    const ProjectFile full{.name = "Cat",
                           .gameVersion = "1.20.300",
                           .publisher = "Cats \"R\" Us",
                           .gameId = ids.next<Meow2::IdKind::Game>()};
    EXPECT_EQ(Meow2::Packaging::parseProjectFile(Meow2::Packaging::writeProjectFile(full)).value(), full);
    const std::string head = "format = \"meow2-project\"\nversion = 1\n";
    const std::string otherKind = std::format("gameId = \"{}\"\n", ids.next(Meow2::IdKind::Asset));
    for (const std::string& bad : {std::string{"gameVersion = \"1.2\"\n"}, std::string{"publisher = \"a\\nb\"\n"},
                                   std::string{"gameId = \"cat\"\n"}, otherKind})
    {
        EXPECT_EQ(Meow2::Packaging::parseProjectFile(head + bad).error().code, ErrorCode::ParseError) << bad;
    }
}

// T7: a project packs into one package with a manifest, its Assets/, Scenes/ and project file and the cooked shaders,
//     skipping what isn't the game; files read back through a package mount.
TEST_F(GamePackagerTest, PacksAProject)
{
    const Meow2::Result<Meow2::Packaging::GamePackageReport> report =
        Meow2::Packaging::packGame(m_files, desc(), &m_jobs, m_log);
    ASSERT_TRUE(report.has_value()) << std::format("{}", report.error());
    EXPECT_EQ(report->files, 8U); // manifest, project file, scene, script, png, meta, prefab, shader
    EXPECT_GE(report->compressedFiles, 2U);
    EXPECT_LT(report->storedSize, report->size);
    EXPECT_FALSE(fs::exists(m_root / "out/Cat.m2pak.tmp"));

    const std::shared_ptr<const Package> package = Package::open(m_root / "out/Cat.m2pak").value();
    EXPECT_NE(package->find("project/Cat.m2project"), nullptr);
    EXPECT_NE(package->find("project/Scenes/Main.m2scene"), nullptr);
    EXPECT_NE(package->find("project/Assets/Scripts/Player.lua"), nullptr);
    EXPECT_NE(package->find("project/Assets/Sprites/cat.png.meta"), nullptr);
    EXPECT_NE(package->find("project/Assets/Prefabs/Crate.m2prefab"), nullptr) << "scripts spawn it by ID";
    EXPECT_NE(package->find("cooked/Pbr.m2shader"), nullptr);
    EXPECT_EQ(package->find("project/Assets/.DS_Store"), nullptr);
    EXPECT_EQ(package->find("project/Assets/half.m2scene.tmp"), nullptr);
    EXPECT_FALSE(package->isFolder("project/Previews"));
    EXPECT_FALSE(package->isFolder("project/Builds"));
    EXPECT_EQ(package->find("project/Assets/Sprites/cat.png")->compression, PackageCompression::None);
    EXPECT_EQ(package->find("project/Scenes/Main.m2scene")->compression, PackageCompression::Zstd);

    const Meow2::Packaging::PackageManifest manifest =
        Meow2::Packaging::parsePackageManifest(
            std::string{reinterpret_cast<const char*>(package->read("package.toml").value().data()),
                        package->find("package.toml")->size})
            .value();
    EXPECT_EQ(manifest.name, "Cat Game");
    EXPECT_EQ(manifest.engineVersion, Meow2::c_versionString);
    EXPECT_EQ(manifest.scriptLanguage, ScriptLanguage::Lua);
    EXPECT_EQ(manifest.startScene, "Scenes/Main.m2scene");
    EXPECT_EQ(manifest.projectFile, "Cat.m2project");

    // What a player does: mount the package's project folder and read the start scene.
    ASSERT_TRUE(m_files.mountPackage("game", package, "project").has_value());
    EXPECT_EQ(m_files.readText("game/" + manifest.startScene).value(), std::string(4000, 's'));

    // Packing again (on one thread this time) replaces the package.
    ASSERT_TRUE(Meow2::Packaging::packGame(m_files, desc(), nullptr, m_log).has_value());
}

// T8: nothing is packed from a project without a language or a start scene, or with scripts in the other language.
TEST_F(GamePackagerTest, RefusesIncompleteProjects)
{
    const auto pack = [this]
    {
        return Meow2::Packaging::packGame(m_files, desc(), &m_jobs, m_log);
    };

    writeProject({.name = "Cat Game", .startScene = "Scenes/Main.m2scene"});
    EXPECT_EQ(pack().error().code, ErrorCode::InvalidArgument);

    writeProject({.name = "Cat Game", .scriptLanguage = ScriptLanguage::Lua});
    EXPECT_EQ(pack().error().code, ErrorCode::InvalidArgument);

    writeProject({.name = "Cat Game", .scriptLanguage = ScriptLanguage::Lua, .startScene = "Scenes/Gone.m2scene"});
    EXPECT_EQ(pack().error().code, ErrorCode::NotFound);

    writeProject({.name = "Cat Game",
                  .scriptLanguage = ScriptLanguage::Lua,
                  .startScene = "Scenes/Main.m2scene",
                  .loadingScene = "Scenes/Gone.m2scene"});
    EXPECT_EQ(pack().error().code, ErrorCode::NotFound);

    writeProject({.name = "Cat Game", .scriptLanguage = ScriptLanguage::CSharp, .startScene = "Scenes/Main.m2scene"});
    writeNative(m_root / "proj/Assets/Scripts/Enemy.lua", "return {}");
    const auto mixed = pack();
    ASSERT_FALSE(mixed.has_value());
    EXPECT_EQ(mixed.error().code, ErrorCode::InvalidArgument);
    EXPECT_NE(mixed.error().message.find("Assets/Scripts/Player.lua"), std::string::npos) << mixed.error().message;
    EXPECT_NE(mixed.error().message.find("Assets/Scripts/Enemy.lua"), std::string::npos) << mixed.error().message;

    EXPECT_FALSE(fs::exists(m_root / "out/Cat.m2pak"));
}

// #294 T4: a C# project's scripts are compiled when it's packed: an assembly per script (named by its ID) and the API's
//          beside them, the .cs sources left out and their .meta kept; a script that doesn't compile refuses the pack
//          with path and line, and writes nothing; without .NET a C# project can't be packed.
TEST_F(GamePackagerTest, CompilesCSharp)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(ScriptLanguage::CSharp))
    {
        GTEST_SKIP() << "this build has no C# (MEOW2_SCRIPTING_DOTNET)";
    }
    fs::remove(m_root / "proj/Assets/Scripts/Player.lua");
    writeProject({.name = "Cat Game", .scriptLanguage = ScriptLanguage::CSharp, .startScene = "Scenes/Main.m2scene"});
    Meow2::UuidGenerator ids;
    const Meow2::AssetId id = ids.next<Meow2::IdKind::Asset>();
    writeNative(
        m_root / "proj/Assets/Scripts/Mover.cs",
        "public class Mover : Script\n{\n    public void OnUpdate(float dt) { Entity.SetPosition(dt, 0, 0); }\n}\n");
    writeNative(m_root / "proj/Assets/Scripts/Mover.cs.meta", std::format("id = \"{}\"\n", id.uuid()));

    GamePackageDesc packDesc = desc();
    EXPECT_EQ(Meow2::Packaging::packGame(m_files, packDesc, &m_jobs, m_log).error().code, ErrorCode::Unsupported);

    Meow2::Scripting::DotNetLibrary dotnet{m_log, Meow2::Scripting::DotNetLibrary::defaultFolder()};
    packDesc.dotnet = &dotnet;
    const Meow2::Result<Meow2::Packaging::GamePackageReport> report =
        Meow2::Packaging::packGame(m_files, packDesc, &m_jobs, m_log);
    ASSERT_TRUE(report.has_value()) << std::format("{}", report.error());
    EXPECT_EQ(report->compiledScripts, 1U);
    {
        const std::shared_ptr<const Package> package = Package::open(packDesc.output).value();
        EXPECT_EQ(package->find("project/Assets/Scripts/Mover.cs"), nullptr) << "sources stay out";
        EXPECT_NE(package->find("project/Assets/Scripts/Mover.cs.meta"), nullptr);
        EXPECT_NE(package->find(std::format("cooked/scripts/{}.dll", id.uuid())), nullptr);
        EXPECT_NE(package->find("cooked/scripts/Meow2.Api.dll"), nullptr);
    }
    fs::remove(packDesc.output);

    writeNative(m_root / "proj/Assets/Scripts/Broken.cs", "public class Broken : Script\n{\n    int x = ;\n}\n");
    writeNative(m_root / "proj/Assets/Scripts/Broken.cs.meta",
                std::format("id = \"{}\"\n", ids.next<Meow2::IdKind::Asset>().uuid()));
    const auto broken = Meow2::Packaging::packGame(m_files, packDesc, &m_jobs, m_log);
    ASSERT_FALSE(broken.has_value());
    EXPECT_EQ(broken.error().code, ErrorCode::InvalidArgument);
    EXPECT_NE(broken.error().message.find("game/Assets/Scripts/Broken.cs:3"), std::string::npos)
        << broken.error().message;
    EXPECT_FALSE(fs::exists(packDesc.output));
}

namespace
{
/// @brief Whether a package holds a file.
bool holds(const fs::path& package, const std::string& path)
{
    const auto opened = Package::open(package);
    return opened.has_value() && (*opened)->find(path) != nullptr;
}
} // namespace

// #366 T13: a project's compute shaders are compiled into the package, under the name the game looks for them by, and
//           their HLSL stays out; one that doesn't compile, or no compiler, refuses the pack and writes nothing.
TEST_F(GamePackagerTest, ComputeShadersAreCooked)
{
#if MEOW2_SHADER_TOOLS
    const Meow2::AssetId id = Meow2::UuidGenerator{}.next<Meow2::IdKind::Asset>();
    writeNative(m_root / "proj/Assets/Swarm.m2compute",
                "version = 1\nshader = \"Swarm.hlsl\"\n[[buffer]]\nname = \"items\"\nstride = 4\ncount = 64\n"
                "[[step]]\nentry = \"csMain\"\nover = \"items\"\n");
    writeNative(m_root / "proj/Assets/Swarm.m2compute.meta", std::format("id = \"{}\"\n", id.uuid()));
    writeNative(m_root / "proj/Assets/Shared.hlsli", "static const uint c_step = 3;\n");
    const std::string good = "#include \"Shared.hlsli\"\n[numthreads(64, 1, 1)]\n"
                             "void csMain(uint3 thread : SV_DispatchThreadID)\n{\n"
                             "    items.write(thread.x, thread.x * c_step);\n}\n";
    writeNative(m_root / "proj/Assets/Swarm.hlsl", good);
    writeProject({.name = "Cat Game", .scriptLanguage = ScriptLanguage::Lua, .startScene = "Scenes/Main.m2scene"});

    GamePackageDesc packDesc = desc();
    EXPECT_EQ(Meow2::Packaging::packGame(m_files, packDesc, &m_jobs, m_log).error().code, ErrorCode::Unsupported);

    fs::create_directories(m_root / "cache");
    ASSERT_TRUE(m_files.mountDirectory(Meow2::Assets::c_projectCacheMount, m_root / "cache",
                                       Meow2::FileSystem::MountAccess::ReadWrite));
    const Meow2::Result<Meow2::Shader::ShaderCompiler> compiler = Meow2::Shader::ShaderCompiler::create(m_files);
    ASSERT_TRUE(compiler) << compiler.error().message;
    Meow2::Assets::ShaderCooker cooker{m_files, *compiler, m_jobs, m_log};
    packDesc.shaders = &cooker;

    writeNative(m_root / "proj/Assets/Swarm.hlsl", good + "nonsense\n");
    const auto broken = Meow2::Packaging::packGame(m_files, packDesc, &m_jobs, m_log);
    ASSERT_FALSE(broken.has_value());
    EXPECT_NE(broken.error().message.find("Swarm.hlsl"), std::string::npos) << broken.error().message;
    EXPECT_FALSE(fs::exists(packDesc.output));

    writeNative(m_root / "proj/Assets/Swarm.hlsl", good);
    const auto report = Meow2::Packaging::packGame(m_files, packDesc, &m_jobs, m_log);
    ASSERT_TRUE(report) << report.error().message;
    EXPECT_EQ(report->compiledShaders, 1U);
    EXPECT_EQ(report->compiledScripts, 0U);
    EXPECT_TRUE(holds(packDesc.output, std::format("cooked/shaders/{}.m2shader", id.uuid())));
    EXPECT_TRUE(holds(packDesc.output, "project/Assets/Swarm.m2compute"));
    EXPECT_TRUE(holds(packDesc.output, "project/Assets/Swarm.m2compute.meta"));
    EXPECT_FALSE(holds(packDesc.output, "project/Assets/Swarm.hlsl"));
    EXPECT_FALSE(holds(packDesc.output, "project/Assets/Shared.hlsli"));
#else
    GTEST_SKIP() << "this build has no shader compiler (MEOW2_SHADER_TOOLS)";
#endif
}

namespace
{
/// @brief A file's text as bytes, for PackageWriter.
std::vector<std::byte> bytesOf(std::string_view text)
{
    std::vector<std::byte> bytes(text.size());
    std::memcpy(bytes.data(), text.data(), text.size());
    return bytes;
}
} // namespace

/// @brief Opening a game package to run it (openGame): the packer's project, packed once per test.
using GamePackageTest = GamePackagerTest;

// #294 T2: a packed game opens, its project is mounted at game/ and its shaders at cooked/, and the start scene is
// named by its virtual path.
TEST_F(GamePackageTest, OpensAndMounts)
{
    writeProject({.name = "Cat Game",
                  .scriptLanguage = ScriptLanguage::Lua,
                  .startScene = "Scenes/Main.m2scene",
                  .loadingScene = "Scenes/Main.m2scene"});
    ASSERT_TRUE(Meow2::Packaging::packGame(m_files, desc(), &m_jobs, m_log).has_value());
    Meow2::FileSystem::FileSystem player{m_log};
    const Meow2::Result<Meow2::Packaging::OpenedGame> game =
        Meow2::Packaging::openGame(player, m_root / "out/Cat.m2pak", m_log);
    ASSERT_TRUE(game.has_value()) << std::format("{}", game.error());
    EXPECT_EQ(game->manifest.name, "Cat Game");
    EXPECT_EQ(game->manifest.scriptLanguage, ScriptLanguage::Lua);
    EXPECT_EQ(game->startScene, "game/Scenes/Main.m2scene");
    EXPECT_EQ(game->loadingScene, "Scenes/Main.m2scene");
    EXPECT_TRUE(game->compiledScripts.empty()); // Lua: scripts run from their source
    EXPECT_TRUE(game->apiImage.empty());
    EXPECT_EQ(player.readText("game/Scenes/Main.m2scene").value(), std::string(4000, 's'));
    EXPECT_EQ(player.readText("game/Assets/Scripts/Player.lua").value(), "return {}");
    EXPECT_TRUE(player.exists("cooked/Pbr.m2shader"));
    EXPECT_FALSE(player.writeFile("game/Saves/slot.txt", bytesOf("no")).has_value()); // a package is read-only

    // The Player finds the one package beside it, and refuses to guess among several.
    EXPECT_EQ(Meow2::Packaging::findGamePackage(m_root / "out").value(), m_root / "out/Cat.m2pak");
    EXPECT_EQ(Meow2::Packaging::findGamePackage(m_root / "proj").error().code, ErrorCode::NotFound);
    fs::copy_file(m_root / "out/Cat.m2pak", m_root / "out/Dog.m2pak");
    EXPECT_EQ(Meow2::Packaging::findGamePackage(m_root / "out").error().code, ErrorCode::InvalidArgument);
}

// #294 T3: what isn't a runnable game is refused with the reason, and nothing is mounted.
TEST_F(GamePackageTest, RefusesBadPackages)
{
    Meow2::FileSystem::FileSystem player{m_log};
    const auto open = [&](const fs::path& path)
    {
        return Meow2::Packaging::openGame(player, path, m_log);
    };
    const auto writePackage =
        [&](const fs::path& path, std::initializer_list<std::pair<std::string, std::string>> files)
    {
        Meow2::Result<Meow2::FileSystem::PackageWriter> writer = Meow2::FileSystem::PackageWriter::create(path);
        ASSERT_TRUE(writer.has_value());
        for (const auto& [name, text] : files)
        {
            ASSERT_TRUE(writer->add(name, bytesOf(text)).has_value());
        }
        ASSERT_TRUE(writer->finish().has_value());
    };
    const auto manifestOf = [](ScriptLanguage language, std::string startScene)
    {
        return Meow2::Packaging::writePackageManifest({.name = "Bad",
                                                       .engineVersion = Meow2::c_versionString,
                                                       .scriptLanguage = language,
                                                       .startScene = std::move(startScene),
                                                       .projectFile = "Bad.m2project"});
    };

    EXPECT_EQ(open(m_root / "missing.m2pak").error().code, ErrorCode::NotFound);
    writeNative(m_root / "junk.m2pak", "This is not a game package.");
    EXPECT_FALSE(open(m_root / "junk.m2pak").has_value());

    // A package that isn't a game: no manifest.
    writePackage(m_root / "nomanifest.m2pak", {{"project/Bad.m2project", "name = \"Bad\""}});
    const auto noManifest = open(m_root / "nomanifest.m2pak");
    ASSERT_FALSE(noManifest.has_value());
    EXPECT_EQ(noManifest.error().code, ErrorCode::NotFound);
    EXPECT_NE(noManifest.error().message.find("package.toml"), std::string::npos);

    // A damaged manifest.
    writePackage(m_root / "badmanifest.m2pak", {{"package.toml", "format = [unclosed"}});
    EXPECT_EQ(open(m_root / "badmanifest.m2pak").error().code, ErrorCode::ParseError);

    // A start scene that isn't in it.
    writePackage(m_root / "noscene.m2pak", {{"package.toml", manifestOf(ScriptLanguage::Lua, "Scenes/Main.m2scene")},
                                            {"project/Bad.m2project", "name = \"Bad\""}});
    const auto noScene = open(m_root / "noscene.m2pak");
    ASSERT_FALSE(noScene.has_value());
    EXPECT_EQ(noScene.error().code, ErrorCode::NotFound);
    EXPECT_NE(noScene.error().message.find("project/Scenes/Main.m2scene is missing"), std::string::npos)
        << noScene.error().message;

    // C# scripts that weren't compiled when it was packed.
    if (Meow2::Scripting::scriptLanguageAvailable(ScriptLanguage::CSharp))
    {
        writePackage(m_root / "nocsharp.m2pak",
                     {{"package.toml", manifestOf(ScriptLanguage::CSharp, "Scenes/Main.m2scene")},
                      {"project/Bad.m2project", "format = \"meow2-project\"\nversion = 1\nname = \"Bad\"\n"},
                      {"project/Scenes/Main.m2scene", "format = \"meow2.scene\""}});
        const auto noCSharp = open(m_root / "nocsharp.m2pak");
        ASSERT_FALSE(noCSharp.has_value());
        EXPECT_EQ(noCSharp.error().code, ErrorCode::NotFound);
        EXPECT_NE(noCSharp.error().message.find("pack the game again"), std::string::npos);
    }

    // Nothing was mounted by any of them.
    EXPECT_FALSE(player.exists("game/Bad.m2project"));
    EXPECT_FALSE(player.exists("game/Scenes/Main.m2scene"));
}
