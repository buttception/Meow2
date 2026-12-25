/// @file
/// @brief Tests for exporting a project as a game folder (GameExporter.h) and picking the player to ship
///        (PlayerBuild.h). The player, its fonts and its .NET runtime are small fake files: nothing here runs a game
///        (the Player's own tests export and run the fixture games).

#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Core/Version.h>
#include <Meow2/Packaging/GameExporter.h>
#include <Meow2/Packaging/GamePackage.h>
#include <Meow2/Packaging/PlayerBuild.h>
#include <Meow2/Packaging/ProjectFile.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scripting/DotNetLibrary.h>

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace
{
namespace fs = std::filesystem;
using Meow2::ErrorCode;
using Meow2::Packaging::GameExport;
using Meow2::Packaging::GameExportDesc;
using Meow2::Packaging::GameExportReport;
using Meow2::Packaging::GameExportStage;
using Meow2::Packaging::InstallerDetails;
using Meow2::Packaging::PlayerChoice;
using Meow2::Scripting::ScriptLanguage;

/// @brief Writes a file, making its folders.
void writeNative(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream stream{path, std::ios::binary};
    stream << text;
}

/// @brief A file's text.
std::string readNative(const fs::path& path)
{
    std::ifstream stream{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

/// @brief A file that readPlayerBuild() takes for a player.
std::string fakePlayer(std::string_view configuration, std::string_view version)
{
    // The bare start of a marker first, as in a real player (the text it searches for).
    return std::format("MZ\x01 [meow2-player| junk [meow2-player|{}|{}] more", configuration, version);
}

/// @brief An empty folder for the running test.
fs::path makeRoot()
{
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    const fs::path root =
        fs::temp_directory_path() / std::format("meow2-export-{}-{}", Meow2::c_configName, info->name());
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::create_directories(root);
    return root;
}

/// @brief A Lua project in `proj/` (mounted) and a fake player's folder in `player/`.
class GameExportTest : public ::testing::Test
{
protected:
    GameExportTest()
        : m_root(makeRoot())
    {
        writeProject(ScriptLanguage::Lua);
        writeNative(m_root / "proj/Scenes/Main.m2scene", std::string(4000, 's'));
        writeNative(m_root / "proj/Assets/Sprites/cat.png", "\x89PNG not really");
        const fs::path player = m_root / "player";
        writeNative(player / Meow2::Packaging::playerFileName(), fakePlayer("Release", Meow2::getVersionString()));
        writeNative(player / "fonts/BarlowSemiCondensed/BarlowSemiCondensed-Regular.ttf", "font");
        writeNative(player / "D3D12/D3D12Core.dll", "core");
        writeNative(player / "D3D12/d3d12SDKLayers.dll", "debug layer");
        writeNative(player / "FSR/amd_fidelityfx_loader_vk.dll", "loader");
        writeNative(player / "FSR/LICENSE.md", "AMD's");
        writeNative(player / "vcruntime140.dll", "runtime");
        writeNative(player / "Qt6Core.dll", "the editor's");
        writeNative(player / "Meow2Editor.exe", "the editor");
        // A runtime beside the managed host: found before whatever this PC has installed.
        writeNative(player / "dotnet/Meow2.Scripting.dll", "host");
        writeNative(player / "dotnet/Meow2.Scripting.runtimeconfig.json", "{}");
        writeNative(player / "dotnet/Meow2.Scripting.deps.json", "{}");
        writeNative(player / "dotnet/Microsoft.CodeAnalysis.dll", "compiler");
        writeNative(player / "dotnet/host/fxr/10.0.3" / c_hostFxr, "fxr");
        writeNative(player / "dotnet/shared/Microsoft.NETCore.App/10.0.3/System.Private.CoreLib.dll", "corelib");
        writeNative(player / "dotnet/shared/Microsoft.NETCore.App/10.0.3/createdump.exe", "tool");
        writeNative(player / "dotnet/LICENSE.txt", "MIT");
    }

    void SetUp() override
    {
        ASSERT_TRUE(m_files.mountDirectory("proj", m_root / "proj").has_value());
    }

    void writeProject(ScriptLanguage language, std::string startScene = "Scenes/Main.m2scene")
    {
        writeNative(m_root / "proj/Cat.m2project",
                    Meow2::Packaging::writeProjectFile(
                        {.name = "Cat", .scriptLanguage = language, .startScene = std::move(startScene)}));
    }

    GameExportDesc desc() const
    {
        const PlayerChoice player{.build = {.executable = m_root / "player" / Meow2::Packaging::playerFileName(),
                                            .configuration = "Release",
                                            .version = Meow2::getVersionString()},
                                  .warning = {}};
        return {.package = {.projectFolder = "proj", .projectFile = "Cat.m2project", .compressionLevel = 3},
                .projectRoot = m_root / "proj",
                .name = "Cat Game",
                .folder = m_root / "proj/Builds/Cat Game",
                .player = player,
                .threadCount = 2};
    }

    /// @brief Runs an export to its end.
    Meow2::Result<GameExportReport> run(const GameExportDesc& what)
    {
        Meow2::Result<std::unique_ptr<GameExport>> started = GameExport::start(m_files, what, m_log);
        if (!started)
        {
            return Meow2::Unexpected<Meow2::Error>{started.error()};
        }
        return (*started)->wait();
    }

#if MEOW2_PLATFORM_WINDOWS
    static constexpr const char* c_hostFxr = "hostfxr.dll";
    static constexpr const char* c_game = "Cat Game.exe";
#else
    static constexpr const char* c_hostFxr = "libhostfxr.so";
    static constexpr const char* c_game = "Cat Game";
#endif
    fs::path m_root;
    Meow2::Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Meow2::Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Meow2::FileSystem::FileSystem m_files{m_log};
};
} // namespace

// #296 T1: a Lua game's folder holds the player renamed to the game, its package under the game's name, the font, the
//          D3D12 runtime and the C++ runtime; nothing of the editor's, no debug layer and no .NET.
TEST_F(GameExportTest, ExportsALuaGame)
{
    Meow2::Result<std::unique_ptr<GameExport>> started = GameExport::start(m_files, desc(), m_log);
    ASSERT_TRUE(started.has_value()) << std::format("{}", started.error());
    const Meow2::Result<GameExportReport>& report = (*started)->wait();
    ASSERT_TRUE(report.has_value()) << std::format("{}", report.error());
    EXPECT_TRUE((*started)->finished());
    EXPECT_EQ((*started)->progress().stage, GameExportStage::Finished);
    EXPECT_EQ((*started)->progress().filesDone, (*started)->progress().files);

    const fs::path folder = m_root / "proj/Builds/Cat Game";
    EXPECT_TRUE(fs::equivalent(report->executable, folder / c_game));
    EXPECT_EQ(readNative(folder / c_game), fakePlayer("Release", Meow2::getVersionString()));
    EXPECT_TRUE(fs::exists(folder / "fonts/BarlowSemiCondensed/BarlowSemiCondensed-Regular.ttf"));
    EXPECT_TRUE(fs::exists(folder / "D3D12/D3D12Core.dll"));
    EXPECT_TRUE(fs::exists(folder / "FSR/amd_fidelityfx_loader_vk.dll"));
    EXPECT_TRUE(fs::exists(folder / "FSR/LICENSE.md")) << "AMD's licence asks for it";
    EXPECT_TRUE(fs::exists(folder / "vcruntime140.dll"));
    EXPECT_FALSE(fs::exists(folder / "D3D12/d3d12SDKLayers.dll"));
    EXPECT_FALSE(fs::exists(folder / "Qt6Core.dll"));
    EXPECT_FALSE(fs::exists(folder / "Meow2Editor.exe"));
    EXPECT_FALSE(fs::exists(folder / "dotnet"));
    EXPECT_TRUE(report->dotnetVersion.empty());
    EXPECT_FALSE(fs::exists(m_root / "proj/Builds/.Cat Game.exporting"));

    Meow2::FileSystem::FileSystem player{m_log};
    const Meow2::Result<Meow2::Packaging::OpenedGame> game =
        Meow2::Packaging::openGame(player, Meow2::Packaging::findGamePackage(folder).value(), m_log);
    ASSERT_TRUE(game.has_value()) << std::format("{}", game.error());
    EXPECT_EQ(game->manifest.name, "Cat Game") << "the exported name, not the project's";
}

// #296 T2: exporting again replaces the last export, even under another name, and keeps what the game wrote; a folder
//          with other files is refused and not touched.
TEST_F(GameExportTest, ReplacesOnlyItsOwnExport)
{
    GameExportDesc what = desc();
    ASSERT_TRUE(run(what).has_value());
    writeNative(what.folder / "Meow2Player.toml", "width = 5\n");
    writeNative(what.folder / "logs/run.log", "a run");
    what.name = "Dog Game";
    const Meow2::Result<GameExportReport> again = run(what);
    ASSERT_TRUE(again.has_value()) << std::format("{}", again.error());
    EXPECT_EQ(readNative(what.folder / "Meow2Player.toml"), "width = 5\n");
    EXPECT_EQ(readNative(what.folder / "logs/run.log"), "a run");
    EXPECT_TRUE(fs::exists(what.folder / "Dog Game.m2pak"));
    EXPECT_FALSE(fs::exists(what.folder / "Cat Game.m2pak")) << "two packages: the player couldn't choose";
    EXPECT_FALSE(fs::exists(what.folder / c_game));
    EXPECT_EQ(std::distance(fs::directory_iterator{m_root / "proj/Builds"}, fs::directory_iterator{}), 1)
        << "no staging or old folder left";

    what.folder = m_root / "holiday";
    writeNative(what.folder / "photo.jpg", "a photo");
    const Meow2::Result<GameExportReport> foreign = run(what);
    ASSERT_FALSE(foreign.has_value());
    EXPECT_EQ(foreign.error().code, ErrorCode::AlreadyExists);
    EXPECT_EQ(std::distance(fs::directory_iterator{what.folder}, fs::directory_iterator{}), 1);

    what.folder = m_root / "empty"; // an empty folder (made in a file dialog) is fine
    fs::create_directories(what.folder);
    EXPECT_TRUE(run(what).has_value());
}

// #296 T3: bad names, a folder over the project's files or the player, a missing player and an incomplete project are
//          refused with nothing written.
TEST_F(GameExportTest, RefusesBadInput)
{
    for (const char* name : {"", "a/b", "a\\b", "what?", "dots.", " space", "..", "CON", "nul.txt", "Com1"})
    {
        GameExportDesc what = desc();
        what.name = name;
        EXPECT_EQ(run(what).error().code, ErrorCode::InvalidArgument) << name;
    }
    EXPECT_NE(Meow2::Packaging::checkGameName("Cats: 2").error().message.find("leave out"), std::string::npos);
    EXPECT_TRUE(Meow2::Packaging::checkGameName("Cat 2.0 - \xE7\x8C\xAB").has_value());

    for (const fs::path& folder : {fs::path{}, m_root, m_root / "proj", m_root / "proj/Assets", m_root / "player",
                                   m_root / "proj/Assets/../Scenes/Game"})
    {
        GameExportDesc what = desc();
        what.folder = folder;
        EXPECT_EQ(run(what).error().code, ErrorCode::InvalidArgument) << folder;
    }
    GameExportDesc noPlayer = desc();
    noPlayer.player.build.executable = m_root / "gone.exe";
    EXPECT_EQ(run(noPlayer).error().code, ErrorCode::NotFound);

    writeProject(ScriptLanguage::Lua, "");
    EXPECT_EQ(run(desc()).error().code, ErrorCode::InvalidArgument);
    EXPECT_FALSE(fs::exists(m_root / "proj/Builds"));
}

// #296 T4: cancelling ends an export with Cancelled, leaves no staging folder and keeps the last export as it was.
TEST_F(GameExportTest, CancelLeavesNothing)
{
    ASSERT_TRUE(run(desc()).has_value());
    const std::string before = readNative(m_root / "proj/Builds/Cat Game/Cat Game.m2pak");
    // Enough to still be busy when cancel() comes right after start().
    std::string noise;
    unsigned value = 1;
    while (noise.size() < 4'000'000)
    {
        value = value * 1'103'515'245U + 12'345U;
        noise.push_back(static_cast<char>(value >> 16U));
    }
    writeNative(m_root / "proj/Assets/noise.bin", noise);

    GameExportDesc what = desc();
    what.package.compressionLevel = 19;
    Meow2::Result<std::unique_ptr<GameExport>> started = GameExport::start(m_files, what, m_log);
    ASSERT_TRUE(started.has_value()) << std::format("{}", started.error());
    (*started)->cancel();
    const Meow2::Result<GameExportReport>& report = (*started)->wait();
    ASSERT_FALSE(report.has_value());
    EXPECT_EQ(report.error().code, ErrorCode::Cancelled);
    EXPECT_EQ((*started)->progress().stage, GameExportStage::Failed);
    EXPECT_EQ(readNative(m_root / "proj/Builds/Cat Game/Cat Game.m2pak"), before);
    EXPECT_EQ(std::distance(fs::directory_iterator{m_root / "proj/Builds"}, fs::directory_iterator{}), 1);

    // Destroying a running one cancels it and waits (closing the editor).
    started = GameExport::start(m_files, what, m_log);
    ASSERT_TRUE(started.has_value());
    started->reset();
    EXPECT_EQ(std::distance(fs::directory_iterator{m_root / "proj/Builds"}, fs::directory_iterator{}), 1);
}

// #296 T6: a C# game gets the managed host and the .NET runtime in dotnet/, without the C# compiler, the host's
//          deps.json (it lists the compiler) or .NET's dump tool.
TEST_F(GameExportTest, ShipsDotNetForCSharp)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(ScriptLanguage::CSharp))
    {
        GTEST_SKIP() << "this build has no C# (MEOW2_SCRIPTING_DOTNET)";
    }
    writeProject(ScriptLanguage::CSharp);
    Meow2::UuidGenerator ids;
    writeNative(m_root / "proj/Assets/Mover.cs", "public class Mover : Script { }\n");
    writeNative(m_root / "proj/Assets/Mover.cs.meta",
                std::format("id = \"{}\"\n", ids.next<Meow2::IdKind::Asset>().uuid()));
    Meow2::Scripting::DotNetLibrary dotnet{m_log, Meow2::Scripting::DotNetLibrary::defaultFolder()};
    GameExportDesc what = desc();
    what.package.dotnet = &dotnet;
    const Meow2::Result<GameExportReport> report = run(what);
    ASSERT_TRUE(report.has_value()) << std::format("{}", report.error());
    EXPECT_EQ(report->dotnetVersion, "10.0.3");
    EXPECT_EQ(report->package.compiledScripts, 1U);

    const fs::path folder = what.folder / "dotnet";
    EXPECT_TRUE(fs::exists(folder / "Meow2.Scripting.dll"));
    EXPECT_TRUE(fs::exists(folder / "Meow2.Scripting.runtimeconfig.json"));
    EXPECT_TRUE(fs::exists(folder / "host/fxr/10.0.3" / c_hostFxr));
    EXPECT_TRUE(fs::exists(folder / "shared/Microsoft.NETCore.App/10.0.3/System.Private.CoreLib.dll"));
    EXPECT_TRUE(fs::exists(folder / "LICENSE.txt"));
    EXPECT_FALSE(fs::exists(folder / "Microsoft.CodeAnalysis.dll"));
    EXPECT_FALSE(fs::exists(folder / "Meow2.Scripting.deps.json"));
    EXPECT_FALSE(fs::exists(folder / "shared/Microsoft.NETCore.App/10.0.3/createdump.exe"));

    // A script that doesn't compile stops it before anything is written.
    writeNative(m_root / "proj/Assets/Mover.cs", "public class Mover : Script { int x = ; }\n");
    what.folder = m_root / "broken";
    const Meow2::Result<GameExportReport> broken = run(what);
    ASSERT_FALSE(broken.has_value());
    EXPECT_NE(broken.error().message.find("Mover.cs:1"), std::string::npos) << broken.error().message;
    EXPECT_FALSE(fs::exists(what.folder));
}

// #296 T5: the player is read from its file; of those built from the engine's version the most optimised wins, and a
//          Debug or outdated one comes with a warning.
TEST(PlayerBuild, FindsTheBestPlayer)
{
    const fs::path root = makeRoot();
    const fs::path exe = Meow2::Packaging::playerFileName();
    const auto place = [&](const char* preset, std::string_view configuration, std::string_view version)
    {
        writeNative(root / preset / "CMakeCache.txt", "");
        writeNative(root / preset / "bin" / exe, fakePlayer(configuration, version));
    };
    const fs::path app = root / "windows-msvc-debug/bin";
    EXPECT_EQ(Meow2::Packaging::findPlayer(app, "1.0+gaaa").error().code, ErrorCode::NotFound);

    place("windows-msvc-debug", "Debug", "1.0+gaaa");
    Meow2::Result<PlayerChoice> choice = Meow2::Packaging::findPlayer(app, "1.0+gaaa");
    ASSERT_TRUE(choice.has_value()) << std::format("{}", choice.error());
    EXPECT_EQ(choice->build.configuration, "Debug");
    EXPECT_NE(choice->warning.find("Debug player"), std::string::npos);

    place("windows-msvc-release", "Release", "1.0+gold");
    choice = Meow2::Packaging::findPlayer(app, "1.0+gaaa");
    EXPECT_EQ(choice->build.configuration, "Debug") << "a Release player of another version isn't used";
    EXPECT_NE(choice->warning.find("1.0+gold"), std::string::npos) << choice->warning;

    place("windows-msvc-relwithdebinfo", "RelWithDebInfo", "1.0+gaaa");
    choice = Meow2::Packaging::findPlayer(app, "1.0+gaaa");
    EXPECT_EQ(choice->build.configuration, "RelWithDebInfo");
    EXPECT_TRUE(choice->warning.empty()) << choice->warning;

    place("windows-msvc-release", "Release", "1.0+gaaa");
    EXPECT_EQ(Meow2::Packaging::findPlayer(app, "1.0+gaaa")->build.executable, root / "windows-msvc-release/bin" / exe);

    choice = Meow2::Packaging::findPlayer(app, "2.0+gbbb"); // the editor was rebuilt, no player was
    EXPECT_EQ(choice->build.executable, app / exe);
    EXPECT_NE(choice->warning.find("another version"), std::string::npos);

    // Visual Studio's layout: one folder per configuration.
    writeNative(root / "vs/build/CMakeCache.txt", "");
    writeNative(root / "vs/build/bin/Debug" / exe, fakePlayer("Debug", "1.0+gaaa"));
    writeNative(root / "vs/build/bin/Release" / exe, fakePlayer("Release", "1.0+gaaa"));
    EXPECT_EQ(Meow2::Packaging::findPlayer(root / "vs/build/bin/Debug", "1.0+gaaa")->build.configuration, "Release");

    // A Visual Studio editor finds a player built with a Ninja preset beside it.
    fs::remove(root / "vs/build/bin/Release" / exe);
    writeNative(root / "vs/windows-msvc-release/bin" / exe, fakePlayer("Release", "1.0+gaaa"));
    EXPECT_EQ(Meow2::Packaging::findPlayer(root / "vs/build/bin/Debug", "1.0+gaaa")->build.executable,
              root / "vs/windows-msvc-release/bin" / exe);

    // Outside a build tree only the app's own folder counts: the folders around it are the user's.
    writeNative(root / "zip/bin" / exe, fakePlayer("Debug", "1.0+gaaa"));
    writeNative(root / "other/bin" / exe, fakePlayer("Release", "1.0+gaaa"));
    EXPECT_EQ(Meow2::Packaging::findPlayer(root / "zip/bin", "1.0+gaaa")->build.configuration, "Debug");

    writeNative(root / "notaplayer.exe", "MZ [meow2-player|");
    EXPECT_EQ(Meow2::Packaging::readPlayerBuild(root / "notaplayer.exe").error().code, ErrorCode::ParseError);

    // The marker this build's player carries reads back as this build.
    writeNative(root / "real.exe", Meow2::Packaging::playerBuildMarker());
    const Meow2::Result<Meow2::Packaging::PlayerBuild> real = Meow2::Packaging::readPlayerBuild(root / "real.exe");
    ASSERT_TRUE(real.has_value()) << std::format("{}", real.error());
    EXPECT_EQ(real->configuration, Meow2::c_configName);
    EXPECT_EQ(real->version, Meow2::getVersionString());
}

// #298 T1: names with characters that mean something to XML, WiX or Windows Installer are written as plain text.
TEST(Installer, SourceEscapesNames)
{
    Meow2::UuidGenerator ids;
    const Meow2::GameId id = ids.next<Meow2::IdKind::Game>();
    const std::string source =
        Meow2::Packaging::installerSource("Cat & [Co] $(x) $5", "games/A & B", {.version = "1.2.3", .id = id});
    const auto has = [&](std::string_view text)
    {
        return source.find(text) != std::string::npos;
    };
    EXPECT_TRUE(
        has("Package Name=\"Cat &amp; [Co] $$(x) $5\" Manufacturer=\"Cat &amp; [Co] $$(x) $5\" Version=\"1.2.3\""))
        << source;
    EXPECT_TRUE(has(std::format("UpgradeCode=\"{}\" Scope=\"perUser\"", id.uuid())));
    EXPECT_TRUE(has("Target=\"[INSTALLFOLDER]Cat &amp; [\\[]Co[\\]] $$(x) $5.exe\"")) << source;
    EXPECT_TRUE(has("A &amp; B"));
    EXPECT_FALSE(has("A & B"));
    const std::string published = Meow2::Packaging::installerSource("Cat", "game", {.publisher = "<\"Me\">", .id = id});
    EXPECT_NE(published.find("Manufacturer=\"&lt;&quot;Me&quot;&gt;\""), std::string::npos) << published;
}

// #298 T2: a version is three numbers Windows Installer can store.
TEST(Installer, ChecksVersions)
{
    for (const char* good : {"0.0.1", "1.0.0", "255.255.65535"})
    {
        EXPECT_TRUE(Meow2::Packaging::checkGameVersion(good)) << good;
    }
    for (const char* bad : {"", "1", "1.2", "1.2.", "1.2.3.4", "1.2.3 ", "v1.2.3", "-1.0.0", "1..0", "256.0.0",
                            "0.256.0", "0.0.65536", "1.0.99999999999"})
    {
        EXPECT_FALSE(Meow2::Packaging::checkGameVersion(bad)) << bad;
    }
}

// #298 T5: bad details are refused before anything is written.
TEST_F(GameExportTest, RefusesABadInstaller)
{
    Meow2::UuidGenerator ids;
    const Meow2::GameId id = ids.next<Meow2::IdKind::Game>();
    for (const InstallerDetails& bad : {InstallerDetails{.version = "1.0", .id = id},
                                        InstallerDetails{.publisher = "a\nb", .id = id}, InstallerDetails{}})
    {
        GameExportDesc what = desc();
        what.installer = bad;
        EXPECT_EQ(run(what).error().code, ErrorCode::InvalidArgument);
    }
    EXPECT_FALSE(fs::exists(m_root / "proj/Builds"));
}

// #298 T4: an installer beside the folder holds the same files; what the game wrote since isn't in it, and neither it
//          nor a cancelled one leaves WiX's files behind.
TEST_F(GameExportTest, BuildsAnInstaller)
{
    if (const Meow2::Result<fs::path> tool = Meow2::Packaging::findInstallerTool(); !tool)
    {
        GTEST_SKIP() << tool.error().message;
    }
    Meow2::UuidGenerator ids;
    GameExportDesc what = desc();
    what.name = "Cat & [Co] $(x)"; // everything an installer could trip over
    what.installer = InstallerDetails{.version = "1.2.3", .publisher = "Cats", .id = ids.next<Meow2::IdKind::Game>()};
    ASSERT_TRUE(run(desc()).has_value());
    writeNative(what.folder / "Meow2Player.toml", "settings");
    const Meow2::Result<GameExportReport> report = run(what);
    ASSERT_TRUE(report.has_value()) << std::format("{}", report.error());
    const fs::path builds = m_root / "proj/Builds";
    EXPECT_TRUE(fs::equivalent(report->installer, builds / "Cat & [Co] $(x) 1.2.3.msi"));
    EXPECT_TRUE(fs::exists(what.folder / "Meow2Player.toml"));
    EXPECT_EQ(std::distance(fs::directory_iterator{builds}, fs::directory_iterator{}), 2) << "the folder and the .msi";

    // An administrative install only unpacks the files: nothing is installed or registered.
    const fs::path unpacked = m_root / "unpacked";
    const std::string command = std::format("msiexec /a \"{}\" /qn TARGETDIR=\"{}\"", report->installer.string(),
                                            fs::path{unpacked}.make_preferred().string());
    ASSERT_EQ(std::system(command.c_str()), 0);
    fs::path game;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator{unpacked})
    {
        if (entry.path().filename() == "Cat & [Co] $(x).exe")
        {
            game = entry.path().parent_path();
        }
    }
    ASSERT_FALSE(game.empty());
    EXPECT_FALSE(fs::exists(game / "Meow2Player.toml"));
    std::size_t files = 0;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator{what.folder})
    {
        const fs::path relative = fs::relative(entry.path(), what.folder);
        if (entry.is_regular_file() && relative != "Meow2Player.toml")
        {
            EXPECT_EQ(readNative(game / relative), readNative(entry.path())) << relative;
            ++files;
        }
    }
    EXPECT_GE(files, 5U);

    Meow2::Result<std::unique_ptr<GameExport>> started = GameExport::start(m_files, what, m_log);
    ASSERT_TRUE(started.has_value());
    while ((*started)->progress().stage != GameExportStage::Installer && !(*started)->finished())
    {
        std::this_thread::yield();
    }
    (*started)->cancel();
    EXPECT_EQ((*started)->wait().error().code, ErrorCode::Cancelled);
    EXPECT_EQ(std::distance(fs::directory_iterator{builds}, fs::directory_iterator{}), 2);
}
