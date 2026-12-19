/// @file
/// @brief Tests for the shadow atlas's squares, without a GPU (#302).

#include <Meow2/Graphics/Renderer/ShadowAtlas.h>
#include <Meow2/Math/Random.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace
{
using namespace Meow2::Renderer;

constexpr ShadowAtlasSettings c_small{.size = 1024, .minTile = 128, .maxTile = 512, .maxFaces = 64};

/// @brief Every square the requests got is inside the atlas and overlaps no other.
void expectNoOverlap(const ShadowAtlas& atlas, const std::vector<ShadowRequest>& requests)
{
    std::vector<ShadowTile> tiles;
    for (const ShadowRequest& request : requests)
    {
        if (const ShadowPlacement* placed = atlas.find(request.key))
        {
            EXPECT_EQ(placed->faces, request.faces);
            tiles.insert(tiles.end(), placed->tiles.begin(), placed->tiles.begin() + placed->faces);
        }
    }
    for (std::size_t i = 0; i < tiles.size(); ++i)
    {
        EXPECT_LE(tiles[i].x + tiles[i].size, atlas.settings().size);
        EXPECT_LE(tiles[i].y + tiles[i].size, atlas.settings().size);
        for (std::size_t j = i + 1; j < tiles.size(); ++j)
        {
            const bool apart = tiles[i].x + tiles[i].size <= tiles[j].x || tiles[j].x + tiles[j].size <= tiles[i].x ||
                               tiles[i].y + tiles[i].size <= tiles[j].y || tiles[j].y + tiles[j].size <= tiles[i].y;
            EXPECT_TRUE(apart) << i << " and " << j;
        }
    }
}
} // namespace

TEST(ShadowAtlas, GivesTheSizeAskedFor)
{
    ShadowAtlas atlas(c_small);
    const std::vector<ShadowRequest> requests{{.key = 1, .size = 300}, {.key = 2, .faces = 6, .size = 10}};
    EXPECT_EQ(atlas.update(requests), 0U);
    ASSERT_NE(atlas.find(1), nullptr);
    EXPECT_EQ(atlas.find(1)->tiles[0].size, 512U) << "rounded up to a power of two";
    ASSERT_NE(atlas.find(2), nullptr);
    EXPECT_EQ(atlas.find(2)->tiles[5].size, 128U) << "at least the smallest";
    EXPECT_EQ(atlas.find(3), nullptr);
    expectNoOverlap(atlas, requests);
}

TEST(ShadowAtlas, KeepsALightWhereItIs)
{
    ShadowAtlas atlas(c_small);
    std::vector<ShadowRequest> requests{{.key = 1, .size = 512}, {.key = 2, .size = 256}};
    atlas.update(requests);
    const ShadowTile first = atlas.find(1)->tiles[0];
    const ShadowTile second = atlas.find(2)->tiles[0];
    requests.push_back({.key = 3, .size = 256, .importance = 9.0F});
    requests[0].size = 200; // one size down: kept as it is
    atlas.update(requests);
    EXPECT_EQ(atlas.find(1)->tiles[0], first);
    EXPECT_EQ(atlas.find(2)->tiles[0], second);
    atlas.update({}); // out of view: kept while there's room
    ASSERT_NE(atlas.find(1), nullptr);
    EXPECT_EQ(atlas.find(1)->tiles[0], first);
    requests[0].size = 100; // two sizes down: made smaller
    atlas.update(requests);
    EXPECT_EQ(atlas.find(1)->tiles[0].size, 128U);
}

TEST(ShadowAtlas, ShrinksThenDropsTheLeastImportant)
{
    ShadowAtlas atlas(c_small);
    std::vector<ShadowRequest> requests;
    for (std::uint64_t key = 1; key <= 5; ++key)
    {
        requests.push_back({.key = key, .size = 512, .importance = static_cast<float>(key)});
    }
    EXPECT_EQ(atlas.update(requests), 0U) << "four 512 squares fill it: smaller ones fit all five";
    EXPECT_EQ(atlas.find(5)->tiles[0].size, 512U) << "the most important stays sharp";
    EXPECT_EQ(atlas.find(1)->tiles[0].size, 256U);
    expectNoOverlap(atlas, requests);

    // 70 lights, at most 64 maps: the six least important go.
    requests.clear();
    for (std::uint64_t key = 1; key <= 70; ++key)
    {
        requests.push_back({.key = key, .size = 512, .importance = static_cast<float>(key)});
    }
    EXPECT_EQ(atlas.update(requests), 6U);
    EXPECT_EQ(atlas.find(6), nullptr);
    ASSERT_NE(atlas.find(7), nullptr);
    EXPECT_EQ(atlas.find(70)->tiles[0].size, 128U);
    expectNoOverlap(atlas, requests);
}

TEST(ShadowAtlas, NeverOverlapsWhateverIsAsked)
{
    ShadowAtlas atlas(c_small);
    Meow2::Math::Random random(7);
    for (int frame = 0; frame < 500; ++frame)
    {
        std::vector<ShadowRequest> requests;
        for (std::uint64_t key = 1; key <= 24; ++key)
        {
            if (random.nextFloat() < 0.5F)
            {
                requests.push_back({.key = key,
                                    .faces = key % 3 == 0 ? 6U : 1U,
                                    .size = 64U << static_cast<std::uint32_t>(random.nextFloat() * 3.99F),
                                    .importance = random.nextFloat()});
            }
        }
        const std::uint32_t dropped = atlas.update(requests);
        std::uint32_t missing = 0;
        for (const ShadowRequest& request : requests)
        {
            missing += atlas.find(request.key) == nullptr ? 1U : 0U;
        }
        ASSERT_EQ(dropped, missing);
        expectNoOverlap(atlas, requests);
        ASSERT_FALSE(HasFailure()) << "frame " << frame;
    }
}
