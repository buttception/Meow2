/// @file
/// @brief Tests for Meow2/Core/Process.h.

#include <Meow2/Core/Process.h>

#include <gtest/gtest.h>

TEST(Process, ExecutablePathIsThisTestProgram)
{
    const std::filesystem::path path = Meow2::executablePath();
    ASSERT_FALSE(path.empty());
    EXPECT_TRUE(path.is_absolute());
    EXPECT_TRUE(std::filesystem::is_regular_file(path));
    EXPECT_EQ(path.stem(), "Meow2EngineCoreTests");
}

// #347 T15: the folder for saved games is an absolute path (it needn't exist).
TEST(Process, SavedGamesDirectory)
{
    const std::filesystem::path path = Meow2::savedGamesDirectory();
    ASSERT_FALSE(path.empty());
    EXPECT_TRUE(path.is_absolute());
}
