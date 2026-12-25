/// @file
/// @brief Mesh optimisation and meshlets (meshoptimizer): what a mesh goes through between import and the GPU.

#pragma once

#include <Meow2/Graphics/Renderer/GpuScene.h>

namespace Meow2::Renderer
{
/// @brief Reorders a mesh for the GPU, keeping every triangle: merges identical vertices, orders triangles so
///        vertices are reused while the GPU's post-transform cache still holds them, then so near triangles come
///        first where that costs little reuse (less overdraw), and finally orders vertices by first use (fewer cache
///        misses fetching them).
///
/// Done once, at import: the result draws the same, faster. Any meshlets and levels are cleared, since they name the
/// old order; buildLevels() and buildMeshlets() make them again.
/// @param mesh [in,out] The mesh. Indices are three per triangle.
/// @pre `mesh.indices.size()` is a multiple of 3 (asserted).
/// @par Thread safety
/// Safe on separate meshes from several threads.
void optimizeMesh(MeshData& mesh);

/// @brief Makes simpler versions of a mesh (levels of detail) for when it's small on screen: up to MEOW2_MESH_LEVELS,
///        each aiming at about a third of the triangles of the one before.
///
/// They use the mesh's own vertices, so they cost only indices and bend with it. Normals, texture coordinates, colours
/// and, in a mesh that bends, joints and morph targets count as much as the shape. Edges where the surface ends stay
/// as they are, so parts of a model that meet there still do. A mesh that's simple already, or that can't lose
/// triangles without looking wrong, gets fewer levels or none.
/// @param mesh [in,out] The mesh; its `levels` are replaced and its meshlets cleared.
/// @pre `mesh.indices.size()` is a multiple of 3 (asserted). Call after optimizeMesh() and before buildMeshlets().
/// @par Thread safety
/// Safe on separate meshes from several threads.
void buildLevels(MeshData& mesh);

/// @brief Splits a mesh into meshlets: clusters of at most MEOW2_MESHLET_MAX_VERTICES vertices and
///        MEOW2_MESHLET_MAX_TRIANGLES triangles, each with a bounding sphere and a cone around its triangles' normals,
///        for the meshlet path's culling (GpuScene).
///
/// Every triangle lands in exactly one meshlet; each level of detail has its own, after the full mesh's. Clusters are
/// grown from neighbouring triangles, trading a little size for tighter cones, so more of them can be culled when they
/// face away.
/// @param mesh [in,out] The mesh; its `meshlets`, `meshletVertices` and `meshletTriangles` are replaced, and each
///        level's range of them set.
/// @pre `mesh.indices.size()` is a multiple of 3 (asserted).
/// @par Thread safety
/// Safe on separate meshes from several threads.
void buildMeshlets(MeshData& mesh);

/// @brief The average number of vertices the GPU transforms per triangle, with a post-transform cache of 16 entries:
///        0.5 is ideal for a large grid, 3 means no reuse at all. For tests and statistics.
/// @param mesh The mesh.
/// @return The ratio (ACMR); 0 for a mesh without triangles.
[[nodiscard]] float vertexCacheMissRatio(const MeshData& mesh);
} // namespace Meow2::Renderer
