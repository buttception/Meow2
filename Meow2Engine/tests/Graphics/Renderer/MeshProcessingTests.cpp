/// @file
/// @brief Mesh optimisation and meshlets (MeshProcessing.h), on the CPU.

#include <Meow2/Graphics/Renderer/MeshProcessing.h>
#include <Meow2/Math/Packing.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
/// @brief A 2 × 2 grid of `cells` × `cells` quads facing -Z, each quad with its own four vertices (so merging
///        identical ones has work to do), its triangles in a scrambled order (so the cache order has work to do).
MeshData scrambledGrid(std::uint32_t cells)
{
    std::vector<Math::Vec3> positions;
    std::vector<Math::Vec3> normals;
    std::vector<Math::Vec2> uvs;
    std::vector<std::uint32_t> indices;
    const auto point = [cells](std::uint32_t x, std::uint32_t y)
    {
        return Math::Vec3{static_cast<float>(x) / static_cast<float>(cells) * 2.0F - 1.0F,
                          static_cast<float>(y) / static_cast<float>(cells) * 2.0F - 1.0F, 0.0F};
    };
    for (std::uint32_t y = 0; y < cells; ++y)
    {
        for (std::uint32_t x = 0; x < cells; ++x)
        {
            const auto base = static_cast<std::uint32_t>(positions.size());
            for (const auto& [dx, dy] : {std::pair{0U, 0U}, std::pair{0U, 1U}, std::pair{1U, 1U}, std::pair{1U, 0U}})
            {
                positions.push_back(point(x + dx, y + dy));
                normals.push_back({0.0F, 0.0F, -1.0F});
                uvs.push_back({0.0F, 0.0F}); // the same everywhere, so corners shared by quads are identical
            }
            indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
    }
    // A fixed scramble of the triangles: every 7th one, wrapping around (7 doesn't divide the count).
    const std::size_t triangles = indices.size() / 3;
    std::vector<std::uint32_t> scrambled;
    scrambled.reserve(indices.size());
    for (std::size_t i = 0; i < triangles; ++i)
    {
        const std::size_t t = (i * 7) % triangles;
        scrambled.insert(scrambled.end(), {indices[t * 3], indices[t * 3 + 1], indices[t * 3 + 2]});
    }
    return makeMesh({.positions = positions, .normals = normals, .uvs = uvs, .indices = scrambled},
                    {.center = {0.0F, 0.0F, 0.0F}, .extents = {1.0F, 1.0F, 0.01F}});
}

/// @brief A triangle by its vertices' contents, starting at the smallest so the winding is kept but the starting
///        corner doesn't matter.
using TriangleKey = std::array<std::array<std::uint32_t, 6>, 3>;

std::array<std::uint32_t, 6> contents(const Shader::PackedVertex& vertex)
{
    std::array<std::uint32_t, 6> words{};
    std::memcpy(words.data(), &vertex, sizeof(vertex));
    return words;
}

std::vector<TriangleKey> triangleKeys(const MeshData& mesh)
{
    std::vector<TriangleKey> keys;
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
    {
        TriangleKey key{contents(mesh.vertices[mesh.indices[t]]), contents(mesh.vertices[mesh.indices[t + 1]]),
                        contents(mesh.vertices[mesh.indices[t + 2]])};
        std::rotate(key.begin(), std::min_element(key.begin(), key.end()), key.end());
        keys.push_back(key);
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

/// @brief A position as the shaders decode it.
Math::Vec3 positionOf(const MeshData& mesh, std::uint32_t vertex)
{
    const Shader::PackedVertex& packed = mesh.vertices[vertex];
    const Math::QuantizedPosition quantized{{static_cast<std::uint16_t>(packed.xy & 0xFFFFU),
                                             static_cast<std::uint16_t>(packed.xy >> 16U),
                                             static_cast<std::uint16_t>(packed.z & 0xFFFFU)}};
    return Math::dequantizePosition(quantized, mesh.bounds);
}
} // namespace

TEST(MeshProcessing, OptimizeKeepsTriangles)
{
    MeshData mesh = scrambledGrid(16);
    const std::vector<TriangleKey> before = triangleKeys(mesh);
    const std::size_t vertices = mesh.vertices.size();

    optimizeMesh(mesh);

    EXPECT_EQ(triangleKeys(mesh), before) << "the same triangles, each wound the same way";
    EXPECT_EQ(mesh.vertices.size(), std::size_t{17 * 17}) << "corners shared by quads became one vertex";
    EXPECT_LT(mesh.vertices.size(), vertices);
}

TEST(MeshProcessing, OptimizeImprovesVertexCache)
{
    MeshData mesh = scrambledGrid(32);
    optimizeMesh(mesh); // merges the duplicates, so the comparison below is only about order

    // Scrambled again: the triangles of the optimised mesh, every 7th one.
    MeshData scrambled = mesh;
    const std::size_t triangles = mesh.indices.size() / 3;
    for (std::size_t i = 0; i < triangles; ++i)
    {
        const std::size_t t = (i * 7) % triangles;
        std::copy_n(mesh.indices.begin() + static_cast<std::ptrdiff_t>(t * 3), 3,
                    scrambled.indices.begin() + static_cast<std::ptrdiff_t>(i * 3));
    }
    const float worse = vertexCacheMissRatio(scrambled);
    const float better = vertexCacheMissRatio(mesh);
    EXPECT_LT(better, worse * 0.75F);
    EXPECT_LT(better, 1.0F) << "well under one new vertex per triangle on a grid";
}

TEST(MeshProcessing, MeshletsCoverEveryTriangleOnce)
{
    MeshData mesh = scrambledGrid(32);
    optimizeMesh(mesh);
    buildMeshlets(mesh);
    ASSERT_FALSE(mesh.meshlets.empty());

    // Every triangle of the meshlets, back in mesh vertex indices, sorted by corner so it can be compared.
    std::vector<std::array<std::uint32_t, 3>> fromMeshlets;
    for (const Shader::Meshlet& meshlet : mesh.meshlets)
    {
        for (std::uint32_t t = 0; t < meshlet.triangleCount; ++t)
        {
            const std::uint32_t packed = mesh.meshletTriangles[meshlet.firstTriangle + t];
            std::array<std::uint32_t, 3> triangle{};
            for (std::uint32_t c = 0; c < 3; ++c)
            {
                const std::uint32_t local = (packed >> (c * 8U)) & 0xFFU;
                ASSERT_LT(local, meshlet.vertexCount);
                triangle[c] = mesh.meshletVertices[meshlet.firstVertex + local];
            }
            std::rotate(triangle.begin(), std::min_element(triangle.begin(), triangle.end()), triangle.end());
            fromMeshlets.push_back(triangle);
        }
    }
    std::vector<std::array<std::uint32_t, 3>> fromIndices;
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
    {
        std::array<std::uint32_t, 3> triangle{mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
        std::rotate(triangle.begin(), std::min_element(triangle.begin(), triangle.end()), triangle.end());
        fromIndices.push_back(triangle);
    }
    std::sort(fromMeshlets.begin(), fromMeshlets.end());
    std::sort(fromIndices.begin(), fromIndices.end());
    EXPECT_EQ(fromMeshlets, fromIndices) << "each triangle once, wound the same way";
}

TEST(MeshProcessing, MeshletsRespectLimits)
{
    MeshData mesh = scrambledGrid(48);
    optimizeMesh(mesh);
    buildMeshlets(mesh);
    ASSERT_FALSE(mesh.meshlets.empty());
    for (const Shader::Meshlet& meshlet : mesh.meshlets)
    {
        EXPECT_GT(meshlet.vertexCount, 0U);
        EXPECT_LE(meshlet.vertexCount, MEOW2_MESHLET_MAX_VERTICES);
        EXPECT_GT(meshlet.triangleCount, 0U);
        EXPECT_LE(meshlet.triangleCount, MEOW2_MESHLET_MAX_TRIANGLES);
        // The sphere holds every vertex (with a little slack for rounding).
        for (std::uint32_t v = 0; v < meshlet.vertexCount; ++v)
        {
            const Math::Vec3 p = positionOf(mesh, mesh.meshletVertices[meshlet.firstVertex + v]);
            const float dx = p.x - meshlet.sphere.x;
            const float dy = p.y - meshlet.sphere.y;
            const float dz = p.z - meshlet.sphere.z;
            EXPECT_LE(std::sqrt(dx * dx + dy * dy + dz * dz), meshlet.sphere.w * 1.001F + 1e-5F);
        }
        // A flat grid facing -Z: every normal is -Z, so the cone of directions it can be culled from is a whole
        // half-space: cutoff sin(0) = 0.
        EXPECT_NEAR(meshlet.cone.z, -1.0F, 1e-3F);
        EXPECT_NEAR(meshlet.cone.w, 0.0F, 1e-3F);
    }
    // Most meshlets are full: 48 × 48 × 2 triangles in not many more than the fewest that could hold them.
    const std::size_t fewest =
        (mesh.indices.size() / 3 + MEOW2_MESHLET_MAX_TRIANGLES - 1) / MEOW2_MESHLET_MAX_TRIANGLES;
    EXPECT_LT(mesh.meshlets.size(), fewest * 2);
}

TEST(MeshProcessing, EmptyMeshHasNoMeshlets)
{
    MeshData mesh;
    optimizeMesh(mesh);
    buildMeshlets(mesh);
    EXPECT_TRUE(mesh.meshlets.empty());
    EXPECT_EQ(vertexCacheMissRatio(mesh), 0.0F);
}

// Joints, weights and morph deltas move with their vertex, and two vertices that only differ in them stay two.
TEST(MeshProcessing, OptimizeKeepsInfluencesAndMorphsWithTheirVertices)
{
    MeshData mesh = scrambledGrid(8);
    mesh.morphs.resize(2);
    const auto tagOf = [](const MeshData& of, std::uint32_t vertex)
    {
        return of.vertices[vertex].xy ^ 0x5A5A5A5AU;
    };
    for (std::uint32_t i = 0; i < mesh.vertices.size(); ++i)
    {
        mesh.influences.push_back({.joints01 = tagOf(mesh, i), .joints23 = 0, .weights01 = 0xFFFFU, .weights23 = 0});
        mesh.morphs[0].emplace_back().normalXy = tagOf(mesh, i);
        mesh.morphs[1].emplace_back().tangentYz = tagOf(mesh, i);
    }
    // One corner follows another joint than its twins do.
    std::uint32_t odd = 0;
    while (std::count_if(mesh.vertices.begin(), mesh.vertices.end(), [&](const Shader::PackedVertex& other)
                         { return contents(other) == contents(mesh.vertices[odd]); }) < 2)
    {
        ++odd;
    }
    mesh.influences[odd].joints23 = 7;
    const std::vector<TriangleKey> before = triangleKeys(mesh);

    optimizeMesh(mesh);

    EXPECT_EQ(triangleKeys(mesh), before);
    EXPECT_EQ(mesh.vertices.size(), std::size_t{9 * 9 + 1});
    ASSERT_EQ(mesh.influences.size(), mesh.vertices.size());
    ASSERT_EQ(mesh.morphs[0].size(), mesh.vertices.size());
    ASSERT_EQ(mesh.morphs[1].size(), mesh.vertices.size());
    std::size_t odds = 0;
    for (std::uint32_t i = 0; i < mesh.vertices.size(); ++i)
    {
        EXPECT_EQ(mesh.influences[i].joints01, tagOf(mesh, i));
        EXPECT_EQ(mesh.morphs[0][i].normalXy, tagOf(mesh, i));
        EXPECT_EQ(mesh.morphs[1][i].tangentYz, tagOf(mesh, i));
        odds += mesh.influences[i].joints23 == 7 ? 1U : 0U;
    }
    EXPECT_EQ(odds, 1U);
}

namespace
{
/// @brief A closed bumpy sphere, its poles and seam sharing vertices where they can.
MeshData bumpySphere(std::uint32_t rings, std::uint32_t segments)
{
    std::vector<Math::Vec3> positions;
    std::vector<Math::Vec3> normals;
    std::vector<Math::Vec2> uvs;
    std::vector<std::uint32_t> indices;
    for (std::uint32_t r = 0; r <= rings; ++r)
    {
        const float theta = Math::c_pi * static_cast<float>(r) / static_cast<float>(rings);
        for (std::uint32_t c = 0; c <= segments; ++c)
        {
            const float phi = 2.0F * Math::c_pi * static_cast<float>(c) / static_cast<float>(segments);
            const Math::Vec3 out{std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
            const float reach = 0.95F + 0.03F * std::sin(3.0F * phi) * std::sin(theta);
            positions.push_back({out.x * reach, out.y * reach, out.z * reach});
            normals.push_back(out);
            uvs.push_back({static_cast<float>(c) / static_cast<float>(segments),
                           static_cast<float>(r) / static_cast<float>(rings)});
        }
    }
    for (std::uint32_t r = 0; r < rings; ++r)
    {
        for (std::uint32_t c = 0; c < segments; ++c)
        {
            const std::uint32_t a = r * (segments + 1) + c;
            const std::uint32_t b = a + segments + 1;
            indices.insert(indices.end(), {a, b, b + 1, a, b + 1, a + 1});
        }
    }
    return makeMesh({.positions = positions, .normals = normals, .uvs = uvs, .indices = indices},
                    {.center = {0.0F, 0.0F, 0.0F}, .extents = {1.0F, 1.0F, 1.0F}});
}

/// @brief How many triangles a run of meshlets holds.
std::size_t trianglesOf(const MeshData& mesh, std::size_t first, std::size_t count)
{
    std::size_t triangles = 0;
    for (std::size_t i = first; i < first + count; ++i)
    {
        triangles += mesh.meshlets[i].triangleCount;
    }
    return triangles;
}
} // namespace

// given a detailed mesh, when levels are built, then each has fewer triangles and a larger error than the one before,
// uses the mesh's own vertices, stays within its error of the surface, and has meshlets of its own
TEST(MeshProcessing, BuildsLevels)
{
    MeshData mesh = bumpySphere(48, 96);
    optimizeMesh(mesh);
    const std::vector<std::uint32_t> full = mesh.indices;
    buildLevels(mesh);
    buildMeshlets(mesh);
    EXPECT_EQ(mesh.indices, full) << "the full mesh is untouched";
    ASSERT_EQ(mesh.levels.size(), MEOW2_MESH_LEVELS);
    std::size_t triangles = full.size() / 3;
    float error = 0.0F;
    std::size_t meshlets = mesh.levels.front().firstMeshlet;
    EXPECT_EQ(trianglesOf(mesh, 0, meshlets), triangles);
    for (const MeshLevel& level : mesh.levels)
    {
        ASSERT_EQ(level.indices.size() % 3, 0U);
        EXPECT_LT(level.indices.size() / 3, triangles);
        EXPECT_GT(level.indices.size(), 0U);
        EXPECT_GE(level.error, error);
        EXPECT_GT(level.error, 0.0F);
        EXPECT_LT(level.error, 0.2F);
        triangles = level.indices.size() / 3;
        error = level.error;
        for (std::size_t t = 0; t < level.indices.size(); t += 3)
        {
            Math::Vec3 middle{};
            for (std::size_t c = 0; c < 3; ++c)
            {
                ASSERT_LT(level.indices[t + c], mesh.vertices.size());
                const Math::Vec3 at = positionOf(mesh, level.indices[t + c]);
                middle = {middle.x + at.x / 3.0F, middle.y + at.y / 3.0F, middle.z + at.z / 3.0F};
            }
            const float reach = std::sqrt(middle.x * middle.x + middle.y * middle.y + middle.z * middle.z);
            EXPECT_GT(reach, 0.92F - 3.0F * level.error); // the error is an average, not a hard limit
            EXPECT_LT(reach, 0.98F + 3.0F * level.error);
        }
        EXPECT_EQ(level.firstMeshlet, meshlets);
        EXPECT_EQ(trianglesOf(mesh, level.firstMeshlet, level.meshletCount), triangles);
        meshlets += level.meshletCount;
    }
    EXPECT_EQ(meshlets, mesh.meshlets.size());
    EXPECT_LT(mesh.levels.back().indices.size() * 10, full.size()) << "the last is much simpler";

    optimizeMesh(mesh);
    EXPECT_TRUE(mesh.levels.empty()) << "vertices moved, so the old levels are gone";
}

// given a cube or a mesh with too many morph targets, when levels are built, then there are none; the edge of an open
// mesh stays where it was
TEST(MeshProcessing, KeepsSimpleMeshes)
{
    MeshData small = scrambledGrid(4);
    buildLevels(small);
    EXPECT_TRUE(small.levels.empty());

    MeshData empty;
    buildLevels(empty);
    EXPECT_TRUE(empty.levels.empty());

    MeshData face = bumpySphere(16, 32);
    face.morphs.assign(40, std::vector<Shader::MorphDelta>(face.vertices.size()));
    buildLevels(face);
    EXPECT_TRUE(face.levels.empty());

    MeshData grid = scrambledGrid(32);
    optimizeMesh(grid);
    buildLevels(grid);
    ASSERT_FALSE(grid.levels.empty()) << "flat: it needs few triangles inside";
    const auto onEdge = [&grid](const std::vector<std::uint32_t>& indices)
    {
        std::vector<std::uint32_t> edge;
        for (const std::uint32_t index : indices)
        {
            const Math::Vec3 at = positionOf(grid, index);
            if (std::max(std::abs(at.x), std::abs(at.y)) > 0.999F)
            {
                edge.push_back(index);
            }
        }
        std::sort(edge.begin(), edge.end());
        edge.erase(std::unique(edge.begin(), edge.end()), edge.end());
        return edge;
    };
    EXPECT_EQ(onEdge(grid.levels.front().indices), onEdge(grid.indices));
}
} // namespace Meow2::Renderer
