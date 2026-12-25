#pragma once

/// @file
/// @brief NavMesh's state with Recast and Detour, shared by NavMeshRecast.cpp and NavCrowdRecast.cpp.

#include <Meow2/Navigation/NavMesh.h>

#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>

#include <compare>
#include <map>
#include <memory>
#include <vector>

namespace Meow2::Navigation
{
/// @brief Frees Detour's objects, which come from its own functions.
struct DetourDeleter
{
    /// @brief Frees a mesh.
    void operator()(dtNavMesh* mesh) const
    {
        dtFreeNavMesh(mesh);
    }

    /// @brief Frees a query.
    void operator()(dtNavMeshQuery* query) const
    {
        dtFreeNavMeshQuery(query);
    }
};

/// @brief A tile's place in the grid; the tile at (0, 0) begins at the world's origin. Plain data.
struct TileKey
{
    std::int32_t z = 0; ///< Row, along world Z.
    std::int32_t x = 0; ///< Column, along world X.

    /// @brief By row, then column: the order tiles are built, added and saved in.
    friend auto operator<=>(const TileKey&, const TileKey&) = default;
};

/// @brief The polygon flag paths may use; a closed connection has none.
inline constexpr unsigned short c_walkFlag = 1;

/// @brief Tells Recast and Detour to use the engine's memory tracking and asserts; does it once per process.
void installRecastHooks();

/// @brief The tiles as built, and Detour's mesh made of copies of them.
///
/// The originals are kept because Detour writes links between tiles into its copies: saving those would give other
/// bytes after every rebuild, and a mesh that must grow is put together again from the originals.
struct NavMesh::Impl
{
    NavMeshSettings settings;                             ///< As given.
    std::uint64_t sourceHash = 0;                         ///< navSourceHash() of the last build.
    std::vector<NavConnection> connections;               ///< As given, `enabled` as last set.
    std::map<TileKey, std::vector<unsigned char>> tiles;  ///< Detour's tile data, untouched, by place.
    std::unique_ptr<dtNavMesh, DetourDeleter> mesh;       ///< Made of copies of `tiles`.
    std::unique_ptr<dtNavMeshQuery, DetourDeleter> query; ///< Over `mesh`.
    dtQueryFilter filter;                                 ///< Skips closed connections.
    std::uint32_t generation = 0;                         ///< Goes up when `mesh` is replaced: crowds start again.

    /// @brief Puts `mesh` and `query` together from `tiles`, with room to grow.
    Result<void> assemble();

    /// @brief Adds a copy of a tile to `mesh`. False when it doesn't fit (assemble() again).
    bool addTile(const TileKey& key, const std::vector<unsigned char>& data);

    /// @brief Writes every connection's `enabled` into the mesh's polygons.
    void applyConnections();

    /// @brief The polygon at or near a position and the point on it; 0 when there's none.
    /// @param reach As in nearestPoint().
    dtPolyRef nearest(const Math::Vec3& position, float reach, Math::Vec3& point) const;
};
} // namespace Meow2::Navigation
