/// @file
/// @brief Tests for CollisionLayers: a project's named layers, checked and turned into the worlds' masks.

#include <Meow2/Physics/CollisionLayers.h>

#include <gtest/gtest.h>

#include <format>
#include <string>
#include <vector>

using namespace Meow2;
using namespace Meow2::Physics;

// #362 T2: "Default" is layer 0, pairs named in either layer ignore each other both ways, and bad lists say why.
TEST(CollisionLayers, ChecksAndMasks)
{
    const CollisionLayers none;
    EXPECT_EQ(none.count(), 1U);
    EXPECT_EQ(none.find("Default"), CollisionLayer{0});
    EXPECT_EQ(none.find(""), CollisionLayer{0});

    const Result<CollisionLayers> made = CollisionLayers::create({{.name = "Ships", .ignores = {}},
                                                                  {.name = "Shots", .ignores = {"Shots", "Default"}},
                                                                  {.name = "Ghosts", .ignores = {"Ships"}}});
    ASSERT_TRUE(made) << made.error().message;
    EXPECT_EQ(made->count(), 4U);
    EXPECT_EQ(made->find("Shots"), CollisionLayer{2});
    EXPECT_FALSE(made->find("shots")) << "names are exact";
    const auto collide = [&made](std::uint32_t a, std::uint32_t b)
    {
        EXPECT_EQ((made->masks().at(a) >> b) & 1U, (made->masks().at(b) >> a) & 1U) << a << " and " << b;
        return ((made->masks().at(a) >> b) & 1U) != 0;
    };
    EXPECT_TRUE(collide(0, 1));
    EXPECT_FALSE(collide(0, 2));
    EXPECT_FALSE(collide(2, 2)) << "shots pass through shots";
    EXPECT_TRUE(collide(1, 2));
    EXPECT_FALSE(collide(1, 3)) << "named by the other one only";

    const auto refused = [](const std::vector<CollisionLayerDesc>& layers, const std::string& why)
    {
        const Result<CollisionLayers> bad = CollisionLayers::create(layers);
        ASSERT_FALSE(bad) << why;
        EXPECT_NE(bad.error().message.find(why), std::string::npos) << bad.error().message;
    };
    refused({{.name = "", .ignores = {}}}, "needs a name");
    refused({{.name = "Default", .ignores = {}}}, "already");
    refused({{.name = "A", .ignores = {}}, {.name = "A", .ignores = {}}}, "already");
    refused({{.name = "A", .ignores = {"B"}}}, "which there isn't");
    std::vector<CollisionLayerDesc> many;
    for (std::uint32_t i = 1; i < c_maxCollisionLayers; ++i)
    {
        many.push_back({.name = std::format("L{}", i), .ignores = {}});
    }
    EXPECT_TRUE(CollisionLayers::create(many));
    many.push_back({.name = "One more", .ignores = {}});
    refused(many, "not more");
}
