/// @file
/// @brief Tests for the Packaging module: the project file, the package manifest, and packing a project into a game
///        package.

#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Core/Version.h>
#include <Meow2/Packaging/GamePackager.h>
#include <Meow2/Packaging/ProjectFile.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Platform/FileSystem/Package.h>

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
    const ProjectFile full{.name = "Cat \"Game\"", .scriptLanguage = ScriptLanguage::CSharp, .startScene = "Scenes/A.m2scene"};
    EXPECT_EQ(Meow2::Packaging::parseProjectFile(Meow2::Packaging::writeProjectFile(full)).value(), full);

    // A project made before the language existed (what the editor wrote up to 0.13).
    const Meow2::Result<ProjectFile> old =
        Meow2::Packaging::parseProjectFile("format = \"meow2-project\"\nversion = 1\nname = \"Old\"\n");
    ASSERT_TRUE(old.has_value());
    EXPECT_EQ(old->name, "Old");
    EXPECT_FALSE(old->scriptLanguage.has_value());
    EXPECT_TRUE(old->startScene.empty());
    EXPECT_EQ(Meow2::Packaging::writeProjectFile(*old).find("scriptLanguage"), std::string::npos);

    for (const char* bad : {"not toml [", "format = \"other\"\nversion = 1\n",
                            "format = \"meow2-project\"\nversion = 2\n",
                            "format = \"meow2-project\"\nversion = 1\nscriptLanguage = \"python\"\n",
                            "format = \"meow2-project\"\nversion = 1\nstartScene = \"../outside.m2scene\"\n"})
    {
        EXPECT_EQ(Meow2::Packaging::parseProjectFile(bad).error().code, ErrorCode::ParseError) << bad;
    }
    EXPECT_NE(Meow2::Packaging::parseProjectFile("format = \"meow2-project\"\nversion = 2\n")
                  .error()
                  .message.find("newer engine"),
              std::string::npos);
}

// T7: a project packs into one package with a manifest, its Assets/, Scenes/ and project file and the cooked shaders,
//     skipping what isn't the game; files read back through a package mount.
TEST_F(GamePackagerTest, PacksAProject)
{
    const Meow2::Result<Meow2::Packaging::GamePackageReport> report =
        Meow2::Packaging::packGame(m_files, desc(), &m_jobs, m_log);
    ASSERT_TRUE(report.has_value()) << std::format("{}", report.error());
    EXPECT_EQ(report->files, 7U); // manifest, project file, scene, script, png, meta, shader
    EXPECT_GE(report->compressedFiles, 2U);
    EXPECT_LT(report->storedSize, report->size);
    EXPECT_FALSE(fs::exists(m_root / "out/Cat.m2pak.tmp"));

    const std::shared_ptr<const Package> package = Package::open(m_root / "out/Cat.m2pak").value();
    EXPECT_NE(package->find("project/Cat.m2project"), nullptr);
    EXPECT_NE(package->find("project/Scenes/Main.m2scene"), nullptr);
    EXPECT_NE(package->find("project/Assets/Scripts/Player.lua"), nullptr);
    EXPECT_NE(package->find("project/Assets/Sprites/cat.png.meta"), nullptr);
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
    const auto pack = [this] { return Meow2::Packaging::packGame(m_files, desc(), &m_jobs, m_log); };

    writeProject({.name = "Cat Game", .startScene = "Scenes/Main.m2scene"});
    EXPECT_EQ(pack().error().code, ErrorCode::InvalidArgument);

    writeProject({.name = "Cat Game", .scriptLanguage = ScriptLanguage::Lua});
    EXPECT_EQ(pack().error().code, ErrorCode::InvalidArgument);

    writeProject({.name = "Cat Game", .scriptLanguage = ScriptLanguage::Lua, .startScene = "Scenes/Gone.m2scene"});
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
