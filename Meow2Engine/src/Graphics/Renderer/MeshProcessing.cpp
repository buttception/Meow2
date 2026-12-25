/// @file
/// @brief Mesh optimisation and meshlets, through meshoptimizer.

#include "Meow2/Graphics/Renderer/MeshProcessing.h"

#include "Meow2/Core/Assert.h"
#include "Meow2/Core/Memory/MemTag.h"
#include "Meow2/Math/Packing.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
/// @brief How far overdraw ordering may worsen vertex reuse: 5 %, meshoptimizer's suggestion.
constexpr float c_overdrawThreshold = 1.05F;

/// @brief How much the clusterizer favours tight normal cones over full clusters; meshoptimizer suggests 0.25 when
///        the cones are used for culling.
constexpr float c_coneWeight = 0.25F;

/// @brief Post-transform cache size for vertexCacheMissRatio(): a common figure for desktop GPUs.
constexpr unsigned c_cacheSize = 16;

/// @brief The mesh's positions as floats, three per vertex, decoded from the packed vertices exactly as the shaders
///        decode them (GpuDriven.hlsl's unpackPosition()).
/// @param mesh The mesh.
/// @return x, y, z of each vertex.
std::vector<float> positions(const MeshData& mesh)
{
    std::vector<float> out;
    out.reserve(mesh.vertices.size() * 3);
    for (const Shader::PackedVertex& vertex : mesh.vertices)
    {
        const Math::QuantizedPosition quantized{{static_cast<std::uint16_t>(vertex.xy & 0xFFFFU),
                                                 static_cast<std::uint16_t>(vertex.xy >> 16U),
                                                 static_cast<std::uint16_t>(vertex.z & 0xFFFFU)}};
        const Math::Vec3 position = Math::dequantizePosition(quantized, mesh.bounds);
        out.push_back(position.x);
        out.push_back(position.y);
        out.push_back(position.z);
    }
    return out;
}

/// @brief Levels of detail aim at this share of the full mesh's triangles, one after the other.
constexpr std::array<float, MEOW2_MESH_LEVELS> c_levelShares{0.35F, 0.12F, 0.04F};

/// @brief Meshes with fewer triangles than this have no levels: a draw costs about as much as they do.
constexpr std::size_t c_minLevelTriangles = 128;

/// @brief A level must have at most this share of the triangles of the one before to be worth keeping.
constexpr float c_levelGain = 0.75F;

/// @brief The most a level may stray, as a share of the mesh's size.
constexpr float c_maxLevelError = 0.1F;

/// @brief Morph targets the simplifier looks at. A mesh with more has no levels.
constexpr std::size_t c_maxLevelMorphs = 6;

/// @brief How much the simplifier minds changing what a vertex carries beside its position.
constexpr float c_normalWeight = 0.5F;
constexpr float c_uvWeight = 0.5F;     ///< Texture coordinates.
constexpr float c_colorWeight = 0.25F; ///< Vertex colours.
constexpr float c_jointWeight = 1.0F;  ///< Which joints move it.
constexpr float c_morphWeight = 1.0F;  ///< Where morph targets move it, in shares of the mesh's size.

/// @brief A joint's place in a made-up 4D space, far from the others'. Mixed by a vertex's weights it says which joints
///        move the vertex in four numbers instead of one per joint, so an elbow keeps its triangles.
/// @param joint The joint.
/// @return -1 to 1 each.
std::array<float, 4> jointPlace(std::uint32_t joint)
{
    std::array<float, 4> place{};
    std::uint32_t bits = (joint + 1) * 2654435769U;
    for (float& value : place)
    {
        bits ^= bits >> 15U;
        bits *= 2246822519U;
        bits ^= bits >> 13U;
        value = static_cast<float>(bits & 0xFFFFU) / 32767.5F - 1.0F;
    }
    return place;
}

/// @brief What the simplifier should keep beside the shape.
struct LevelAttributes
{
    std::vector<float> values;  ///< `weights.size()` per vertex.
    std::vector<float> weights; ///< How much each counts.
};

/// @brief Gathers a mesh's normals, texture coordinates, colours, joints and morph targets as floats.
/// @param mesh The mesh.
/// @return Them.
LevelAttributes levelAttributes(const MeshData& mesh)
{
    LevelAttributes out;
    const auto add = [&out](std::size_t count, float weight)
    {
        out.weights.insert(out.weights.end(), count, weight);
    };
    add(3, c_normalWeight);
    add(2, c_uvWeight);
    add(3, c_colorWeight);
    add(mesh.influences.empty() ? 0 : 4, c_jointWeight);
    add(mesh.morphs.size() * 3, c_morphWeight);
    const Math::Vec3& extents = mesh.bounds.extents;
    const float size = std::max({extents.x, extents.y, extents.z, 1e-6F}) * 2.0F;
    out.values.reserve(mesh.vertices.size() * out.weights.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
    {
        const Shader::PackedVertex& vertex = mesh.vertices[i];
        const Math::Vec3 normal = Math::unpackOctahedral(vertex.normal);
        out.values.insert(out.values.end(), {normal.x, normal.y, normal.z});
        for (const std::uint32_t half : {vertex.uv & 0xFFFFU, vertex.uv >> 16U})
        {
            const float value = Math::fromHalf(static_cast<std::uint16_t>(half));
            out.values.push_back(std::isfinite(value) ? value : 0.0F);
        }
        for (const std::uint32_t shift : {0U, 8U, 16U})
        {
            out.values.push_back(Math::unpackUnorm8(static_cast<std::uint8_t>((vertex.color >> shift) & 0xFFU)));
        }
        if (!mesh.influences.empty())
        {
            const Shader::VertexInfluences& influence = mesh.influences[i];
            const std::array<std::uint32_t, 4> joints{influence.joints01 & 0xFFFFU, influence.joints01 >> 16U,
                                                      influence.joints23 & 0xFFFFU, influence.joints23 >> 16U};
            const std::array<std::uint32_t, 4> weights{influence.weights01 & 0xFFFFU, influence.weights01 >> 16U,
                                                       influence.weights23 & 0xFFFFU, influence.weights23 >> 16U};
            std::array<float, 4> mixed{};
            for (std::size_t j = 0; j < joints.size(); ++j)
            {
                const std::array<float, 4> place = jointPlace(joints[j]);
                for (std::size_t k = 0; k < mixed.size(); ++k)
                {
                    mixed[k] += place[k] * Math::unpackUnorm16(static_cast<std::uint16_t>(weights[j]));
                }
            }
            out.values.insert(out.values.end(), mixed.begin(), mixed.end());
        }
        for (const std::vector<Shader::MorphDelta>& target : mesh.morphs)
        {
            out.values.insert(out.values.end(), {target[i].x / size, target[i].y / size, target[i].z / size});
        }
    }
    return out;
}

/// @brief Moves every vertex, with its influences and morph deltas, to a new place, and the indices with them.
/// @param mesh  The mesh.
/// @param remap Each vertex's new index, or ~0 for one that's dropped.
/// @param count How many there are after.
void remapVertices(MeshData& mesh, const std::vector<unsigned>& remap, std::size_t count)
{
    const std::size_t before = mesh.vertices.size();
    const auto move = [&](auto& stream)
    {
        if (!stream.empty())
        {
            std::remove_reference_t<decltype(stream)> moved(count);
            meshopt_remapVertexBuffer(moved.data(), stream.data(), before, sizeof(stream[0]), remap.data());
            stream = std::move(moved);
        }
    };
    move(mesh.vertices);
    move(mesh.influences);
    for (std::vector<Shader::MorphDelta>& target : mesh.morphs)
    {
        move(target);
    }
    meshopt_remapIndexBuffer(mesh.indices.data(), mesh.indices.data(), mesh.indices.size(), remap.data());
}
/// @brief Clusters a list of triangles and adds the meshlets to the mesh's.
/// @param mesh    [in,out] The mesh.
/// @param indices Three per triangle; the full mesh's or a level's.
/// @param points  positions() of the mesh.
void addMeshlets(MeshData& mesh, std::span<const std::uint32_t> indices, const std::vector<float>& points)
{
    const std::size_t indexCount = indices.size();
    const std::size_t bound =
        meshopt_buildMeshletsBound(indexCount, MEOW2_MESHLET_MAX_VERTICES, MEOW2_MESHLET_MAX_TRIANGLES);
    std::vector<meshopt_Meshlet> clusters(bound);
    std::vector<unsigned> clusterVertices(indexCount); // at most one per index
    std::vector<unsigned char> clusterTriangles(indexCount);
    const std::size_t count = meshopt_buildMeshlets(
        clusters.data(), clusterVertices.data(), clusterTriangles.data(), indices.data(), indexCount, points.data(),
        mesh.vertices.size(), sizeof(float) * 3, MEOW2_MESHLET_MAX_VERTICES, MEOW2_MESHLET_MAX_TRIANGLES, c_coneWeight);

    mesh.meshlets.reserve(mesh.meshlets.size() + count);
    mesh.meshletTriangles.reserve(mesh.meshletTriangles.size() + indexCount / 3);
    for (std::size_t i = 0; i < count; ++i)
    {
        const meshopt_Meshlet& cluster = clusters[i];
        const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
            &clusterVertices[cluster.vertex_offset], &clusterTriangles[cluster.triangle_offset], cluster.triangle_count,
            points.data(), mesh.vertices.size(), sizeof(float) * 3);
        Shader::Meshlet meshlet{};
        meshlet.sphere = {bounds.center[0], bounds.center[1], bounds.center[2], bounds.radius};
        meshlet.cone = {bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2], bounds.cone_cutoff};
        meshlet.firstVertex = static_cast<std::uint32_t>(mesh.meshletVertices.size());
        meshlet.firstTriangle = static_cast<std::uint32_t>(mesh.meshletTriangles.size());
        meshlet.vertexCount = cluster.vertex_count;
        meshlet.triangleCount = cluster.triangle_count;
        mesh.meshletVertices.insert(mesh.meshletVertices.end(), clusterVertices.begin() + cluster.vertex_offset,
                                    clusterVertices.begin() + cluster.vertex_offset + cluster.vertex_count);
        // Three bytes per triangle in meshoptimizer; one uint here, so the mesh shader reads each with one load.
        for (std::uint32_t t = 0; t < cluster.triangle_count; ++t)
        {
            const unsigned char* corners = &clusterTriangles[cluster.triangle_offset + t * 3];
            mesh.meshletTriangles.push_back(std::uint32_t{corners[0]} | (std::uint32_t{corners[1]} << 8U) |
                                            (std::uint32_t{corners[2]} << 16U));
        }
        mesh.meshlets.push_back(meshlet);
    }
}
} // namespace

void optimizeMesh(MeshData& mesh)
{
    MEOW2_ASSERT(mesh.indices.size() % 3 == 0, "Three indices per triangle");
    // meshoptimizer allocates through operator new, which the engine's tracking counts under the current tag.
    const Memory::MemTagScope tag{Memory::MemTag::Renderer};
    mesh.meshlets.clear();
    mesh.meshletVertices.clear();
    mesh.meshletTriangles.clear();
    mesh.levels.clear();
    if (mesh.indices.empty() || mesh.vertices.empty())
    {
        return;
    }
    const std::size_t indexCount = mesh.indices.size();

    // Identical vertices become one (glTF files often repeat them), so the cache can see the reuse.
    // Two that look the same but follow other joints or morph differently stay two.
    std::vector<unsigned> remap(mesh.vertices.size());
    const auto same = [&mesh](unsigned a, unsigned b)
    {
        const auto equal = [a, b](const auto& stream)
        {
            return stream.empty() || std::memcmp(&stream[a], &stream[b], sizeof(stream[a])) == 0;
        };
        return equal(mesh.vertices) && equal(mesh.influences) && std::ranges::all_of(mesh.morphs, equal);
    };
    const std::size_t unique =
        mesh.influences.empty() && mesh.morphs.empty()
            ? meshopt_generateVertexRemap(remap.data(), mesh.indices.data(), indexCount, mesh.vertices.data(),
                                          mesh.vertices.size(), sizeof(Shader::PackedVertex))
            : meshopt_generateVertexRemapCustom(remap.data(), mesh.indices.data(), indexCount, positions(mesh).data(),
                                                mesh.vertices.size(), sizeof(float) * 3, same);
    remapVertices(mesh, remap, unique);

    meshopt_optimizeVertexCache(mesh.indices.data(), mesh.indices.data(), indexCount, mesh.vertices.size());
    const std::vector<float> points = positions(mesh);
    meshopt_optimizeOverdraw(mesh.indices.data(), mesh.indices.data(), indexCount, points.data(), mesh.vertices.size(),
                             sizeof(float) * 3, c_overdrawThreshold);
    // Last: it renumbers the vertices by first use, which the two above don't care about.
    remap.resize(mesh.vertices.size());
    const std::size_t used =
        meshopt_optimizeVertexFetchRemap(remap.data(), mesh.indices.data(), indexCount, mesh.vertices.size());
    remapVertices(mesh, remap, used);
}

void buildLevels(MeshData& mesh)
{
    MEOW2_ASSERT(mesh.indices.size() % 3 == 0, "Three indices per triangle");
    const Memory::MemTagScope tag{Memory::MemTag::Renderer};
    mesh.levels.clear();
    mesh.meshlets.clear();
    mesh.meshletVertices.clear();
    mesh.meshletTriangles.clear();
    if (mesh.indices.size() / 3 < c_minLevelTriangles || mesh.vertices.empty() || mesh.morphs.size() > c_maxLevelMorphs)
    {
        return;
    }
    const std::vector<float> points = positions(mesh);
    const LevelAttributes attributes = levelAttributes(mesh);
    const float size = meshopt_simplifyScale(points.data(), mesh.vertices.size(), sizeof(float) * 3);
    std::size_t before = mesh.indices.size();
    float worst = 0.0F;
    for (const float share : c_levelShares)
    {
        MeshLevel level;
        level.indices.resize(mesh.indices.size());
        const std::size_t target = static_cast<std::size_t>(static_cast<float>(mesh.indices.size() / 3) * share) * 3;
        float error = 0.0F;
        // From the full mesh each time, so errors don't add up.
        level.indices.resize(meshopt_simplifyWithAttributes(
            level.indices.data(), mesh.indices.data(), mesh.indices.size(), points.data(), mesh.vertices.size(),
            sizeof(float) * 3, attributes.values.data(), attributes.weights.size() * sizeof(float),
            attributes.weights.data(), attributes.weights.size(), nullptr, target, c_maxLevelError,
            meshopt_SimplifyLockBorder, &error));
        if (level.indices.empty() ||
            static_cast<float>(level.indices.size()) > static_cast<float>(before) * c_levelGain)
        {
            break; // it stopped short of the target; the next, simpler still, would too
        }
        meshopt_optimizeVertexCache(level.indices.data(), level.indices.data(), level.indices.size(),
                                    mesh.vertices.size());
        before = level.indices.size();
        worst = std::max({worst, error * size, size * 1e-6F}); // 0 would mean "as good as the full mesh, anywhere"
        level.error = worst;
        mesh.levels.push_back(std::move(level));
    }
}

void buildMeshlets(MeshData& mesh)
{
    MEOW2_ASSERT(mesh.indices.size() % 3 == 0, "Three indices per triangle");
    const Memory::MemTagScope tag{Memory::MemTag::Renderer};
    mesh.meshlets.clear();
    mesh.meshletVertices.clear();
    mesh.meshletTriangles.clear();
    if (mesh.indices.empty() || mesh.vertices.empty())
    {
        return;
    }
    const std::vector<float> points = positions(mesh);
    addMeshlets(mesh, mesh.indices, points);
    for (MeshLevel& level : mesh.levels)
    {
        level.firstMeshlet = static_cast<std::uint32_t>(mesh.meshlets.size());
        addMeshlets(mesh, level.indices, points);
        level.meshletCount = static_cast<std::uint32_t>(mesh.meshlets.size()) - level.firstMeshlet;
    }
}

float vertexCacheMissRatio(const MeshData& mesh)
{
    if (mesh.indices.size() < 3)
    {
        return 0.0F;
    }
    const Memory::MemTagScope tag{Memory::MemTag::Renderer};
    return meshopt_analyzeVertexCache(mesh.indices.data(), mesh.indices.size(), mesh.vertices.size(), c_cacheSize, 0, 0)
        .acmr;
}
} // namespace Meow2::Renderer
