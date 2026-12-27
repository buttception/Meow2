/// @file
/// @brief Tests for AssetManager: `.meta` files and stable IDs, moves, duplicates, loading once, reload, jobs.

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <string>

namespace Meow2::Assets
{
namespace
{
namespace fs = std::filesystem;

/// @brief The simplest asset: a text file's contents.
struct TextAsset
{
    std::string text; ///< The contents.

    static Result<TextAsset> loadAsset(AssetManager& assets, AssetId id)
    {
        const std::optional<AssetRecord> record = assets.find(id);
        if (!record)
        {
            return fail(ErrorCode::NotFound, id.uuid().toString());
        }
        Result<std::string> text = assets.files().readText(record->sourcePath);
        if (!text)
        {
            return Unexpected<Error>{text.error()};
        }
        return TextAsset{std::move(*text)};
    }
};

/// @brief A read-write `assets` mount in a fresh folder, and a manager.
class AssetManagerTest : public ::testing::Test
{
protected:
    AssetManagerTest()
        : m_directory(makeDirectory())
        , m_logSystem({.appName = "Test", .directory = m_directory / "logs", .console = false})
        , m_log(m_logSystem.createLogger("Engine"))
        , m_files(m_log)
        , m_assets(m_files, m_ids, m_log)
    {
    }

    void SetUp() override
    {
        fs::create_directories(m_directory / "root");
        ASSERT_TRUE(
            m_files.mountDirectory("assets", m_directory / "root", FileSystem::MountAccess::ReadWrite).has_value());
    }

    void write(const std::string& path, const std::string& text)
    {
        ASSERT_TRUE(m_files.writeText(path, text).has_value());
    }

    fs::path m_directory;
    Log::LogSystem m_logSystem;
    Log::Logger m_log;
    FileSystem::FileSystem m_files;
    UuidGenerator m_ids;
    AssetManager m_assets;

private:
    static fs::path makeDirectory()
    {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        const fs::path directory =
            fs::temp_directory_path() / std::format("meow2-assets-{}-{}", c_configName, info->name());
        std::error_code ignored;
        fs::remove_all(directory, ignored);
        return directory;
    }
};
} // namespace

TEST_F(AssetManagerTest, ImportCreatesMetaOnce)
{
    write("assets/Sky.hlsl", "source");
    const Result<AssetId> first = m_assets.importSource("assets/Sky.hlsl");
    ASSERT_TRUE(first.has_value()) << first.error().message;
    EXPECT_TRUE(first->isValid());
    EXPECT_TRUE(m_files.exists("assets/Sky.hlsl.meta"));

    const Result<AssetId> second = m_assets.importSource("assets/Sky.hlsl");
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(*first, *second) << "the .meta keeps the ID";

    EXPECT_EQ(m_assets.importSource("assets/Nothing.hlsl").error().code, ErrorCode::NotFound);
}

TEST_F(AssetManagerTest, RemakingADeletedFileIsANewAsset)
{
    write("assets/A.txt", "a");
    const AssetId old = *m_assets.importSource("assets/A.txt");
    fs::remove(m_directory / "root" / "A.txt");
    fs::remove(m_directory / "root" / "A.txt.meta");

    write("assets/A.txt", "another");
    const AssetId now = *m_assets.importSource("assets/A.txt");
    EXPECT_NE(now, old);
    EXPECT_FALSE(m_assets.find(old).has_value());
    EXPECT_EQ(m_assets.findBySource("assets/A.txt"), now);
    AssetManager fresh{m_files, m_ids, m_log};
    ASSERT_TRUE(fresh.scan("assets").has_value());
    EXPECT_EQ(fresh.findBySource("assets/A.txt"), now) << "the ID handed out is the one in the file";
}

TEST_F(AssetManagerTest, ScanFindsNestedAssets)
{
    write("assets/A.txt", "a");
    write("assets/deep/er/B.txt", "b");
    const AssetId a = *m_assets.importSource("assets/A.txt");
    const AssetId b = *m_assets.importSource("assets/deep/er/B.txt");

    AssetManager fresh{m_files, m_ids, m_log};
    const Result<std::size_t> count = fresh.scan("assets");
    ASSERT_TRUE(count.has_value()) << count.error().message;
    EXPECT_EQ(*count, 2U);
    EXPECT_EQ(fresh.records().size(), 2U);
    ASSERT_TRUE(fresh.find(b).has_value());
    EXPECT_EQ(fresh.find(b)->sourcePath, "assets/deep/er/B.txt");
    EXPECT_EQ(fresh.findBySource("assets/A.txt"), a);
    EXPECT_FALSE(fresh.find(m_ids.next<IdKind::Asset>()).has_value());
}

TEST_F(AssetManagerTest, MovingAFileKeepsItsId)
{
    write("assets/A.txt", "a");
    const AssetId id = *m_assets.importSource("assets/A.txt");
    fs::create_directories(m_directory / "root" / "moved");
    fs::rename(m_directory / "root" / "A.txt", m_directory / "root" / "moved" / "A.txt");
    fs::rename(m_directory / "root" / "A.txt.meta", m_directory / "root" / "moved" / "A.txt.meta");

    ASSERT_TRUE(m_assets.scan("assets").has_value());
    ASSERT_TRUE(m_assets.find(id).has_value());
    EXPECT_EQ(m_assets.find(id)->sourcePath, "assets/moved/A.txt");
}

TEST_F(AssetManagerTest, BadMetaFilesAreErrors)
{
    write("assets/A.txt", "a");
    ASSERT_TRUE(m_assets.importSource("assets/A.txt").has_value());
    const std::string meta = *m_files.readText("assets/A.txt.meta");
    write("assets/Copy.txt", "copy");
    write("assets/Copy.txt.meta", meta);
    const Result<std::size_t> duplicate = m_assets.scan("assets");
    ASSERT_FALSE(duplicate.has_value());
    EXPECT_EQ(duplicate.error().code, ErrorCode::AlreadyExists) << "a copied .meta must not go unnoticed";

    write("assets/Copy.txt.meta", "this is not = = toml");
    EXPECT_EQ(m_assets.scan("assets").error().code, ErrorCode::ParseError);
    write("assets/Copy.txt.meta", "id = \"not-a-uuid\"\n");
    EXPECT_EQ(m_assets.scan("assets").error().code, ErrorCode::ParseError);
    write("assets/Copy.txt.meta", "other = 1\n");
    EXPECT_EQ(m_assets.scan("assets").error().code, ErrorCode::ParseError);
}

TEST_F(AssetManagerTest, LoadsOnce)
{
    write("assets/A.txt", "hello");
    const AssetId id = *m_assets.importSource("assets/A.txt");
    Result<AssetHandle<TextAsset>> first = m_assets.load<TextAsset>(id);
    ASSERT_TRUE(first.has_value()) << first.error().message;
    Result<AssetHandle<TextAsset>> second = m_assets.load<TextAsset>(id);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(first->get()->text, "hello");
    EXPECT_EQ(first->get(), second->get()) << "one loaded copy";
    EXPECT_EQ(first->version(), 1U);

    EXPECT_EQ(m_assets.load<TextAsset>(m_ids.next<IdKind::Asset>()).error().code, ErrorCode::NotFound);
}

TEST_F(AssetManagerTest, ReloadReachesEveryHandle)
{
    write("assets/A.txt", "old");
    const AssetId id = *m_assets.importSource("assets/A.txt");
    AssetHandle<TextAsset> handle = *m_assets.load<TextAsset>(id);
    const std::shared_ptr<const TextAsset> held = handle.get();

    write("assets/A.txt", "new");
    ASSERT_TRUE(m_assets.reload<TextAsset>(id).has_value());
    EXPECT_EQ(handle.get()->text, "new");
    EXPECT_EQ(handle.version(), 2U);
    EXPECT_EQ(held->text, "old") << "values already handed out stay valid";

    fs::remove(m_directory / "root" / "A.txt");
    EXPECT_FALSE(m_assets.reload<TextAsset>(id).has_value());
    EXPECT_EQ(handle.get()->text, "new") << "a failed reload keeps the old value";
    EXPECT_EQ(handle.version(), 2U);
}

TEST_F(AssetManagerTest, JobsLoadTheSameAsset)
{
    write("assets/A.txt", "shared");
    const AssetId id = *m_assets.importSource("assets/A.txt");
    Jobs::JobSystem jobs{{.threadCount = 4}, m_log};
    std::atomic<int> failures{0};
    jobs.wait(jobs.parallelFor(256, 1,
                               [&](std::uint32_t begin, std::uint32_t end, std::uint32_t /*threadIndex*/)
                               {
                                   for (std::uint32_t i = begin; i < end; ++i)
                                   {
                                       const Result<AssetHandle<TextAsset>> handle = m_assets.load<TextAsset>(id);
                                       if (!handle || handle->get()->text != "shared")
                                       {
                                           ++failures;
                                       }
                                   }
                               }));
    EXPECT_EQ(failures.load(), 0);
}
TEST_F(AssetManagerTest, AnimationIdsAreStable)
{
    write("assets/Robot.gltf", "{}");
    const AssetId model = *m_assets.importSource("assets/Robot.gltf");
    ASSERT_TRUE(m_assets.meshIds(model, 1).has_value());
    const std::vector<std::string> names{"Walk", "Run"};
    const Result<std::vector<AssetId>> first = m_assets.animationIds(model, names);
    ASSERT_TRUE(first.has_value()) << first.error().message;
    ASSERT_EQ(first->size(), 2U);
    EXPECT_EQ(*m_assets.animationIds(model, names), *first);

    // Another order and one more: the names keep their IDs.
    const std::vector<std::string> more{"Idle", "Run", "Walk"};
    const std::vector<AssetId> grown = *m_assets.animationIds(model, more);
    EXPECT_EQ(grown[1], (*first)[1]);
    EXPECT_EQ(grown[2], (*first)[0]);
    EXPECT_NE(grown[0], grown[2]);

    // Renamed in its place; then gone and back.
    const std::vector<std::string> renamed{"Rest", "Run"};
    EXPECT_EQ((*m_assets.animationIds(model, renamed))[0], grown[0]);
    EXPECT_EQ((*m_assets.animationIds(model, more))[2], grown[2]);

    AssetManager fresh{m_files, m_ids, m_log};
    ASSERT_TRUE(fresh.scan("assets").has_value());
    EXPECT_EQ(fresh.findSubAsset(grown[1]),
              (SubAssetRecord{.owner = model, .index = 1, .kind = SubAssetKind::Animation, .name = "Run"}));
    EXPECT_EQ(fresh.subAssets(SubAssetKind::Animation).size(), 3U);
    EXPECT_EQ(fresh.subAssets(SubAssetKind::Mesh).size(), 1U) << "the mesh IDs stay beside them";
}

TEST_F(AssetManagerTest, KeepsAnimationEvents)
{
    write("assets/Robot.gltf", "{}");
    const AssetId model = *m_assets.importSource("assets/Robot.gltf");
    const std::vector<AssetId> ids = *m_assets.animationIds(model, std::vector<std::string>{"Walk", "Run"});
    EXPECT_TRUE(m_assets.animationEvents(ids[0]).empty());
    EXPECT_FALSE(m_assets.setAnimationEvents(model, {}).has_value()) << "a model isn't an animation";

    const Result<void> set =
        m_assets.setAnimationEvents(ids[0], {{.time = 0.75F, .name = "right"}, {.time = 0.25F, .name = "left"}});
    ASSERT_TRUE(set.has_value()) << set.error().message;
    const std::vector<AnimationEventMark> sorted{{.time = 0.25F, .name = "left"}, {.time = 0.75F, .name = "right"}};
    EXPECT_EQ(m_assets.animationEvents(ids[0]), sorted);

    // Another order of animations rewrites the .meta and keeps them.
    ASSERT_TRUE(m_assets.animationIds(model, std::vector<std::string>{"Run", "Walk"}).has_value());
    AssetManager fresh{m_files, m_ids, m_log};
    ASSERT_TRUE(fresh.scan("assets").has_value());
    EXPECT_EQ(fresh.animationEvents(ids[0]), sorted);
    EXPECT_TRUE(fresh.animationEvents(ids[1]).empty());

    ASSERT_TRUE(fresh.setAnimationEvents(ids[0], {}).has_value());
    EXPECT_TRUE(fresh.animationEvents(ids[0]).empty());
    EXPECT_EQ(m_files.readText("assets/Robot.gltf.meta")->find("animationEvents"), std::string::npos);
}

TEST_F(AssetManagerTest, MeshIdsAreStable)
{
    write("assets/Robot.gltf", "{}");
    const AssetId model = *m_assets.importSource("assets/Robot.gltf");
    const Result<std::vector<AssetId>> first = m_assets.meshIds(model, 2);
    ASSERT_TRUE(first.has_value()) << first.error().message;
    ASSERT_EQ(first->size(), 2U);
    EXPECT_NE((*first)[0], (*first)[1]);
    EXPECT_EQ(m_assets.findSubAsset((*first)[1]), (SubAssetRecord{.owner = model, .index = 1}));

    // The same IDs again, and a third mesh keeps the first two.
    const Result<std::vector<AssetId>> grown = m_assets.meshIds(model, 3);
    ASSERT_TRUE(grown.has_value());
    EXPECT_EQ((*grown)[0], (*first)[0]);
    EXPECT_EQ((*grown)[1], (*first)[1]);

    // A new manager scanning the folder finds them in the .meta, without being asked for them.
    AssetManager fresh{m_files, m_ids, m_log};
    ASSERT_TRUE(fresh.scan("assets").has_value());
    EXPECT_EQ(fresh.findSubAsset((*grown)[2]), (SubAssetRecord{.owner = model, .index = 2}));
    EXPECT_EQ(fresh.find(model)->sourcePath, "assets/Robot.gltf") << "the model's own ID is kept";
    EXPECT_FALSE(m_assets.findSubAsset(model)) << "a model isn't one of its own meshes";

    EXPECT_EQ(m_assets.meshIds(AssetId{m_ids.next<IdKind::Asset>()}, 1).error().code, ErrorCode::NotFound);
}
} // namespace Meow2::Assets
