#pragma once

/// @file
/// @brief NavMesh: the surface characters can walk on, built from a level's shapes, with path finding on it.
///
/// @code
/// using namespace Meow2::Navigation;
/// std::vector<NavPiece> level;                                    // usually navPieces() (NavGeometry.h)
/// level.push_back(navBox({{0, -0.5F, 0}, {}, {1, 1, 1}}, {40, 1, 40}));
/// Meow2::Result<std::unique_ptr<NavMesh>> mesh = NavMesh::build({}, level, {}, jobs);
/// Meow2::Result<NavPath> path = (*mesh)->findPath({-10, 0, 0}, {10, 0, 0});
/// @endcode
/// @see docs/wiki/Navigation.md

#include <Meow2/Core/Result.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Math/Types.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace Meow2::Jobs
{
class JobSystem;
} // namespace Meow2::Jobs

/// @brief Navigation: the walkable surface of a level, paths on it, and characters that follow them.
namespace Meow2::Navigation
{
/// @brief Whether this build has a navigation library (`MEOW2_NAVIGATION_BACKEND`).
/// @return False with the `None` backend: NavMesh::build() then fails with ErrorCode::Unsupported.
[[nodiscard]] bool navigationAvailable() noexcept;

/// @brief A saved mesh's file extension.
inline constexpr const char* c_navMeshExtension = ".m2nav";

/// @brief The navigation library's name.
/// @return "Recast" or "None".
[[nodiscard]] std::string_view navigationBackendName() noexcept;

/// @brief Who walks on a NavMesh, and how finely it's built. Plain data.
struct NavMeshSettings
{
    float agentRadius = 0.4F; ///< The mesh keeps this far from walls and edges, metres; ≥ 0.
    float agentHeight = 1.8F; ///< Room needed overhead, metres; > 0.
    float maxSlope = 45.0F;   ///< The steepest walkable ground, degrees, 0 to 89.
    float stepHeight = 0.35F; ///< The highest step walked up, metres; ≥ 0.
    float cellSize = 0.15F;   ///< The level is measured in cells this wide, metres; > 0. Smaller follows walls more
                              ///< closely and takes longer to build (a third of the radius is a good value).

    /// @brief Settings are equal when every value is.
    friend bool operator==(const NavMeshSettings&, const NavMeshSettings&) = default;
};

/// @brief One shape of the level, in world space: triangles whose front faces are clockwise (the engine's winding).
///        Make it with the functions in NavGeometry.h, which fill in `bounds` and `hash`. Plain data.
struct NavPiece
{
    std::vector<Math::Vec3> vertices{};   ///< World positions.
    std::vector<std::uint32_t> indices{}; ///< Three per triangle.
    bool solid = false;                   ///< A closed convex shape: everything inside it is blocked too.
    bool walkable = true;                 ///< Whether its upward faces can be walked on; if not, it only blocks.
    Math::Aabb bounds{};                  ///< Around the vertices.
    std::uint64_t hash = 0;               ///< A fingerprint of everything above.
};

/// @brief A connection the surface doesn't have: a jump, a ladder, a door. Plain data.
struct NavConnection
{
    Math::Vec3 start{};        ///< Where it begins, on or near the mesh.
    Math::Vec3 end{};          ///< Where it ends.
    float radius = 0.6F;       ///< How far from the mesh the ends may be, metres; more than the agent's radius.
    bool bidirectional = true; ///< Whether it can be taken backwards.
    bool enabled = true;       ///< Whether paths may use it now (setConnectionEnabled()).
};

/// @brief A corner of a path. Plain data.
struct NavPathPoint
{
    Math::Vec3 position{};        ///< Where, on the mesh.
    std::int32_t connection = -1; ///< The NavConnection taken from here to the next point; −1: walking.
};

/// @brief A way through the level: straight lines between its points. Plain data.
struct NavPath
{
    std::vector<NavPathPoint> points{}; ///< From start to end, at least one.
    bool complete = false;              ///< False: the target can't be reached; it ends at the nearest point to it.
    float length = 0.0F;                ///< Along the points, metres.
};

/// @brief What a raycast along the surface found. Plain data.
struct NavRaycast
{
    bool hit = false;      ///< Whether an edge of the mesh (a wall, a drop) is in the way.
    Math::Vec3 position{}; ///< Where it stopped: at the edge, or at the end.
    Math::Vec3 normal{};   ///< The edge's direction away from the wall, level; zero without a hit.
};

/// @brief The mesh as triangles and outlines, for drawing it. Plain data.
struct NavMeshShape
{
    std::vector<Math::Vec3> triangles{}; ///< Three corners per triangle.
    std::vector<Math::Vec3> outline{};   ///< Two ends per line: the walls and drops where the mesh ends.
};

/// @brief The surface an agent of one size can walk on: built from triangles, in square tiles so that a change in the
///        level rebuilds only the tiles around it.
///
/// Built the way most games do it (Recast): the level is cut into cells, the cells an agent fits on are joined into
/// regions, and those become polygons; paths are found over the polygons (Detour) and pulled straight.
/// - Building uses the job system (one job per tile) and gives the same mesh whatever the number of threads.
/// - A NavConnection must begin and end within neighbouring tiles (a tile is 64 cells wide), and reaches further only
///   by being split.
/// @par Thread safety
/// Not thread-safe, the queries included (they share search memory): use it from one thread at a time.
class NavMesh
{
public:
    /// @brief Builds a mesh.
    /// @param settings    The agent and the cell size.
    /// @param pieces      The level. Always in the same order for the same mesh.
    /// @param connections Jumps, ladders and doors.
    /// @param jobs        Builds the tiles. Used during the call only.
    /// @return The mesh (maybe without a single polygon), InvalidArgument for bad settings or a level too large for
    ///         its cells, or Unsupported without a navigation library.
    [[nodiscard]] static Result<std::unique_ptr<NavMesh>> build(const NavMeshSettings& settings,
                                                                std::span<const NavPiece> pieces,
                                                                std::span<const NavConnection> connections,
                                                                Jobs::JobSystem& jobs);

    /// @brief Reads a mesh written by save().
    /// @param data The file's bytes; anything may be in there.
    /// @return The mesh, ParseError if it isn't one or is damaged, or Unsupported (another version, no library).
    [[nodiscard]] static Result<std::unique_ptr<NavMesh>> load(std::span<const std::byte> data);

    /// @brief Frees the mesh. Its NavCrowds must be gone.
    ~NavMesh();

    NavMesh(const NavMesh&) = delete;            ///< Not copyable: crowds refer to it.
    NavMesh& operator=(const NavMesh&) = delete; ///< Not copyable.

    /// @brief The mesh as bytes, the same for the same level and settings.
    /// @return What load() reads.
    [[nodiscard]] std::vector<std::byte> save() const;

    /// @brief Builds again the tiles near what changed, with the settings it was made with.
    /// @param pieces      The whole level as it is now.
    /// @param connections Every connection as it is now.
    /// @param changed     Where something changed: around what was there before, and around what is there now.
    /// @param jobs        Builds the tiles.
    /// @return How many tiles were built, or why it couldn't (the mesh is then as before).
    Result<std::uint32_t> rebuild(std::span<const NavPiece> pieces, std::span<const NavConnection> connections,
                                  std::span<const Math::Aabb> changed, Jobs::JobSystem& jobs);

    /// @brief What it was built with.
    /// @return The settings.
    [[nodiscard]] const NavMeshSettings& settings() const noexcept;

    /// @brief navSourceHash() of what it was last built from, saved with it: tells whether it still fits a level.
    /// @return The hash.
    [[nodiscard]] std::uint64_t sourceHash() const noexcept;

    /// @brief Goes up when a rebuild() had to put the whole mesh together again, because it grew: NavCrowds made
    ///        before that can't be used any more, only destroyed.
    /// @return The number.
    [[nodiscard]] std::uint32_t generation() const noexcept;

    /// @brief How many tiles have something to walk on.
    /// @return The count.
    [[nodiscard]] std::uint32_t tileCount() const noexcept;

    /// @brief How many polygons it has, connections not counted.
    /// @return The count.
    [[nodiscard]] std::uint32_t polygonCount() const noexcept;

    /// @brief A tile's width.
    /// @return Metres.
    [[nodiscard]] float tileSize() const noexcept;

    /// @brief The connections, as last given.
    /// @return Them, by index.
    [[nodiscard]] std::span<const NavConnection> connections() const noexcept;

    /// @brief Opens or closes a connection for paths, without building anything.
    /// @param index   Which; one that doesn't exist does nothing.
    /// @param enabled Whether it can be used.
    void setConnectionEnabled(std::uint32_t index, bool enabled);

    /// @brief Whether both ends of a connection found the mesh.
    /// @param index Which.
    /// @return False when an end is too far from walkable ground, or the ends are too far apart.
    [[nodiscard]] bool connectionAttached(std::uint32_t index) const;

    /// @brief The point of the mesh nearest to a position.
    /// @param position Where.
    /// @param reach    How far to look sideways, metres; 0: a little more than the agent's size. Up and down it
    ///                 looks as far as the agent is tall, or this if that's more.
    /// @return The point, or nothing within reach.
    [[nodiscard]] std::optional<Math::Vec3> nearestPoint(const Math::Vec3& position, float reach = 0.0F) const;

    /// @brief The shortest way from one position to another.
    /// @param from Where it begins; must be near the mesh (nearestPoint()).
    /// @param to   Where it should end; must be near the mesh.
    /// @return The path (not `complete` when the two aren't connected), or NotFound when an end isn't near the mesh.
    [[nodiscard]] Result<NavPath> findPath(const Math::Vec3& from, const Math::Vec3& to) const;

    /// @brief Walks straight along the surface until something is in the way: whether one point can be walked to
    ///        directly from another. Doesn't use connections.
    /// @param from Where it begins; must be near the mesh.
    /// @param to   Where it goes (its height doesn't matter).
    /// @return Where it stopped, or NotFound when `from` isn't near the mesh.
    [[nodiscard]] Result<NavRaycast> raycast(const Math::Vec3& from, const Math::Vec3& to) const;

    /// @brief A random point of the whole mesh, every square metre equally likely (roofs nobody can reach included).
    /// @param random Where the chance comes from.
    /// @return The point, or nothing on an empty mesh.
    [[nodiscard]] std::optional<Math::Vec3> randomPoint(Math::Random& random) const;

    /// @brief A random point that can be walked to from another, for wandering.
    /// @param around Where from; must be near the mesh.
    /// @param radius How far away at most, metres.
    /// @param random Where the chance comes from.
    /// @return The point, or nothing when `around` isn't near the mesh.
    [[nodiscard]] std::optional<Math::Vec3> randomPointAround(const Math::Vec3& around, float radius,
                                                              Math::Random& random) const;

    /// @brief Its triangles and outline.
    /// @return Them, in world space.
    [[nodiscard]] NavMeshShape shape() const;

    /// @brief Backend state, defined in `src/Navigation/<Backend>/`.
    struct Impl;

    /// @brief Wraps a backend's state; for build() and load().
    /// @param impl The state.
    explicit NavMesh(std::unique_ptr<Impl> impl);

    /// @brief The backend's state, for NavCrowd.
    /// @return It.
    [[nodiscard]] Impl& impl() const noexcept
    {
        return *m_impl;
    }

private:
    std::unique_ptr<Impl> m_impl;
};

/// @brief A fingerprint of a level and settings: equal ones build the same mesh. The same on every build of the
///        engine for the same level (positions are compared to about a millimetre).
/// @param settings    The settings.
/// @param pieces      The level.
/// @param connections The connections (whether they're enabled doesn't count).
/// @return The hash.
[[nodiscard]] std::uint64_t navSourceHash(const NavMeshSettings& settings, std::span<const NavPiece> pieces,
                                          std::span<const NavConnection> connections);
} // namespace Meow2::Navigation
