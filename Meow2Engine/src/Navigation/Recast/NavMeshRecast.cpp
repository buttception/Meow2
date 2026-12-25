/// @file
/// @brief NavMesh on Recast (building) and Detour (paths).

#include "Navigation/Recast/NavMeshRecast.h"

#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Core/Memory/TrackingAllocator.h>
#include <Meow2/Core/Profiling/Profile.h>

#include <DetourAlloc.h>
#include <DetourAssert.h>
#include <DetourCommon.h>
#include <DetourNavMeshBuilder.h>
#include <Recast.h>
#include <RecastAlloc.h>
#include <RecastAssert.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <numbers>
#include <set>
#include <utility>

namespace Meow2::Navigation
{
namespace
{
/// @brief Cells along a tile's side.
constexpr int c_tileCells = 64;
/// @brief The most tiles a mesh may have. A polygon's 32-bit reference holds the tile, the polygon in it and at least
///        10 bits that tell a rebuilt tile from the old one, which leaves 22 bits for the first two.
constexpr std::uint32_t c_maxTiles = 1U << 14U;
/// @brief Bits for tile and polygon together (see c_maxTiles).
constexpr int c_referenceBits = 22;
/// @brief How many polygons a search may look at.
constexpr int c_searchNodes = 8192;
/// @brief The longest path, polygons and corners.
constexpr int c_maxPath = 2048;
/// @brief Vertices per polygon.
constexpr int c_polygonVertices = DT_VERTS_PER_POLYGON;

/// @brief Begins a saved mesh.
constexpr std::array<char, 8> c_magic{'M', '2', 'N', 'A', 'V', 'M', 'S', 'H'};
/// @brief The saved layout's version; also raise it when the way meshes are built changes.
constexpr std::uint32_t c_fileVersion = 1;

/// @brief The library's memory hint-free allocation, counted under MemTag::Navigation.
[[maybe_unused]] void* allocateTracked(std::size_t size)
{
    return Memory::globalTracker().allocateTagged(size, alignof(std::max_align_t), Memory::MemTag::Navigation);
}

[[maybe_unused]] void freeTracked(void* block)
{
    if (block != nullptr)
    {
        Memory::globalTracker().deallocateUnsized(block);
    }
}

[[maybe_unused]] void* recastAllocate(std::size_t size, rcAllocHint /*hint*/)
{
    return allocateTracked(size);
}

[[maybe_unused]] void* detourAllocate(std::size_t size, dtAllocHint /*hint*/)
{
    return allocateTracked(size);
}

/// @brief A failed assert inside the libraries, reported through ours.
[[maybe_unused]] void assertFailed(const char* expression, const char* file, int line)
{
    static_cast<void>(Detail::reportAssertFailure(
        AssertInfo{.expression = expression, .message = "", .file = file, .line = line, .function = "Recast"}));
}

/// @brief Frees Recast's objects.
struct RecastDeleter
{
    void operator()(rcHeightfield* p) const
    {
        rcFreeHeightField(p);
    }
    void operator()(rcCompactHeightfield* p) const
    {
        rcFreeCompactHeightfield(p);
    }
    void operator()(rcContourSet* p) const
    {
        rcFreeContourSet(p);
    }
    void operator()(rcPolyMesh* p) const
    {
        rcFreePolyMesh(p);
    }
    void operator()(rcPolyMeshDetail* p) const
    {
        rcFreePolyMeshDetail(p);
    }
};

/// @brief A Recast object that frees itself.
template <typename T>
using RecastPtr = std::unique_ptr<T, RecastDeleter>;

/// @brief The settings in cells, the same for every tile. Plain data.
struct BuildUnits
{
    float cell = 0.0F;       ///< Cell width, metres.
    float cellHeight = 0.0F; ///< Cell height, metres.
    int height = 0;          ///< The agent's height, cells.
    int climb = 0;           ///< Its step, cells.
    int radius = 0;          ///< Its radius, cells.
    int border = 0;          ///< Cells around a tile that are measured too, so its edge matches its neighbour's.
    float tileSize = 0.0F;   ///< A tile's width, metres.
};

BuildUnits unitsOf(const NavMeshSettings& settings)
{
    BuildUnits units;
    units.cell = settings.cellSize;
    units.cellHeight = settings.cellSize * 0.5F;
    units.height = std::max(3, static_cast<int>(std::ceil(settings.agentHeight / units.cellHeight)));
    units.climb = static_cast<int>(std::lround(settings.stepHeight / units.cellHeight));
    units.radius = static_cast<int>(std::ceil(settings.agentRadius / units.cell - 1e-3F));
    units.border = units.radius + 3;
    units.tileSize = units.cell * static_cast<float>(c_tileCells);
    return units;
}

Result<void> checkSettings(const NavMeshSettings& s)
{
    const auto bad = [](std::string_view what)
    {
        return fail(ErrorCode::InvalidArgument, std::format("navigation settings: {}", what));
    };
    // Written so that NaN fails too.
    if (!(s.cellSize >= 0.01F && s.cellSize <= 10.0F))
    {
        return bad("the cell size must be 0.01 to 10 metres");
    }
    if (!(s.agentRadius >= 0.0F && s.agentRadius <= s.cellSize * 48.0F))
    {
        return bad("the agent's radius must be 0 or more, and at most 48 cells");
    }
    if (!(s.agentHeight > 0.0F && s.agentHeight <= s.cellSize * 500.0F))
    {
        return bad("the agent's height must be more than 0, and at most 500 cells");
    }
    if (!(s.stepHeight >= 0.0F && s.stepHeight <= s.cellSize * 100.0F))
    {
        return bad("the step height must be 0 or more, and at most 100 cells");
    }
    if (!(s.maxSlope >= 0.0F && s.maxSlope <= 89.0F))
    {
        return bad("the steepest slope must be 0 to 89 degrees");
    }
    return {};
}

/// @brief A range of tiles. Plain data.
struct TileRange
{
    std::int64_t x0 = 0, z0 = 0, x1 = -1, z1 = -1; ///< First and last column and row.
};

/// @brief The tiles a box touches, those whose border it's in included.
TileRange tilesAround(const Math::Aabb& box, const BuildUnits& units)
{
    const Math::MinMax corners = Math::toMinMax(box);
    const float margin = static_cast<float>(units.border + 1) * units.cell;
    const auto tile = [&](float v)
    {
        // Clamped: a coordinate that isn't sensible mustn't overflow the conversion.
        return static_cast<std::int64_t>(std::clamp(std::floor(v / units.tileSize), -1e6F, 1e6F));
    };
    return {.x0 = tile(corners.min.x - margin),
            .z0 = tile(corners.min.z - margin),
            .x1 = tile(corners.max.x + margin),
            .z1 = tile(corners.max.z + margin)};
}

/// @brief The parts of the level a tile is made of: pieces, by index, in order.
using TilePieces = std::map<TileKey, std::vector<std::uint32_t>>;

/// @brief Which pieces each tile needs.
/// @param only When given, just these tiles.
Result<TilePieces> sortPieces(std::span<const NavPiece> pieces, const BuildUnits& units, const std::set<TileKey>* only)
{
    TilePieces tiles;
    for (std::uint32_t i = 0; i < pieces.size(); ++i)
    {
        if (pieces[i].indices.empty())
        {
            continue;
        }
        const TileRange range = tilesAround(pieces[i].bounds, units);
        if (only != nullptr)
        {
            for (const TileKey& key : *only)
            {
                if (key.x >= range.x0 && key.x <= range.x1 && key.z >= range.z0 && key.z <= range.z1)
                {
                    tiles[key].push_back(i);
                }
            }
            continue;
        }
        const std::int64_t count = (range.x1 - range.x0 + 1) * (range.z1 - range.z0 + 1);
        if (count + static_cast<std::int64_t>(tiles.size()) > std::int64_t{c_maxTiles} * 2)
        {
            return fail(
                ErrorCode::InvalidArgument,
                std::format("the level is too large for navigation cells of {} m; use larger cells", units.cell));
        }
        for (std::int64_t z = range.z0; z <= range.z1; ++z)
        {
            for (std::int64_t x = range.x0; x <= range.x1; ++x)
            {
                tiles[{.z = static_cast<std::int32_t>(z), .x = static_cast<std::int32_t>(x)}].push_back(i);
            }
        }
    }
    return tiles;
}

/// @brief The connections in the arrays Detour wants. Plain data.
struct ConnectionArrays
{
    std::vector<float> ends;
    std::vector<float> radii;
    std::vector<unsigned short> flags;
    std::vector<unsigned char> areas;
    std::vector<unsigned char> directions;
    std::vector<unsigned int> ids;
};

ConnectionArrays connectionArrays(std::span<const NavConnection> connections)
{
    ConnectionArrays arrays;
    for (std::uint32_t i = 0; i < connections.size(); ++i)
    {
        const NavConnection& c = connections[i];
        arrays.ends.insert(arrays.ends.end(), {c.start.x, c.start.y, c.start.z, c.end.x, c.end.y, c.end.z});
        arrays.radii.push_back(std::max(c.radius, 0.01F));
        arrays.flags.push_back(c_walkFlag); // closed ones are closed after loading, so saved tiles don't differ
        arrays.areas.push_back(0);
        arrays.directions.push_back(c.bidirectional ? DT_OFFMESH_CON_BIDIR : 0);
        arrays.ids.push_back(i);
    }
    return arrays;
}

/// @brief Builds one tile.
class TileBuilder
{
public:
    TileBuilder(const NavMeshSettings& settings, const BuildUnits& units, std::span<const NavPiece> pieces,
                const ConnectionArrays& connections)
        : m_settings(settings)
        , m_units(units)
        , m_pieces(pieces)
        , m_connections(connections)
    {
    }

    /// @brief The tile's data for Detour.
    /// @param key  Which tile.
    /// @param uses The pieces near it.
    /// @param data Set to the data; empty when nothing on it can be walked on.
    /// @return False when the library ran out of memory.
    bool build(const TileKey& key, std::span<const std::uint32_t> uses, std::vector<unsigned char>& data)
    {
        data.clear();
        const float border = static_cast<float>(m_units.border) * m_units.cell;
        const float left = static_cast<float>(key.x) * m_units.tileSize;
        const float near = static_cast<float>(key.z) * m_units.tileSize;
        m_min = {left - border, 0.0F, near - border};
        m_max = {left + m_units.tileSize + border, 0.0F, near + m_units.tileSize + border};
        if (!collectTriangles(uses))
        {
            return true;
        }
        const int size = c_tileCells + m_units.border * 2;
        RecastPtr<rcHeightfield> field{rcAllocHeightfield()};
        if (field == nullptr ||
            !rcCreateHeightfield(&m_context, *field, size, size, &m_min.x, &m_max.x, m_units.cell, m_units.cellHeight))
        {
            return false;
        }
        for (const Part& part : m_parts)
        {
            if (!(part.solid ? fillSolid(part, *field) : drawTriangles(part, *field)))
            {
                return false;
            }
        }
        return polygons(key, *field, left, near, data);
    }

private:
    /// @brief One piece's triangles near the tile: a range of m_corners. Plain data.
    struct Part
    {
        std::size_t first = 0; ///< The first triangle.
        std::size_t count = 0; ///< How many.
        bool solid = false;    ///< NavPiece::solid.
    };

    /// @brief Gathers the triangles near the tile, and the height range they need. False when there are none.
    bool collectTriangles(std::span<const std::uint32_t> uses)
    {
        m_corners.clear();
        m_areas.clear();
        m_parts.clear();
        float low = std::numeric_limits<float>::max();
        float high = std::numeric_limits<float>::lowest();
        const float walkableY = std::cos(m_settings.maxSlope * std::numbers::pi_v<float> / 180.0F);
        for (const std::uint32_t use : uses)
        {
            const NavPiece& piece = m_pieces[use];
            Part part{.first = m_areas.size(), .count = 0, .solid = piece.solid};
            for (std::size_t i = 0; i + 2 < piece.indices.size(); i += 3)
            {
                const Math::Vec3& a = piece.vertices[piece.indices[i]];
                const Math::Vec3& b = piece.vertices[piece.indices[i + 1]];
                const Math::Vec3& c = piece.vertices[piece.indices[i + 2]];
                if (std::max({a.x, b.x, c.x}) < m_min.x || std::min({a.x, b.x, c.x}) > m_max.x ||
                    std::max({a.z, b.z, c.z}) < m_min.z || std::min({a.z, b.z, c.z}) > m_max.z)
                {
                    continue;
                }
                m_corners.insert(m_corners.end(), {a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z});
                const float normalX = (b.y - a.y) * (c.z - a.z) - (b.z - a.z) * (c.y - a.y);
                const float normalY = (b.z - a.z) * (c.x - a.x) - (b.x - a.x) * (c.z - a.z);
                const float normalZ = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
                const float length = std::sqrt(normalX * normalX + normalY * normalY + normalZ * normalZ);
                const bool flat = length > 0.0F && normalY / length >= walkableY - 1e-4F;
                m_areas.push_back(piece.walkable && flat ? RC_WALKABLE_AREA : RC_NULL_AREA);
                low = std::min({low, a.y, b.y, c.y});
                high = std::max({high, a.y, b.y, c.y});
                ++part.count;
            }
            if (part.count > 0)
            {
                m_parts.push_back(part);
            }
        }
        if (m_parts.empty())
        {
            return false;
        }
        // Heights start at a whole cell of the world, so neighbouring tiles round the same floor the same way.
        m_min.y = (std::floor(low / m_units.cellHeight) - 1.0F) * m_units.cellHeight;
        m_max.y = high + m_units.cellHeight;
        return true;
    }

    bool drawTriangles(const Part& part, rcHeightfield& field)
    {
        return rcRasterizeTriangles(&m_context, &m_corners[part.first * 9], &m_areas[part.first],
                                    static_cast<int>(part.count), field, m_units.climb);
    }

    /// @brief Draws a convex shape filled: in each column, everything between its lowest and highest surface.
    ///        Recast draws surfaces only, which would leave walkable ground inside a large box standing on a floor.
    bool fillSolid(const Part& part, rcHeightfield& field)
    {
        float minX = m_max.x;
        float minZ = m_max.z;
        float maxX = m_min.x;
        float maxZ = m_min.z;
        for (std::size_t i = part.first * 9; i < (part.first + part.count) * 9; i += 3)
        {
            minX = std::min(minX, m_corners[i]);
            maxX = std::max(maxX, m_corners[i]);
            minZ = std::min(minZ, m_corners[i + 2]);
            maxZ = std::max(maxZ, m_corners[i + 2]);
        }
        const auto cellOf = [&](float v, float origin, int limit)
        {
            return std::clamp(static_cast<int>(std::floor((v - origin) / m_units.cell)), 0, limit - 1);
        };
        const int x0 = cellOf(minX, m_min.x, field.width);
        const int z0 = cellOf(minZ, m_min.z, field.height);
        const int width = cellOf(maxX, m_min.x, field.width) - x0 + 1;
        const int depth = cellOf(maxZ, m_min.z, field.height) - z0 + 1;
        const Math::Vec3 low{m_min.x + static_cast<float>(x0) * m_units.cell, m_min.y,
                             m_min.z + static_cast<float>(z0) * m_units.cell};
        const Math::Vec3 high{low.x + static_cast<float>(width) * m_units.cell, m_max.y,
                              low.z + static_cast<float>(depth) * m_units.cell};
        RecastPtr<rcHeightfield> own{rcAllocHeightfield()};
        if (own == nullptr ||
            !rcCreateHeightfield(&m_context, *own, width, depth, &low.x, &high.x, m_units.cell, m_units.cellHeight) ||
            !drawTriangles(part, *own))
        {
            return false;
        }
        for (int z = 0; z < depth; ++z)
        {
            for (int x = 0; x < width; ++x)
            {
                const rcSpan* span = own->spans[x + z * width];
                if (span == nullptr)
                {
                    continue;
                }
                const auto bottom = static_cast<unsigned short>(span->smin);
                while (span->next != nullptr)
                {
                    span = span->next;
                }
                if (!rcAddSpan(&m_context, field, x + x0, z + z0, bottom, static_cast<unsigned short>(span->smax),
                               static_cast<unsigned char>(span->area), m_units.climb))
                {
                    return false;
                }
            }
        }
        return true;
    }

    /// @brief From the measured columns to polygons, in Detour's form.
    bool polygons(const TileKey& key, rcHeightfield& field, float left, float near, std::vector<unsigned char>& data)
    {
        rcFilterLowHangingWalkableObstacles(&m_context, m_units.climb, field);
        rcFilterLedgeSpans(&m_context, m_units.height, m_units.climb, field);
        rcFilterWalkableLowHeightSpans(&m_context, m_units.height, field);

        RecastPtr<rcCompactHeightfield> compact{rcAllocCompactHeightfield()};
        if (compact == nullptr ||
            !rcBuildCompactHeightfield(&m_context, m_units.height, m_units.climb, field, *compact) ||
            !rcErodeWalkableArea(&m_context, m_units.radius, *compact) || !rcBuildDistanceField(&m_context, *compact) ||
            !rcBuildRegions(&m_context, *compact, m_units.border, 8, 400))
        {
            return false;
        }
        RecastPtr<rcContourSet> contours{rcAllocContourSet()};
        if (contours == nullptr || !rcBuildContours(&m_context, *compact, 1.3F, 40, *contours))
        {
            return false;
        }
        if (contours->nconts == 0)
        {
            return true;
        }
        RecastPtr<rcPolyMesh> mesh{rcAllocPolyMesh()};
        RecastPtr<rcPolyMeshDetail> detail{rcAllocPolyMeshDetail()};
        if (mesh == nullptr || detail == nullptr || !rcBuildPolyMesh(&m_context, *contours, c_polygonVertices, *mesh) ||
            !rcBuildPolyMeshDetail(&m_context, *mesh, *compact, m_units.cell * 6.0F, m_units.cellHeight, *detail))
        {
            return false;
        }
        if (mesh->npolys == 0)
        {
            return true;
        }
        for (int i = 0; i < mesh->npolys; ++i)
        {
            mesh->areas[i] = 0;
            mesh->flags[i] = c_walkFlag;
        }

        dtNavMeshCreateParams params{};
        params.verts = mesh->verts;
        params.vertCount = mesh->nverts;
        params.polys = mesh->polys;
        params.polyAreas = mesh->areas;
        params.polyFlags = mesh->flags;
        params.polyCount = mesh->npolys;
        params.nvp = mesh->nvp;
        params.detailMeshes = detail->meshes;
        params.detailVerts = detail->verts;
        params.detailVertsCount = detail->nverts;
        params.detailTris = detail->tris;
        params.detailTriCount = detail->ntris;
        params.offMeshConVerts = m_connections.ends.data();
        params.offMeshConRad = m_connections.radii.data();
        params.offMeshConFlags = m_connections.flags.data();
        params.offMeshConAreas = m_connections.areas.data();
        params.offMeshConDir = m_connections.directions.data();
        params.offMeshConUserID = m_connections.ids.data();
        params.offMeshConCount = static_cast<int>(m_connections.ids.size());
        params.tileX = key.x;
        params.tileY = key.z;
        // The mesh's bounds are the tile's own, without the border.
        dtVcopy(params.bmin, mesh->bmin);
        dtVcopy(params.bmax, mesh->bmax);
        params.bmin[0] = left;
        params.bmin[2] = near;
        params.bmax[0] = left + m_units.tileSize;
        params.bmax[2] = near + m_units.tileSize;
        params.walkableHeight = m_settings.agentHeight;
        params.walkableRadius = m_settings.agentRadius;
        params.walkableClimb = std::max(static_cast<float>(m_units.climb) * m_units.cellHeight, m_units.cellHeight);
        params.cs = m_units.cell;
        params.ch = m_units.cellHeight;
        params.buildBvTree = true;
        unsigned char* bytes = nullptr;
        int size = 0;
        if (!dtCreateNavMeshData(&params, &bytes, &size))
        {
            return false;
        }
        data.assign(bytes, bytes + size);
        dtFree(bytes);
        return true;
    }

    const NavMeshSettings& m_settings;
    const BuildUnits& m_units;
    std::span<const NavPiece> m_pieces;
    const ConnectionArrays& m_connections;
    rcContext m_context{false}; ///< No log and no timers: only the return values matter.
    Math::Vec3 m_min{};         ///< The measured box: the tile, its border, and the heights of what's there.
    Math::Vec3 m_max{};
    std::vector<float> m_corners;       ///< Nine numbers per triangle.
    std::vector<unsigned char> m_areas; ///< Walkable or not, per triangle.
    std::vector<Part> m_parts;
};

/// @brief Builds tiles on the job system. The results don't depend on which thread built what.
Result<std::map<TileKey, std::vector<unsigned char>>> buildTiles(const NavMeshSettings& settings,
                                                                 std::span<const NavPiece> pieces,
                                                                 std::span<const NavConnection> connections,
                                                                 const TilePieces& tiles, Jobs::JobSystem& jobs)
{
    MEOW2_PROFILE_ZONE_NAMED("NavMesh tiles");
    const BuildUnits units = unitsOf(settings);
    const ConnectionArrays arrays = connectionArrays(connections);
    std::vector<const TilePieces::value_type*> work;
    work.reserve(tiles.size());
    for (const TilePieces::value_type& tile : tiles)
    {
        work.push_back(&tile);
    }
    std::vector<std::vector<unsigned char>> built(work.size());
    std::vector<std::uint8_t> ok(work.size(), 0);
    const Jobs::Job job = jobs.parallelFor(static_cast<std::uint32_t>(work.size()), 1,
                                           [&](std::uint32_t begin, std::uint32_t end, std::uint32_t /*thread*/)
                                           {
                                               const Memory::MemTagScope tag{Memory::MemTag::Navigation};
                                               TileBuilder builder{settings, units, pieces, arrays};
                                               for (std::uint32_t i = begin; i < end; ++i)
                                               {
                                                   ok[i] = builder.build(work[i]->first, work[i]->second, built[i]);
                                               }
                                           });
    jobs.wait(job);
    std::map<TileKey, std::vector<unsigned char>> result;
    for (std::size_t i = 0; i < work.size(); ++i)
    {
        if (ok[i] == 0)
        {
            return fail(ErrorCode::OutOfMemory,
                        std::format("the navigation tile at ({}, {}) couldn't be built: too complex, or out of memory",
                                    work[i]->first.x, work[i]->first.z));
        }
        if (!built[i].empty())
        {
            result.emplace_hint(result.end(), work[i]->first, std::move(built[i]));
        }
    }
    return result;
}

/// @brief The tile data's header.
dtMeshHeader headerOf(const std::vector<unsigned char>& data)
{
    dtMeshHeader header;
    std::memcpy(&header, data.data(), sizeof(header));
    return header;
}

/// @brief FNV-1a over bytes.
std::uint64_t hashBytes(std::span<const std::byte> bytes)
{
    std::uint64_t hash = 0xCBF29CE484222325ULL;
    for (const std::byte byte : bytes)
    {
        hash = (hash ^ std::to_integer<std::uint64_t>(byte)) * 0x100000001B3ULL;
    }
    return hash;
}

template <typename T>
void append(std::vector<std::byte>& out, const T& value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    const auto bytes = std::as_bytes(std::span{&value, 1});
    out.insert(out.end(), bytes.begin(), bytes.end());
}

/// @brief Reads values off the front of a file; says when it ended early.
class Reader
{
public:
    explicit Reader(std::span<const std::byte> data)
        : m_data(data)
    {
    }

    template <typename T>
    bool read(T& value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        if (m_data.size() < sizeof(T))
        {
            return false;
        }
        std::memcpy(&value, m_data.data(), sizeof(T));
        m_data = m_data.subspan(sizeof(T));
        return true;
    }

    std::span<const std::byte> take(std::size_t size)
    {
        if (m_data.size() < size)
        {
            return {};
        }
        const std::span<const std::byte> taken = m_data.first(size);
        m_data = m_data.subspan(size);
        return taken;
    }

    [[nodiscard]] std::size_t left() const
    {
        return m_data.size();
    }

private:
    std::span<const std::byte> m_data;
};

/// @brief Whether a tile's header fits its size: Detour trusts it.
bool plausible(const dtMeshHeader& h, std::size_t size, const TileKey& key)
{
    constexpr int c_limit = 1 << 20;
    for (const int count : {h.polyCount, h.vertCount, h.maxLinkCount, h.detailMeshCount, h.detailVertCount,
                            h.detailTriCount, h.bvNodeCount, h.offMeshConCount})
    {
        if (count < 0 || count > c_limit)
        {
            return false;
        }
    }
    const auto part = [](std::size_t each, int count)
    {
        return (each * static_cast<std::size_t>(count) + 3U) & ~std::size_t{3U};
    };
    const std::size_t needed =
        part(sizeof(dtMeshHeader), 1) + part(sizeof(float) * 3, h.vertCount) + part(sizeof(dtPoly), h.polyCount) +
        part(sizeof(dtLink), h.maxLinkCount) + part(sizeof(dtPolyDetail), h.detailMeshCount) +
        part(sizeof(float) * 3, h.detailVertCount) + part(4, h.detailTriCount) + part(sizeof(dtBVNode), h.bvNodeCount) +
        part(sizeof(dtOffMeshConnection), h.offMeshConCount);
    return h.magic == DT_NAVMESH_MAGIC && h.version == DT_NAVMESH_VERSION && h.x == key.x && h.y == key.z &&
           h.layer == 0 && needed == size;
}

float area(const float* a, const float* b, const float* c)
{
    // Seen from above, as Detour measures.
    return std::abs(dtTriArea2D(a, b, c)) * 0.5F;
}

Math::Vec3 vec(const float* v)
{
    return {v[0], v[1], v[2]};
}

/// @brief A triangle to pick a random point in. Plain data.
struct PickTriangle
{
    dtPolyRef polygon = 0;
    std::array<Math::Vec3, 3> corners{};
    float area = 0.0F;
};

/// @brief A polygon's triangles, as a fan.
void addFan(const dtNavMesh& mesh, dtPolyRef reference, std::vector<PickTriangle>& triangles)
{
    const dtMeshTile* tile = nullptr;
    const dtPoly* poly = nullptr;
    if (dtStatusFailed(mesh.getTileAndPolyByRef(reference, &tile, &poly)) || poly->getType() != DT_POLYTYPE_GROUND)
    {
        return;
    }
    const float* first = &tile->verts[poly->verts[0] * 3];
    for (int i = 2; i < poly->vertCount; ++i)
    {
        const float* b = &tile->verts[poly->verts[i - 1] * 3];
        const float* c = &tile->verts[poly->verts[i] * 3];
        triangles.push_back({.polygon = reference, .corners = {vec(first), vec(b), vec(c)}, .area = area(first, b, c)});
    }
}

/// @brief A random point of some triangles, each by its size.
std::optional<std::pair<dtPolyRef, Math::Vec3>> pick(std::span<const PickTriangle> triangles, Math::Random& random)
{
    float total = 0.0F;
    for (const PickTriangle& triangle : triangles)
    {
        total += triangle.area;
    }
    if (!(total > 0.0F))
    {
        return std::nullopt;
    }
    float at = random.nextFloat() * total;
    const PickTriangle* chosen = &triangles.back();
    for (const PickTriangle& triangle : triangles)
    {
        if (at < triangle.area)
        {
            chosen = &triangle;
            break;
        }
        at -= triangle.area;
    }
    // Even over the triangle: a random corner of the square's lower half, folded.
    float u = random.nextFloat();
    float v = random.nextFloat();
    if (u + v > 1.0F)
    {
        u = 1.0F - u;
        v = 1.0F - v;
    }
    const auto& [a, b, c] = chosen->corners;
    return std::pair{chosen->polygon,
                     Math::Vec3{a.x + (b.x - a.x) * u + (c.x - a.x) * v, a.y + (b.y - a.y) * u + (c.y - a.y) * v,
                                a.z + (b.z - a.z) * u + (c.z - a.z) * v}};
}
} // namespace

bool navigationAvailable() noexcept
{
    return true;
}

std::string_view navigationBackendName() noexcept
{
    return "Recast";
}

void installRecastHooks()
{
    // Function-local, so the first caller sets the hooks once and safely even from several threads; they are plain
    // functions without state, and stay for the rest of the process.
    static const bool c_installed = []
    {
        if constexpr (Memory::c_memoryTrackingAvailable)
        {
            rcAllocSetCustom(recastAllocate, freeTracked);
            dtAllocSetCustom(detourAllocate, freeTracked);
        }
#ifndef NDEBUG // the libraries only have asserts, and these functions, without it
        rcAssertFailSetCustom(assertFailed);
        dtAssertFailSetCustom(assertFailed);
#endif
        return true;
    }();
    static_cast<void>(c_installed);
}

Result<void> NavMesh::Impl::assemble()
{
    int mostPolygons = 1;
    for (const auto& [key, data] : tiles)
    {
        mostPolygons = std::max(mostPolygons, headerOf(data).polyCount);
    }
    // Twice what's needed, so most rebuilds fit; less when that's too many bits.
    const auto bits = [](std::uint32_t count)
    {
        return static_cast<int>(std::bit_width(std::max(count, 2U) - 1U));
    };
    const auto tileTotal = static_cast<std::uint32_t>(tiles.size());
    int polygonBits = std::max(bits(static_cast<std::uint32_t>(mostPolygons)) + 1, 7);
    int tileBits = std::max(bits(tileTotal) + 1, 6);
    if (polygonBits + tileBits > c_referenceBits)
    {
        polygonBits = std::max(bits(static_cast<std::uint32_t>(mostPolygons)), 1);
        tileBits = std::max(bits(tileTotal), 1);
    }
    if (tileTotal > c_maxTiles || polygonBits + tileBits > c_referenceBits)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("the level needs {} navigation tiles, more than fit; use larger cells", tileTotal));
    }
    std::unique_ptr<dtNavMesh, DetourDeleter> made{dtAllocNavMesh()};
    std::unique_ptr<dtNavMeshQuery, DetourDeleter> search{dtAllocNavMeshQuery()};
    dtNavMeshParams params{};
    params.tileWidth = settings.cellSize * static_cast<float>(c_tileCells);
    params.tileHeight = params.tileWidth;
    params.maxTiles = 1 << tileBits;
    params.maxPolys = 1 << polygonBits;
    if (made == nullptr || search == nullptr || dtStatusFailed(made->init(&params)) ||
        dtStatusFailed(search->init(made.get(), c_searchNodes)))
    {
        return fail(ErrorCode::OutOfMemory, "no memory for the navigation mesh");
    }
    std::swap(mesh, made);
    std::swap(query, search);
    for (const auto& [key, data] : tiles)
    {
        if (!addTile(key, data))
        {
            std::swap(mesh, made);
            std::swap(query, search);
            return fail(ErrorCode::ParseError,
                        std::format("the navigation tile at ({}, {}) can't be used", key.x, key.z));
        }
    }
    filter.setIncludeFlags(c_walkFlag);
    applyConnections();
    ++generation;
    return {};
}

bool NavMesh::Impl::addTile(const TileKey& key, const std::vector<unsigned char>& data)
{
    static_cast<void>(key);
    auto* copy = static_cast<unsigned char*>(dtAlloc(data.size(), DT_ALLOC_PERM));
    if (copy == nullptr)
    {
        return false;
    }
    std::memcpy(copy, data.data(), data.size());
    if (dtStatusFailed(mesh->addTile(copy, static_cast<int>(data.size()), DT_TILE_FREE_DATA, 0, nullptr)))
    {
        dtFree(copy);
        return false;
    }
    return true;
}

void NavMesh::Impl::applyConnections()
{
    const dtNavMesh& all = *mesh;
    for (int i = 0; i < all.getMaxTiles(); ++i)
    {
        const dtMeshTile* tile = all.getTile(i);
        if (tile == nullptr || tile->header == nullptr)
        {
            continue;
        }
        for (int c = 0; c < tile->header->offMeshConCount; ++c)
        {
            const dtOffMeshConnection& connection = tile->offMeshCons[c];
            const bool open = connection.userId < connections.size() && connections[connection.userId].enabled;
            mesh->setPolyFlags(all.getPolyRefBase(tile) | static_cast<dtPolyRef>(connection.poly),
                               open ? c_walkFlag : 0);
        }
    }
}

dtPolyRef NavMesh::Impl::nearest(const Math::Vec3& position, float reach, Math::Vec3& point) const
{
    const float sideways = reach > 0.0F ? reach : std::max(settings.agentRadius * 3.0F, 0.5F);
    const std::array<float, 3> extents{sideways, std::max(settings.agentHeight, reach), sideways};
    dtPolyRef reference = 0;
    if (dtStatusFailed(query->findNearestPoly(&position.x, extents.data(), &filter, &reference, &point.x)) ||
        reference == 0)
    {
        return 0;
    }
    // Detour takes every polygon whose box touches the search box, however far its nearest point is.
    const bool within = dtVdist2D(&position.x, &point.x) <= sideways * 1.415F + 1e-3F &&
                        std::abs(position.y - point.y) <= extents[1] + 1e-3F;
    return within ? reference : 0;
}

NavMesh::NavMesh(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

NavMesh::~NavMesh() = default;

Result<std::unique_ptr<NavMesh>> NavMesh::build(const NavMeshSettings& settings, std::span<const NavPiece> pieces,
                                                std::span<const NavConnection> connections, Jobs::JobSystem& jobs)
{
    MEOW2_PROFILE_ZONE_NAMED("NavMesh build");
    const Memory::MemTagScope tag{Memory::MemTag::Navigation};
    installRecastHooks();
    if (Result<void> checked = checkSettings(settings); !checked)
    {
        return Unexpected<Error>{checked.error()};
    }
    Result<TilePieces> sorted = sortPieces(pieces, unitsOf(settings), nullptr);
    if (!sorted)
    {
        return Unexpected<Error>{sorted.error()};
    }
    auto tiles = buildTiles(settings, pieces, connections, *sorted, jobs);
    if (!tiles)
    {
        return Unexpected<Error>{tiles.error()};
    }
    auto impl = std::make_unique<Impl>();
    impl->settings = settings;
    impl->sourceHash = navSourceHash(settings, pieces, connections);
    impl->connections.assign(connections.begin(), connections.end());
    impl->tiles = std::move(*tiles);
    if (Result<void> assembled = impl->assemble(); !assembled)
    {
        return Unexpected<Error>{assembled.error()};
    }
    return std::make_unique<NavMesh>(std::move(impl));
}

std::vector<std::byte> NavMesh::save() const
{
    std::vector<std::byte> body;
    append(body, m_impl->settings);
    append(body, m_impl->sourceHash);
    append(body, static_cast<std::uint32_t>(m_impl->connections.size()));
    for (const NavConnection& c : m_impl->connections)
    {
        append(body, c.start);
        append(body, c.end);
        append(body, c.radius);
        append(body, static_cast<std::uint8_t>(c.bidirectional ? 1 : 0));
        append(body, static_cast<std::uint8_t>(c.enabled ? 1 : 0));
    }
    append(body, static_cast<std::uint32_t>(m_impl->tiles.size()));
    for (const auto& [key, data] : m_impl->tiles)
    {
        append(body, key.x);
        append(body, key.z);
        append(body, static_cast<std::uint32_t>(data.size()));
        const auto bytes = std::as_bytes(std::span{data});
        body.insert(body.end(), bytes.begin(), bytes.end());
    }
    std::vector<std::byte> file;
    file.reserve(body.size() + 20);
    append(file, c_magic);
    append(file, c_fileVersion);
    append(file, hashBytes(body));
    file.insert(file.end(), body.begin(), body.end());
    return file;
}

Result<std::unique_ptr<NavMesh>> NavMesh::load(std::span<const std::byte> data)
{
    const Memory::MemTagScope tag{Memory::MemTag::Navigation};
    installRecastHooks();
    const auto damaged = []
    {
        return fail(ErrorCode::ParseError, "the navigation mesh file is damaged; bake it again");
    };
    Reader reader{data};
    std::array<char, 8> magic{};
    std::uint32_t version = 0;
    std::uint64_t hash = 0;
    if (!reader.read(magic) || magic != c_magic)
    {
        return fail(ErrorCode::ParseError, "not a navigation mesh file");
    }
    if (!reader.read(version) || version != c_fileVersion)
    {
        return fail(
            ErrorCode::Unsupported,
            std::format("navigation mesh version {} (this build reads {}); bake it again", version, c_fileVersion));
    }
    // The hash catches damage; the checks after it are for files made to fool it.
    if (!reader.read(hash) || hashBytes(data.last(reader.left())) != hash)
    {
        return damaged();
    }
    auto impl = std::make_unique<Impl>();
    std::uint32_t count = 0;
    if (!reader.read(impl->settings) || !checkSettings(impl->settings) || !reader.read(impl->sourceHash) ||
        !reader.read(count))
    {
        return damaged();
    }
    for (std::uint32_t i = 0; i < count; ++i)
    {
        NavConnection c;
        std::uint8_t bidirectional = 0;
        std::uint8_t enabled = 0;
        if (!reader.read(c.start) || !reader.read(c.end) || !reader.read(c.radius) || !reader.read(bidirectional) ||
            !reader.read(enabled))
        {
            return damaged();
        }
        c.bidirectional = bidirectional != 0;
        c.enabled = enabled != 0;
        impl->connections.push_back(c);
    }
    if (!reader.read(count) || count > c_maxTiles)
    {
        return damaged();
    }
    for (std::uint32_t i = 0; i < count; ++i)
    {
        TileKey key;
        std::uint32_t size = 0;
        if (!reader.read(key.x) || !reader.read(key.z) || !reader.read(size) || size < sizeof(dtMeshHeader))
        {
            return damaged();
        }
        const std::span<const std::byte> bytes = reader.take(size);
        std::vector<unsigned char> tile(bytes.size());
        if (bytes.size() != size)
        {
            return damaged();
        }
        std::memcpy(tile.data(), bytes.data(), bytes.size());
        if (!plausible(headerOf(tile), tile.size(), key) || !impl->tiles.emplace(key, std::move(tile)).second)
        {
            return damaged();
        }
    }
    if (Result<void> assembled = impl->assemble(); !assembled)
    {
        return Unexpected<Error>{assembled.error()};
    }
    return std::make_unique<NavMesh>(std::move(impl));
}

Result<std::uint32_t> NavMesh::rebuild(std::span<const NavPiece> pieces, std::span<const NavConnection> connections,
                                       std::span<const Math::Aabb> changed, Jobs::JobSystem& jobs)
{
    MEOW2_PROFILE_ZONE_NAMED("NavMesh rebuild");
    const Memory::MemTagScope tag{Memory::MemTag::Navigation};
    const BuildUnits units = unitsOf(m_impl->settings);
    std::set<TileKey> keys;
    for (const Math::Aabb& box : changed)
    {
        const TileRange range = tilesAround(box, units);
        if ((range.x1 - range.x0 + 1) * (range.z1 - range.z0 + 1) > std::int64_t{c_maxTiles})
        {
            return fail(ErrorCode::InvalidArgument, "the change is too large for the navigation mesh's cells");
        }
        for (std::int64_t z = range.z0; z <= range.z1; ++z)
        {
            for (std::int64_t x = range.x0; x <= range.x1; ++x)
            {
                keys.insert({.z = static_cast<std::int32_t>(z), .x = static_cast<std::int32_t>(x)});
            }
        }
    }
    // Connections are numbered by their place in the list: when the list itself changed, so did the numbers in every
    // tile that has one.
    if (connections.size() != m_impl->connections.size())
    {
        for (const auto& [key, data] : m_impl->tiles)
        {
            if (headerOf(data).offMeshConCount > 0)
            {
                keys.insert(key);
            }
        }
    }
    Result<TilePieces> sorted = sortPieces(pieces, units, &keys);
    if (!sorted)
    {
        return Unexpected<Error>{sorted.error()};
    }
    auto built = buildTiles(m_impl->settings, pieces, connections, *sorted, jobs);
    if (!built)
    {
        return Unexpected<Error>{built.error()};
    }

    std::map<TileKey, std::vector<unsigned char>> before; // the tiles taken out, to put back
    std::vector<NavConnection> connectionsBefore =
        std::exchange(m_impl->connections, {connections.begin(), connections.end()});
    bool fits = true;
    for (const TileKey& key : keys)
    {
        if (const dtTileRef old = m_impl->mesh->getTileRefAt(key.x, key.z, 0); old != 0)
        {
            m_impl->mesh->removeTile(old, nullptr, nullptr);
        }
        if (auto taken = m_impl->tiles.extract(key); !taken.empty())
        {
            before.insert(std::move(taken));
        }
    }
    for (auto& [key, data] : *built)
    {
        const auto placed = m_impl->tiles.emplace(key, std::move(data)).first;
        fits = fits && m_impl->addTile(key, placed->second);
    }
    if (!fits)
    {
        if (Result<void> assembled = m_impl->assemble(); !assembled)
        {
            for (const TileKey& key : keys)
            {
                m_impl->tiles.erase(key);
            }
            m_impl->tiles.merge(before);
            m_impl->connections = std::move(connectionsBefore);
            [[maybe_unused]] const Result<void> restored = m_impl->assemble();
            MEOW2_ASSERT(restored, "a navigation mesh that fitted must fit again");
            return Unexpected<Error>{assembled.error()};
        }
    }
    m_impl->applyConnections();
    m_impl->sourceHash = navSourceHash(m_impl->settings, pieces, connections);
    return static_cast<std::uint32_t>(keys.size());
}

const NavMeshSettings& NavMesh::settings() const noexcept
{
    return m_impl->settings;
}

std::uint64_t NavMesh::sourceHash() const noexcept
{
    return m_impl->sourceHash;
}

std::uint32_t NavMesh::generation() const noexcept
{
    return m_impl->generation;
}

std::uint32_t NavMesh::tileCount() const noexcept
{
    return static_cast<std::uint32_t>(m_impl->tiles.size());
}

std::uint32_t NavMesh::polygonCount() const noexcept
{
    int count = 0;
    for (const auto& [key, data] : m_impl->tiles)
    {
        const dtMeshHeader header = headerOf(data);
        count += header.polyCount - header.offMeshConCount;
    }
    return static_cast<std::uint32_t>(count);
}

float NavMesh::tileSize() const noexcept
{
    return m_impl->settings.cellSize * static_cast<float>(c_tileCells);
}

std::span<const NavConnection> NavMesh::connections() const noexcept
{
    return m_impl->connections;
}

void NavMesh::setConnectionEnabled(std::uint32_t index, bool enabled)
{
    if (index < m_impl->connections.size() && m_impl->connections[index].enabled != enabled)
    {
        m_impl->connections[index].enabled = enabled;
        m_impl->applyConnections();
    }
}

bool NavMesh::connectionAttached(std::uint32_t index) const
{
    const dtNavMesh& mesh = *m_impl->mesh;
    for (int i = 0; i < mesh.getMaxTiles(); ++i)
    {
        const dtMeshTile* tile = mesh.getTile(i);
        for (int c = 0; tile != nullptr && tile->header != nullptr && c < tile->header->offMeshConCount; ++c)
        {
            if (tile->offMeshCons[c].userId != index)
            {
                continue;
            }
            // Its polygon has a link per end that found ground (edge 0: the start, edge 1: the end).
            unsigned ends = 0;
            for (unsigned int link = tile->polys[tile->offMeshCons[c].poly].firstLink; link != DT_NULL_LINK;
                 link = tile->links[link].next)
            {
                ends |= tile->links[link].edge == 0 ? 1U : 2U;
            }
            return ends == 3U;
        }
    }
    return false;
}

std::optional<Math::Vec3> NavMesh::nearestPoint(const Math::Vec3& position, float reach) const
{
    Math::Vec3 point{};
    return m_impl->nearest(position, reach, point) != 0 ? std::optional{point} : std::nullopt;
}

Result<NavPath> NavMesh::findPath(const Math::Vec3& from, const Math::Vec3& to) const
{
    MEOW2_PROFILE_ZONE_NAMED("NavMesh path");
    Math::Vec3 start{};
    Math::Vec3 end{};
    const dtPolyRef startPolygon = m_impl->nearest(from, 0.0F, start);
    const dtPolyRef endPolygon = m_impl->nearest(to, 0.0F, end);
    if (startPolygon == 0 || endPolygon == 0)
    {
        return fail(ErrorCode::NotFound,
                    startPolygon == 0 ? "nothing to walk on near the start" : "nothing to walk on near the target");
    }
    const dtNavMeshQuery& query = *m_impl->query;
    std::vector<dtPolyRef> polygons(c_maxPath);
    int count = 0;
    if (dtStatusFailed(query.findPath(startPolygon, endPolygon, &start.x, &end.x, &m_impl->filter, polygons.data(),
                                      &count, c_maxPath)) ||
        count == 0)
    {
        return fail(ErrorCode::NotFound, "no path");
    }
    NavPath path;
    path.complete = polygons[static_cast<std::size_t>(count) - 1] == endPolygon;
    if (!path.complete)
    {
        Math::Vec3 last{};
        if (dtStatusSucceed(
                query.closestPointOnPoly(polygons[static_cast<std::size_t>(count) - 1], &end.x, &last.x, nullptr)))
        {
            end = last;
        }
    }
    std::vector<Math::Vec3> corners(c_maxPath);
    std::vector<unsigned char> flags(c_maxPath);
    std::vector<dtPolyRef> references(c_maxPath);
    int cornerCount = 0;
    if (dtStatusFailed(query.findStraightPath(&start.x, &end.x, polygons.data(), count, &corners[0].x, flags.data(),
                                              references.data(), &cornerCount, c_maxPath)) ||
        cornerCount == 0)
    {
        return fail(ErrorCode::NotFound, "no path");
    }
    for (std::size_t i = 0; i < static_cast<std::size_t>(cornerCount); ++i)
    {
        NavPathPoint point{.position = corners[i]};
        if ((flags[i] & DT_STRAIGHTPATH_OFFMESH_CONNECTION) != 0)
        {
            const dtOffMeshConnection* connection = m_impl->mesh->getOffMeshConnectionByRef(references[i]);
            point.connection = connection != nullptr ? static_cast<std::int32_t>(connection->userId) : -1;
        }
        if (i > 0)
        {
            path.length += dtVdist(&corners[i - 1].x, &corners[i].x);
        }
        path.points.push_back(point);
    }
    return path;
}

Result<NavRaycast> NavMesh::raycast(const Math::Vec3& from, const Math::Vec3& to) const
{
    Math::Vec3 start{};
    const dtPolyRef polygon = m_impl->nearest(from, 0.0F, start);
    if (polygon == 0)
    {
        return fail(ErrorCode::NotFound, "nothing to walk on near the start");
    }
    float t = 0.0F;
    Math::Vec3 normal{};
    std::vector<dtPolyRef> visited(c_maxPath);
    int count = 0;
    const dtStatus status = m_impl->query->raycast(polygon, &start.x, &to.x, &m_impl->filter, &t, &normal.x,
                                                   visited.data(), &count, c_maxPath);
    if (dtStatusFailed(status))
    {
        return fail(ErrorCode::InvalidArgument, "the ray couldn't be followed");
    }
    NavRaycast result;
    result.hit = t <= 1.0F; // FLT_MAX: reached the end
    const float along = std::min(t, 1.0F);
    result.position = {start.x + (to.x - start.x) * along, start.y, start.z + (to.z - start.z) * along};
    result.normal = result.hit ? normal : Math::Vec3{};
    if (count > 0)
    {
        float height = 0.0F;
        const dtPolyRef last = visited[static_cast<std::size_t>(count) - 1];
        Math::Vec3 on{};
        if (dtStatusSucceed(m_impl->query->closestPointOnPoly(last, &result.position.x, &on.x, nullptr)))
        {
            result.position = on;
        }
        if (dtStatusSucceed(m_impl->query->getPolyHeight(last, &result.position.x, &height)))
        {
            result.position.y = height;
        }
    }
    return result;
}

std::optional<Math::Vec3> NavMesh::randomPoint(Math::Random& random) const
{
    std::vector<PickTriangle> triangles;
    const dtNavMesh& mesh = *m_impl->mesh;
    // In the tiles' own order, not Detour's, which depends on what was rebuilt.
    for (const auto& [key, data] : m_impl->tiles)
    {
        const dtMeshTile* tile = mesh.getTileAt(key.x, key.z, 0);
        for (int i = 0; tile != nullptr && i < tile->header->polyCount; ++i)
        {
            addFan(mesh, mesh.getPolyRefBase(tile) | static_cast<dtPolyRef>(i), triangles);
        }
    }
    const auto chosen = pick(triangles, random);
    if (!chosen)
    {
        return std::nullopt;
    }
    Math::Vec3 point = chosen->second;
    m_impl->query->getPolyHeight(chosen->first, &chosen->second.x, &point.y);
    return point;
}

std::optional<Math::Vec3> NavMesh::randomPointAround(const Math::Vec3& around, float radius, Math::Random& random) const
{
    Math::Vec3 centre{};
    const dtPolyRef start = m_impl->nearest(around, 0.0F, centre);
    if (start == 0)
    {
        return std::nullopt;
    }
    if (!(radius > 0.0F))
    {
        return centre;
    }
    std::vector<dtPolyRef> polygons(c_maxPath);
    int count = 0;
    m_impl->query->findPolysAroundCircle(start, &centre.x, radius, &m_impl->filter, polygons.data(), nullptr, nullptr,
                                         &count, c_maxPath);
    std::vector<PickTriangle> triangles;
    for (int i = 0; i < count; ++i)
    {
        addFan(*m_impl->mesh, polygons[static_cast<std::size_t>(i)], triangles);
    }
    // Polygons reach out of the circle: try again until a point is inside.
    constexpr int c_tries = 64;
    for (int i = 0; i < c_tries; ++i)
    {
        const auto chosen = pick(triangles, random);
        if (!chosen)
        {
            break;
        }
        if (dtVdist2DSqr(&chosen->second.x, &centre.x) <= radius * radius)
        {
            Math::Vec3 point = chosen->second;
            m_impl->query->getPolyHeight(chosen->first, &chosen->second.x, &point.y);
            return point;
        }
    }
    return centre;
}

NavMeshShape NavMesh::shape() const
{
    NavMeshShape shape;
    const dtNavMesh& mesh = *m_impl->mesh;
    for (const auto& [key, data] : m_impl->tiles)
    {
        const dtMeshTile* tile = mesh.getTileAt(key.x, key.z, 0);
        for (int i = 0; tile != nullptr && i < tile->header->polyCount; ++i)
        {
            const dtPoly& poly = tile->polys[i];
            if (poly.getType() != DT_POLYTYPE_GROUND)
            {
                continue;
            }
            const dtPolyDetail& detail = tile->detailMeshes[i];
            for (unsigned int t = 0; t < detail.triCount; ++t)
            {
                const unsigned char* corners = &tile->detailTris[(detail.triBase + t) * 4];
                for (int c = 0; c < 3; ++c)
                {
                    const unsigned int corner = corners[c];
                    shape.triangles.push_back(
                        corner < poly.vertCount
                            ? vec(&tile->verts[poly.verts[corner] * 3])
                            : vec(&tile->detailVerts[(detail.vertBase + corner - poly.vertCount) * 3]));
                }
            }
            for (int edge = 0; edge < poly.vertCount; ++edge)
            {
                if (poly.neis[edge] != 0 && (poly.neis[edge] & DT_EXT_LINK) == 0)
                {
                    continue; // another polygon of this tile
                }
                bool linked = false;
                for (unsigned int link = poly.firstLink; link != DT_NULL_LINK; link = tile->links[link].next)
                {
                    // On a tile's side: another tile's polygon. Links of connections have no side.
                    linked = linked || (tile->links[link].edge == edge && tile->links[link].side != 0xFF);
                }
                if (!linked)
                {
                    shape.outline.push_back(vec(&tile->verts[poly.verts[edge] * 3]));
                    shape.outline.push_back(vec(&tile->verts[poly.verts[(edge + 1) % poly.vertCount] * 3]));
                }
            }
        }
    }
    return shape;
}
} // namespace Meow2::Navigation
