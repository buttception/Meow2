/// @file
/// @brief navigationShapes() (NavigationLines.h).

#include "Editing/NavigationLines.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>

namespace Meow2::Editor
{
namespace
{
constexpr float c_lift = 0.04F;      ///< Metres above the surface.
constexpr int c_arcSteps = 12;       ///< Lines per link with an arc.
constexpr float c_arrowSize = 0.25F; ///< An arrowhead's length, metres.

Math::Vec3 along(const Math::Vec3& from, const Math::Vec3& direction, float distance)
{
    return {from.x + direction.x * distance, from.y + direction.y * distance, from.z + direction.z * distance};
}

/// @brief The nearest `most` of the shapes made of `corners` points each, by their first point; all when they fit.
/// @return Their numbers.
std::vector<std::size_t> nearest(std::span<const Math::Vec3> points, std::size_t corners, const Math::Vec3& eye,
                                 std::size_t most)
{
    std::vector<std::size_t> shapes(points.size() / corners);
    std::iota(shapes.begin(), shapes.end(), std::size_t{0});
    if (shapes.size() > most)
    {
        const auto distance = [&](std::size_t shape)
        {
            const Math::Vec3& at = points[shape * corners];
            const Math::Vec3 d{at.x - eye.x, at.y - eye.y, at.z - eye.z};
            return d.x * d.x + d.y * d.y + d.z * d.z;
        };
        std::ranges::nth_element(shapes, shapes.begin() + static_cast<std::ptrdiff_t>(most), {}, distance);
        shapes.resize(most);
    }
    return shapes;
}

/// @brief Two short lines that make the end of a line an arrow, lying in the surface's plane.
void addArrow(std::vector<Renderer::DebugLine>& lines, const Math::Vec3& from, const Math::Vec3& to,
              const Math::Vec3& up, const Math::Color& color)
{
    const Math::Vec3 d{to.x - from.x, to.y - from.y, to.z - from.z};
    const float length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (length < 1e-4F)
    {
        return;
    }
    const Math::Vec3 ahead{d.x / length, d.y / length, d.z / length};
    const Math::Vec3 side{ahead.y * up.z - ahead.z * up.y, ahead.z * up.x - ahead.x * up.z,
                          ahead.x * up.y - ahead.y * up.x};
    const Math::Vec3 back = along(to, ahead, -c_arrowSize);
    lines.push_back({.from = to, .to = along(back, side, c_arrowSize * 0.5F), .color = color});
    lines.push_back({.from = to, .to = along(back, side, -c_arrowSize * 0.5F), .color = color});
}
} // namespace

NavigationShapes navigationShapes(const Navigation::NavMeshShape& shape,
                                  std::span<const Navigation::NavLinkShape> links,
                                  std::span<const std::vector<Math::Vec3>> paths, const Math::Vec3& up,
                                  const Math::Vec3& eye, std::size_t maxTriangles, std::size_t maxLines)
{
    NavigationShapes shapes;
    for (const std::vector<Math::Vec3>& path : paths)
    {
        for (std::size_t i = 1; i < path.size(); ++i)
        {
            shapes.lines.push_back({.from = along(path[i - 1], up, 2.0F * c_lift),
                                    .to = along(path[i], up, 2.0F * c_lift),
                                    .color = c_navPathColor});
        }
    }
    for (const Navigation::NavLinkShape& link : links)
    {
        const Math::Color& color = link.enabled && link.attached ? c_navLinkColor : c_navDeadLinkColor;
        const int steps = link.arcHeight > 0.0F ? c_arcSteps : 1;
        const auto point = [&](int step)
        {
            const float t = static_cast<float>(step) / static_cast<float>(steps);
            const Math::Vec3 straight{std::lerp(link.start.x, link.end.x, t), std::lerp(link.start.y, link.end.y, t),
                                      std::lerp(link.start.z, link.end.z, t)};
            return along(straight, up, 2.0F * c_lift + link.arcHeight * 4.0F * t * (1.0F - t));
        };
        for (int step = 0; step < steps; ++step)
        {
            shapes.lines.push_back({.from = point(step), .to = point(step + 1), .color = color});
        }
        addArrow(shapes.lines, point(steps - 1), point(steps), up, color);
        if (link.bidirectional)
        {
            addArrow(shapes.lines, point(1), point(0), up, color);
        }
    }
    shapes.lines.resize(std::min(shapes.lines.size(), maxLines));
    for (const std::size_t edge : nearest(shape.outline, 2, eye, maxLines - shapes.lines.size()))
    {
        shapes.lines.push_back({.from = along(shape.outline[edge * 2], up, c_lift),
                                .to = along(shape.outline[edge * 2 + 1], up, c_lift),
                                .color = c_navEdgeColor});
    }
    for (const std::size_t triangle : nearest(shape.triangles, 3, eye, maxTriangles))
    {
        const Math::Vec3* corner = &shape.triangles[triangle * 3];
        shapes.triangles.push_back(
            {.corners = {along(corner[0], up, c_lift), along(corner[1], up, c_lift), along(corner[2], up, c_lift)},
             .color = c_navSurfaceColor});
    }
    return shapes;
}
} // namespace Meow2::Editor
