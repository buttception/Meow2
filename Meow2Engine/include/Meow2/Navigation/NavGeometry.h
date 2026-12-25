#pragma once

/// @file
/// @brief The shapes a NavMesh is built from: made by hand, or taken from a scene's colliders, 3D or 2D.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Math/Transform.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Navigation/NavMesh.h>
#include <Meow2/Physics/PhysicsScene.h>
#include <Meow2/Physics2D/PhysicsScene2D.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <span>
#include <vector>

namespace Meow2::Navigation
{
/// @brief A piece from triangles, with its bounds and hash.
/// @param vertices World positions.
/// @param indices  Three per triangle, clockwise seen from the front; must be within `vertices`.
/// @param walkable Whether its upward faces can be walked on.
/// @return The piece.
[[nodiscard]] NavPiece navTriangles(std::vector<Math::Vec3> vertices, std::vector<std::uint32_t> indices,
                                    bool walkable = true);

/// @brief A piece from a closed convex shape: everything inside it is blocked. Its triangles may be wound any way.
/// @param vertices World positions.
/// @param indices  Three per triangle; must be within `vertices`.
/// @param walkable Whether its upward faces can be walked on.
/// @return The piece.
[[nodiscard]] NavPiece navSolid(std::vector<Math::Vec3> vertices, std::vector<std::uint32_t> indices,
                                bool walkable = true);

/// @brief A box.
/// @param at       Where its centre is and how it's turned and scaled.
/// @param size     Its full size before scaling, metres.
/// @param walkable Whether its top can be walked on.
/// @return The piece.
[[nodiscard]] NavPiece navBox(const Math::Transform& at, const Math::Vec3& size, bool walkable = true);

/// @brief A capsule standing along its local Y, or a sphere.
/// @param at         Where its centre is and how it's turned (its scale is ignored).
/// @param radius     Metres.
/// @param halfHeight Half the length of its straight part, metres; 0: a sphere.
/// @param walkable   Whether its top can be walked on.
/// @return The piece.
[[nodiscard]] NavPiece navCapsule(const Math::Transform& at, float radius, float halfHeight, bool walkable = true);

/// @brief How the plane of a 2D scene lies in a navigation mesh: seen from above, X stays X and Y becomes Z.
/// @param point A point of the scene (its Z is dropped).
/// @return The point on the ground, y = 0.
[[nodiscard]] constexpr Math::Vec3 planeToNav(const Math::Vec3& point) noexcept
{
    return {point.x, 0.0F, point.y};
}

/// @brief The way back from planeToNav().
/// @param point A point of the mesh (its height is dropped).
/// @param z     The Z the scene's point gets.
/// @return The point of the scene.
[[nodiscard]] constexpr Math::Vec3 navToPlane(const Math::Vec3& point, float z = 0.0F) noexcept
{
    return {point.x, point.z, z};
}

/// @brief The settings a 2D scene's mesh is really built with: heights, steps and slopes mean nothing seen from above,
///        so they're set to what suits the walls navPieces() makes.
/// @param settings The scene's.
/// @return Them with the radius and cell size kept.
[[nodiscard]] NavMeshSettings flatSettings(const NavMeshSettings& settings) noexcept;

/// @brief The ground of a 2D scene: a flat square around everything, in steps of a few metres so that it doesn't
///        change with every collider.
/// @param pieces      The scene's walls.
/// @param connections Its links, which must be on the ground too.
/// @param margin      How far it goes beyond them, metres.
/// @return The ground; around the origin when there are no walls.
[[nodiscard]] NavPiece flatGround(std::span<const NavPiece> pieces, std::span<const NavConnection> connections,
                                  float margin);

/// @brief Where colliders' shapes are found, as physics finds them. Plain data; what it refers to must outlive it.
struct NavGeometrySource
{
    const Physics::CollisionMeshes* meshes = nullptr; ///< The triangles of mesh Colliders; null: they're skipped.
    Physics::MeshOfEntity meshOf{};     ///< Which mesh an entity shows; unset: mesh Colliders are skipped.
    Physics::HeightMapOf heightMapOf{}; ///< Height fields' heights; unset: they're skipped.
    Physics2D::TilesOfEntity tilesOf{}; ///< Tilemap colliders' cells; unset: they're skipped.
};

/// @brief Whether an entity's collider counts for navigation, and how. Plain data.
struct NavRole
{
    bool blocks = false;  ///< It has a shape in the mesh.
    bool moving = false;  ///< It's part of a moving body: it counts where it rests.
    bool walkable = true; ///< Its top can be walked on.
};

/// @brief An entity's part in its scene's navigation: a static Collider (Collider2D in a 2D scene) blocks, and so
///        does one on a moving body with a NavObstacle. Sensors, one-way platforms, characters and agents don't.
/// @param scene  The scene.
/// @param entity The entity.
/// @return Its part.
[[nodiscard]] NavRole navRoleOf(const Scene::Scene& scene, entt::entity entity);

/// @brief A number that changes when an entity's navPieces() would: from its collider and its world matrix, without
///        making any triangles.
/// @param scene  The scene.
/// @param entity The entity.
/// @param source Where its tiles are found.
/// @return The number.
[[nodiscard]] std::uint64_t navFingerprint(const Scene::Scene& scene, entt::entity entity,
                                           const NavGeometrySource& source);

/// @brief The shapes of an entity's collider, in world space: the Collider's, or in a 2D scene the Collider2D's as
///        walls standing on the flat ground (planeToNav()).
/// @param scene    The scene, its world transforms up to date.
/// @param entity   The entity; its navRoleOf() says it blocks.
/// @param walkable NavRole::walkable.
/// @param cellSize The mesh's cells: how thick lines without a width become.
/// @param source   Where meshes, heights and tiles are found.
/// @return The pieces, large meshes split into several; none for a shape that can't be made.
[[nodiscard]] std::vector<NavPiece> navPieces(const Scene::Scene& scene, entt::entity entity, bool walkable,
                                              float cellSize, const NavGeometrySource& source);
} // namespace Meow2::Navigation
