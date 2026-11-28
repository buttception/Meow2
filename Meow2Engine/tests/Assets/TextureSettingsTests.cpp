/// @file
/// @brief Tests for texture import settings in `.meta` files and loading textures with them (#246, T4–T5).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Texture/Image.h>
#include <Meow2/Assets/Texture/TextureSettings.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <format>
#include <string>

namespace Meow2::Assets
{
namespace
{
namespace fs = std::filesystem;

/// @brief A read-write `assets` mount in a fresh folder with one 8 × 8 PNG texture registered.
class TextureSettingsTest : public ::testing::Test
{
protected:
    TextureSettingsTest()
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
        Image image{.width = 8, .height = 8, .pixels = {}};
        image.pixels.resize(8 * 8 * 4);
        for (std::size_t i = 0; i < image.pixels.size(); ++i)
        {
            image.pixels[i] = static_cast<std::byte>((i * 7) & 0xFFU);
        }
        const Result<std::vector<std::byte>> png = encodePng(image);
        ASSERT_TRUE(png);
        ASSERT_TRUE(m_files.writeFile("assets/Bricks.png", *png));
        const Result<AssetId> id = m_assets.importSource("assets/Bricks.png");
        ASSERT_TRUE(id) << id.error().message;
        m_texture = *id;
    }

    fs::path m_directory;
    Log::LogSystem m_logSystem;
    Log::Logger m_log;
    FileSystem::FileSystem m_files;
    UuidGenerator m_ids;
    AssetManager m_assets;
    AssetId m_texture;

private:
    static fs::path makeDirectory()
    {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        const fs::path directory =
            fs::temp_directory_path() / std::format("meow2-texsettings-{}-{}", c_configName, info->name());
        std::error_code ignored;
        fs::remove_all(directory, ignored);
        return directory;
    }
};
} // namespace

// T4: settings written into a .meta keep its ID and other keys, and read back the same.
TEST_F(TextureSettingsTest, MetaRoundTrip)
{
    const Result<TextureSettings> defaults = readTextureSettings(m_assets, m_texture);
    ASSERT_TRUE(defaults) << defaults.error().message;
    EXPECT_EQ(*defaults, TextureSettings{}) << "a .meta without [texture] has the defaults";

    const TextureSettings normalMap{.kind = TextureKind::NormalMap, .compress = true, .mipmaps = false};
    ASSERT_TRUE(writeTextureSettings(m_assets, m_texture, normalMap));
    const Result<TextureSettings> read = readTextureSettings(m_assets, m_texture);
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_EQ(*read, normalMap);

    // The ID stays: a fresh manager scanning the folder finds the same texture.
    UuidGenerator otherIds;
    AssetManager fresh{m_files, otherIds, m_log};
    ASSERT_TRUE(fresh.scan("assets"));
    EXPECT_EQ(fresh.findBySource("assets/Bricks.png"), m_texture);

    // Other keys in the .meta stay too.
    const Result<std::string> withExtra =
        withTextureSettings("id = \"x\"\nmeshes = [\"a\"]\n", TextureSettings{}, "Some.meta");
    ASSERT_TRUE(withExtra);
    EXPECT_NE(withExtra->find("meshes"), std::string::npos) << *withExtra;
    EXPECT_NE(withExtra->find("kind = 'color'"), std::string::npos) << *withExtra;

    // Bad settings are refused with the key named.
    const Result<TextureSettings> bad = parseTextureSettings("[texture]\nkind = \"albedo\"\n", "Bad.meta");
    ASSERT_FALSE(bad);
    EXPECT_NE(bad.error().message.find("texture.kind"), std::string::npos) << bad.error().message;
    EXPECT_FALSE(parseTextureSettings("[texture]\nmipmaps = 1\n", "Bad.meta"));
}

// T5: loading a texture follows its settings: kind decides the format, mipmaps off keeps one level.
TEST_F(TextureSettingsTest, CookFollowsSettings)
{
    const Result<CookedTexture> color = loadTexture(m_assets, m_texture);
    ASSERT_TRUE(color) << color.error().message;
    EXPECT_EQ(color->format, CookedFormat::Rgba8Srgb) << "colour, uncompressed, by default";
    EXPECT_EQ(color->mips.size(), 4U) << "8, 4, 2, 1";

    ASSERT_TRUE(
        writeTextureSettings(m_assets, m_texture, {.kind = TextureKind::Data, .compress = false, .mipmaps = false}));
    const Result<CookedTexture> data = loadTexture(m_assets, m_texture);
    ASSERT_TRUE(data);
    EXPECT_EQ(data->format, CookedFormat::Rgba8Unorm) << "data stays linear";
    EXPECT_EQ(data->mips.size(), 1U) << "mipmaps off";

    ASSERT_TRUE(
        writeTextureSettings(m_assets, m_texture, {.kind = TextureKind::NormalMap, .compress = true, .mipmaps = true}));
    const Result<CookedTexture> normal = loadTexture(m_assets, m_texture);
    ASSERT_TRUE(normal) << normal.error().message;
    EXPECT_EQ(normal->format, CookedFormat::Bc5Unorm) << "a compressed normal map is BC5";

    EXPECT_FALSE(loadTexture(m_assets, m_ids.next<IdKind::Asset>())) << "an unknown texture";
}
} // namespace Meow2::Assets
