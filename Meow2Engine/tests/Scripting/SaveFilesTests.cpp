/// @file
/// @brief Tests for saved games (Meow2/Scripting/SaveFiles.h).

#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scripting/SaveFiles.h>

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <random>
#include <string>
#include <system_error>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using namespace Meow2::Scripting;
using Meow2::ErrorCode;

/// @brief Saves in a folder that doesn't exist yet, under a temporary one.
class SaveFilesTest : public ::testing::Test
{
protected:
    SaveFilesTest() = default;

    ~SaveFilesTest() override
    {
        std::error_code error;
        fs::remove_all(m_root, error);
    }

    SaveFilesTest(const SaveFilesTest&) = delete;            ///< Not copyable.
    SaveFilesTest& operator=(const SaveFilesTest&) = delete; ///< Not copyable.

    void writeRaw(const std::string& name, const std::string& text) const
    {
        fs::create_directories(m_root / "Saves");
        std::ofstream{m_root / "Saves" / name, std::ios::binary} << text;
    }

    fs::path m_root = fs::temp_directory_path() / std::format("meow2-saves-{:08x}", std::random_device{}());
    Meow2::Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Meow2::Log::Logger m_log{m_logSystem.createLogger("Engine")};
    Meow2::FileSystem::FileSystem m_files{m_log};
    SaveFiles m_saves{m_files, m_root / "Saves"};
};

ScriptField field(std::string name, ScriptValue value)
{
    return ScriptField{.name = std::move(name), .value = std::move(value)};
}

// T7: every kind of value comes back the same, whole numbers apart from others; the folder is made by the first write,
// and a second write replaces the first.
TEST_F(SaveFilesTest, RoundTrips)
{
    const ScriptRecord item{.fields = {field("count", std::int64_t{3}), field("id", std::string{"laser"})}};
    const ScriptRecord nested{
        .fields = {field("deep", ScriptRecord{.fields = {field("on", true)}}), field("zone", std::int64_t{-4})}};
    // Sorted by name, as records come back.
    const ScriptRecord values{
        .fields = {field("a.b \"quoted\"", std::string{"line\nline \\ \"x\" \x01 \xC3\xAF"}),
                   field("big", std::numeric_limits<std::int64_t>::min()), field("empty", std::string{}),
                   field("infinite", std::numeric_limits<double>::infinity()), field("items", std::vector{item, item}),
                   field("names", std::vector<std::string>{"x", "\"y\""}), field("nested", nested),
                   field("numbers", std::vector<double>{1.0, 0.1, -2.5e30}), field("on", false), field("ratio", 0.1),
                   field("whole", 2.0)}};
    EXPECT_FALSE(m_saves.exists("Slot 1").value());
    EXPECT_FALSE(fs::exists(m_root)) << "asking makes nothing";
    ASSERT_TRUE(m_saves.write("Slot 1", {.version = 3, .values = values}).has_value());
    EXPECT_TRUE(fs::exists(m_root / "Saves" / "Slot 1.m2save"));
    const Meow2::Result<std::optional<SaveFile>> read = m_saves.read("Slot 1");
    ASSERT_TRUE(read.has_value()) << std::format("{}", read.error());
    ASSERT_TRUE(read->has_value());
    EXPECT_EQ((*read)->version, 3);
    EXPECT_EQ((*read)->values, values);

    // Nil isn't saved, and NaN stays one.
    const ScriptRecord second{.fields = {field("gone", ScriptValue{}), field("nan", std::nan(""))}};
    ASSERT_TRUE(m_saves.write("Slot 1", {.values = second}).has_value());
    const SaveFile replaced = m_saves.read("Slot 1").value().value();
    EXPECT_EQ(replaced.version, 1);
    ASSERT_EQ(replaced.values.fields.size(), 1U);
    EXPECT_TRUE(std::isnan(std::get<double>(replaced.values.fields[0].value)));

    EXPECT_FALSE(m_saves.read("Slot 2").value().has_value());
}

// T8: names that could leave the folder or name no file, and values that mean nothing later, are refused; the save
// that was there stays.
TEST_F(SaveFilesTest, RefusesBadNamesAndValues)
{
    const std::string tooLong(101, 'a');
    for (const std::string& name :
         {std::string{}, std::string{"../out"}, std::string{"a/b"}, std::string{"a\\b"}, std::string{"C:x"},
          std::string{".hidden"}, std::string{"end."}, std::string{"end "}, std::string{"con"}, std::string{"LPT1.x"},
          std::string{"a\nb"}, std::string{"bad\xFF"}, tooLong})
    {
        const Meow2::Result<void> written = m_saves.write(name, {});
        ASSERT_FALSE(written.has_value()) << name;
        EXPECT_EQ(written.error().code, ErrorCode::InvalidArgument) << name;
        EXPECT_FALSE(m_saves.read(name).has_value()) << name;
        EXPECT_FALSE(m_saves.exists(name).has_value()) << name;
        EXPECT_FALSE(m_saves.remove(name).has_value()) << name;
    }
    EXPECT_FALSE(fs::exists(m_root));

    ASSERT_TRUE(m_saves.write("slot", {.values = {.fields = {field("score", std::int64_t{5})}}}).has_value());
    ScriptRecord deep;
    for (int i = 0; i < 40; ++i)
    {
        deep = ScriptRecord{.fields = {field("in", deep)}};
    }
    const ScriptRecord entityInside{.fields = {field("target", ScriptEntity{})}};
    for (const ScriptValue& value :
         {ScriptValue{ScriptEntity{}}, ScriptValue{std::vector<ScriptEntity>{}}, ScriptValue{entityInside},
          ScriptValue{std::vector{entityInside}}, ScriptValue{std::string{"\xC3"}}, ScriptValue{deep}})
    {
        const Meow2::Result<void> written = m_saves.write("slot", {.values = {.fields = {field("bad", value)}}});
        ASSERT_FALSE(written.has_value());
        EXPECT_EQ(written.error().code, ErrorCode::InvalidArgument);
    }
    EXPECT_EQ(m_saves.read("slot").value().value().values.fields.at(0).name, "score");
}

// T9: a damaged file is an error, not an empty save; so is one a newer engine wrote.
TEST_F(SaveFilesTest, ReportsDamagedAndNewerFiles)
{
    const auto errorOf = [this](const std::string& text)
    {
        writeRaw("x.m2save", text);
        const Meow2::Result<std::optional<SaveFile>> read = m_saves.read("x");
        return read ? ErrorCode::Unknown : read.error().code;
    };
    EXPECT_EQ(errorOf(""), ErrorCode::ParseError);
    EXPECT_EQ(errorOf("format = 1\nversion = 1\n[values]\nscore = "), ErrorCode::ParseError) << "cut off";
    EXPECT_EQ(errorOf("format = 1\nversion = 1\n"), ErrorCode::ParseError) << "no values";
    EXPECT_EQ(errorOf("format = 1\nversion = 1\n[values]\nday = 2026-12-27\n"), ErrorCode::ParseError);
    EXPECT_EQ(errorOf("format = 1\nversion = 1\n[values]\nmixed = [1, \"a\"]\n"), ErrorCode::ParseError);
    EXPECT_EQ(errorOf("format = 2\nversion = 1\nnew = true\n"), ErrorCode::Unsupported);
    EXPECT_TRUE(m_saves.exists("x").value());
}

// T10: the saves' names are listed sorted, other files aren't, and a deleted one is gone.
TEST_F(SaveFilesTest, ListsAndDeletes)
{
    EXPECT_TRUE(m_saves.list().value().empty());
    EXPECT_FALSE(m_saves.remove("a").value());
    for (const char* name : {"b", "a 2", "a"})
    {
        ASSERT_TRUE(m_saves.write(name, {}).has_value());
    }
    writeRaw("notes.txt", "not a save");
    fs::create_directories(m_root / "Saves" / "folder.m2save");
    EXPECT_EQ(m_saves.list().value(), (std::vector<std::string>{"a", "a 2", "b"}));
    EXPECT_TRUE(m_saves.remove("a").value());
    EXPECT_FALSE(m_saves.exists("a").value());
    EXPECT_FALSE(m_saves.remove("a").value());
    EXPECT_EQ(m_saves.list().value(), (std::vector<std::string>{"a 2", "b"}));
}
} // namespace
