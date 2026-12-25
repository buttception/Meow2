#pragma once

/// @file
/// @brief Where a scene's colliders find their shapes: meshes, height maps and tilemaps, from the components of
///        modules the physics and the navigation don't know.

#include <Meow2/Game/GameWorld.h>
#include <Meow2/Navigation/NavGeometry.h>

namespace Meow2::Game
{
/// @brief The shapes of a world's colliders: a mesh Collider uses what its entity shows (MeshRenderer), a height field
///        a grayscale texture of the project (decoded at each call), a tilemap Collider2D the entity's Tilemap.
/// @param world The world; must outlive the result.
/// @return Functions that find them.
[[nodiscard]] Navigation::NavGeometrySource shapesOf(GameWorld& world);
} // namespace Meow2::Game
