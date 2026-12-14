/// @file
/// @brief Tests for game packages: writing and reading `.m2pak` files, compression, damage detection, path rules and
///        mounting a package in the FileSystem.

#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Platform/FileSystem/Package.h>
#include <Meow2/Platform/FileSystem/PackageWriter.h>

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using Meow2::ErrorCode;
using Meow2::FileSystem::DirectoryEntry;
using Meow2::FileSystem::Package;
using Meow2::FileSystem::PackageCompression;
using Meow2::FileSystem::PackageWriter;

/// @brief A string's bytes.
std::vector<std::byte> bytesOf(const std::string& text)
{
    const auto* data = reinterpret_cast<const std::byte*>(text.data());
    return {data, data + text.size()};
}

/// @brief A file's bytes.
std::vector<std::byte> readNative(const fs::path& path)
{
    std::ifstream stream{path, std::ios::binary};
    const std::string text{std::istreambuf_iterator<char>{stream}, {}};
    return bytesOf(text);
}

/// @brief Replaces a file's bytes.
void writeNative(const fs::path& path, const std::vector<std::byte>& bytes)
{
    std::ofstream stream{path, std::ios::binary | std::ios::trunc};
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// @brief A fresh folder per test.
class PackageTest : public ::testing::Test
{
protected:
    PackageTest()
        : m_root(makeRoot())
    {
    }

    /// @brief Writes a small package: a compressible text file, a stored "image", and files in folders.
    fs::path writeSample()
    {
        const fs::path file = m_root / "game.m2pak";
        Meow2::Result<PackageWriter> writer = PackageWriter::create(file);
        EXPECT_TRUE(writer.has_value());
        EXPECT_TRUE(writer->add("scenes/level1.m2scene", bytesOf(m_text), PackageCompression::Zstd, 3).has_value());
        EXPECT_TRUE(writer->add("textures/cat.png", bytesOf(m_image), PackageCompression::None).has_value());
        EXPECT_TRUE(writer->add("textures/ui/button.png", bytesOf("b"), PackageCompression::None).has_value());
        EXPECT_TRUE(
            writer->add("textures.txt", bytesOf("a file beside a folder"), PackageCompression::Zstd, 3).has_value());
        EXPECT_TRUE(writer->add("empty.bin", {}, PackageCompression::Zstd, 3).has_value());
        const Meow2::Result<Meow2::FileSystem::PackageSummary> summary = writer->finish();
        EXPECT_TRUE(summary.has_value());
        return file;
    }

    fs::path m_root;
    std::string m_text = []
    {
        std::string text;
        for (int i = 0; i < 2000; ++i)
        {
            text += std::format("[[entity]] id = {} name = \"Cat\"\n", i);
        }
        return text;
    }();
    std::string m_image = std::string{"\x89PNG"} + std::string(3000, '\x7F');

private:
    static fs::path makeRoot()
    {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        const fs::path root =
            fs::temp_directory_path() / std::format("meow2-pak-{}-{}", Meow2::c_configName, info->name());
        std::error_code ignored;
        fs::remove_all(root, ignored);
        fs::create_directories(root);
        return root;
    }
};
} // namespace

// T1: what goes in comes out; compressible files are compressed, the rest stored.
TEST_F(PackageTest, RoundTrip)
{
    const fs::path file = writeSample();
    EXPECT_FALSE(fs::exists(file.string() + ".tmp"));
    Meow2::Result<std::shared_ptr<const Package>> package = Package::open(file);
    ASSERT_TRUE(package.has_value()) << std::format("{}", package.error());

    const std::vector<Meow2::FileSystem::PackageEntry>& entries = (*package)->entries();
    ASSERT_EQ(entries.size(), 5U);
    for (std::size_t i = 1; i < entries.size(); ++i)
    {
        EXPECT_LT(entries[i - 1].path, entries[i].path); // sorted
        EXPECT_EQ(entries[i].offset % 16, 0U);           // aligned
    }

    const Meow2::FileSystem::PackageEntry* scene = (*package)->find("scenes/level1.m2scene");
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(scene->compression, PackageCompression::Zstd);
    EXPECT_LT(scene->storedSize, scene->size / 4);
    EXPECT_EQ((*package)->read("scenes/level1.m2scene").value(), bytesOf(m_text));

    const Meow2::FileSystem::PackageEntry* image = (*package)->find("textures/cat.png");
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->compression, PackageCompression::None);
    EXPECT_EQ((*package)->read("textures/cat.png").value(), bytesOf(m_image));

    // An empty file can't shrink, so it's stored.
    EXPECT_EQ((*package)->find("empty.bin")->compression, PackageCompression::None);
    EXPECT_TRUE((*package)->read("empty.bin").value().empty());

    EXPECT_EQ((*package)->read("missing.txt").error().code, ErrorCode::NotFound);
    EXPECT_EQ((*package)->find("textures"), nullptr); // a folder isn't a file

    // Reads on several threads at once (each read has its own stream).
    std::vector<std::thread> threads;
    // One char per thread, not std::vector<bool>: its elements share bytes, so threads setting their own would race.
    std::vector<char> ok(8, 0);
    for (std::size_t t = 0; t < ok.size(); ++t)
    {
        threads.emplace_back([&, t]
                             { ok[t] = (*package)->read("scenes/level1.m2scene").value() == bytesOf(m_text) ? 1 : 0; });
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    EXPECT_EQ(ok, std::vector<char>(8, 1));
}

// T2: folders are listed like a directory: each name once, sorted, files and folders told apart.
TEST_F(PackageTest, ListsFolders)
{
    const std::shared_ptr<const Package> package = Package::open(writeSample()).value();
    const std::vector<DirectoryEntry> root = package->list("").value();
    ASSERT_EQ(root.size(), 4U);
    EXPECT_EQ(root[0].name, "empty.bin");
    EXPECT_FALSE(root[0].isDirectory);
    EXPECT_EQ(root[1].name, "scenes");
    EXPECT_TRUE(root[1].isDirectory);
    EXPECT_EQ(root[2].name, "textures");
    EXPECT_TRUE(root[2].isDirectory);
    EXPECT_EQ(root[3].name, "textures.txt");
    EXPECT_FALSE(root[3].isDirectory);

    const std::vector<DirectoryEntry> textures = package->list("textures").value();
    ASSERT_EQ(textures.size(), 2U);
    EXPECT_EQ(textures[0].name, "cat.png");
    EXPECT_EQ(textures[1].name, "ui");
    EXPECT_TRUE(textures[1].isDirectory);

    EXPECT_TRUE(package->isFolder("textures/ui"));
    EXPECT_FALSE(package->isFolder("textures/cat.png"));
    EXPECT_FALSE(package->isFolder("text")); // a prefix of a name isn't a folder
    EXPECT_EQ(package->list("nothing").error().code, ErrorCode::NotFound);
}

// T3: damage is caught: a bad signature, a newer version, truncation, a bad table, a damaged file.
TEST_F(PackageTest, RejectsDamage)
{
    const fs::path file = writeSample();
    const std::vector<std::byte> good = readNative(file);
    const fs::path broken = m_root / "broken.m2pak";
    const auto openWith = [&](std::vector<std::byte> bytes)
    {
        writeNative(broken, bytes);
        return Package::open(broken);
    };

    EXPECT_EQ(Package::open(m_root / "none.m2pak").error().code, ErrorCode::NotFound);
    EXPECT_EQ(openWith({}).error().code, ErrorCode::ParseError);

    std::vector<std::byte> bytes = good;
    bytes[0] = std::byte{'X'};
    EXPECT_EQ(openWith(bytes).error().code, ErrorCode::ParseError);

    bytes = good;
    bytes[8] = std::byte{2}; // version 2
    const Meow2::Result<std::shared_ptr<const Package>> newer = openWith(bytes);
    ASSERT_FALSE(newer.has_value());
    EXPECT_NE(newer.error().message.find("newer engine"), std::string::npos);

    bytes = good;
    bytes.pop_back(); // truncated
    EXPECT_EQ(openWith(bytes).error().code, ErrorCode::ParseError);

    bytes = good;
    bytes.push_back(std::byte{0}); // appended to
    EXPECT_EQ(openWith(bytes).error().code, ErrorCode::ParseError);

    bytes = good;
    bytes[bytes.size() - 3] ^= std::byte{0x20}; // a path in the table: its checksum fails
    EXPECT_EQ(openWith(bytes).error().code, ErrorCode::ParseError);

    // A damaged file fails its own read (CRC), and only that one.
    const std::shared_ptr<const Package> original = Package::open(file).value();
    const Meow2::FileSystem::PackageEntry& image = *original->find("textures/cat.png");
    bytes = good;
    bytes[image.offset + 10] ^= std::byte{0xFF};
    const Meow2::Result<std::shared_ptr<const Package>> damaged = openWith(bytes);
    ASSERT_TRUE(damaged.has_value());
    EXPECT_EQ((*damaged)->read("textures/cat.png").error().code, ErrorCode::ParseError);
    EXPECT_EQ((*damaged)->read("scenes/level1.m2scene").value(), bytesOf(m_text));
}

// T4: the writer refuses paths that couldn't be read back, duplicates, and work after finish(); an abandoned writer
// leaves nothing behind.
TEST_F(PackageTest, WriterRefusesBadPaths)
{
    const fs::path file = m_root / "bad.m2pak";
    {
        Meow2::Result<PackageWriter> writer = PackageWriter::create(file);
        ASSERT_TRUE(writer.has_value());
        for (const char* path : {"", "/abs", "trailing/", "a//b", "./a", "a/../b", "back\\slash", "c:/x"})
        {
            EXPECT_EQ(writer->add(path, bytesOf("x")).error().code, ErrorCode::InvalidArgument) << path;
        }
        EXPECT_EQ(writer->add("ok.txt", bytesOf("x"), PackageCompression::Zstd, 0).error().code,
                  ErrorCode::InvalidArgument); // level 0
        EXPECT_TRUE(writer->add("ok.txt", bytesOf("x")).has_value());
        EXPECT_EQ(writer->add("ok.txt", bytesOf("y")).error().code, ErrorCode::AlreadyExists);
        EXPECT_TRUE(fs::exists(file.string() + ".tmp"));
    } // dropped before finish()
    EXPECT_FALSE(fs::exists(file));
    EXPECT_FALSE(fs::exists(file.string() + ".tmp"));

    Meow2::Result<PackageWriter> writer = PackageWriter::create(file);
    ASSERT_TRUE(writer.has_value());
    ASSERT_TRUE(writer->finish().has_value()); // an empty package is fine
    EXPECT_EQ(writer->add("late.txt", bytesOf("x")).error().code, ErrorCode::InvalidArgument);
    EXPECT_EQ(writer->finish().error().code, ErrorCode::InvalidArgument);
    EXPECT_TRUE(Package::open(file).value()->entries().empty());
}

// T5: a mounted package reads like a folder; it can't be written, and has no native paths.
TEST_F(PackageTest, MountsInTheFileSystem)
{
    Meow2::Log::LogSystem logSystem{{.appName = "Test", .directory = m_root / "logs", .console = false}};
    Meow2::Log::Logger log = logSystem.createLogger("Engine");
    Meow2::FileSystem::FileSystem files{log};
    std::shared_ptr<const Package> package = Package::open(writeSample()).value();
    ASSERT_TRUE(files.mountPackage("game", package).has_value());
    ASSERT_TRUE(files.mountPackage("tex", package, "textures").has_value());

    EXPECT_EQ(files.readText("game/scenes/level1.m2scene").value(), m_text);
    EXPECT_EQ(files.readFile("tex/cat.png").value(), bytesOf(m_image));
    EXPECT_EQ(files.fileSize("tex/cat.png").value(), m_image.size());
    EXPECT_TRUE(files.exists("game/textures/ui"));
    EXPECT_TRUE(files.exists("tex/ui/button.png"));
    EXPECT_FALSE(files.exists("tex/missing.png"));
    EXPECT_EQ(files.readFile("game/textures").error().code, ErrorCode::NotFound);
    EXPECT_EQ(files.fileSize("game/textures").error().code, ErrorCode::NotFound);

    const std::vector<DirectoryEntry> listed = files.list("tex").value();
    ASSERT_EQ(listed.size(), 2U);
    EXPECT_EQ(listed[0].name, "cat.png");
    EXPECT_EQ(files.list("tex/cat.png").error().code, ErrorCode::NotFound);

    EXPECT_EQ(files.writeText("game/save.txt", "x").error().code, ErrorCode::AccessDenied);
    EXPECT_EQ(files.nativePath("game/scenes").error().code, ErrorCode::Unsupported);

    EXPECT_EQ(files.mountPackage("game", package).error().code, ErrorCode::AlreadyExists);
    EXPECT_EQ(files.mountPackage("other", package, "nothing").error().code, ErrorCode::NotFound);
    EXPECT_EQ(files.mountPackage("other", nullptr).error().code, ErrorCode::InvalidArgument);

    // The mount holds the package: it stays readable after the caller lets go, until it's unmounted.
    const std::weak_ptr<const Package> watcher = package;
    package.reset();
    EXPECT_TRUE(files.exists("game/empty.bin"));
    EXPECT_TRUE(files.unmount("game"));
    EXPECT_TRUE(files.unmount("tex"));
    EXPECT_TRUE(watcher.expired());
}
