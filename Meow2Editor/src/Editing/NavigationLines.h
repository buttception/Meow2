#pragma once

/// @file
/// @brief navigationShapes(): a scene's navigation mesh, links and agents' ways, drawn in the editor viewport.

#include <Meow2/Graphics/Renderer/DebugLines.h>
#include <Meow2/Navigation/NavigationScene.h>

#include <cstddef>
#include <span>
#include <vector>

namespace Meow2::Editor
{
/// @brief The walkable surface: a see-through teal, apart from colliders (green) and sounds (light blue).
inline constexpr Math::Color c_navSurfaceColor{0.05F, 0.55F, 0.75F, 0.22F};

/// @brief Where the surface ends: walls and drops.
inline constexpr Math::Color c_navEdgeColor{0.1F, 0.8F, 1.0F, 1.0F};

/// @brief A link agents can take.
inline constexpr Math::Color c_navLinkColor{1.0F, 0.7F, 0.1F, 1.0F};

/// @brief A link that's off, or whose ends found no mesh.
inline constexpr Math::Color c_navDeadLinkColor{0.6F, 0.12F, 0.12F, 1.0F};

/// @brief The way an agent has before it.
inline constexpr Math::Color c_navPathColor{1.0F, 1.0F, 0.3F, 1.0F};

/// @brief What's drawn, in world space. Plain data.
struct NavigationShapes
{
    std::vector<Renderer::DebugTriangle> triangles{}; ///< The surface.
    std::vector<Renderer::DebugLine> lines{};         ///< The ways and links first, then the edges.
};

/// @brief Draws a scene's navigation: the surface see-through with its edges, each NavLink as an arc with an arrow at
///        the end it leads to (both ends when it's used both ways), and each agent's way.
/// @param shape        The mesh (NavigationScene::shape()).
/// @param links        The links.
/// @param paths        The agents' ways, corner by corner.
/// @param up           Towards the viewer from the surface, which is lifted by a hand's breadth so it doesn't lie in
///                     the ground: +Y, or -Z in a 2D scene.
/// @param eye          Where it's seen from: of a mesh too large to draw whole, the nearest part is drawn.
/// @param maxTriangles The most triangles.
/// @param maxLines     The most lines.
/// @return The shapes.
[[nodiscard]] NavigationShapes navigationShapes(const Navigation::NavMeshShape& shape,
                                                std::span<const Navigation::NavLinkShape> links,
                                                std::span<const std::vector<Math::Vec3>> paths, const Math::Vec3& up,
                                                const Math::Vec3& eye, std::size_t maxTriangles, std::size_t maxLines);
} // namespace Meow2::Editor
