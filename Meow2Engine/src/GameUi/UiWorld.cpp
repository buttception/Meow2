/// @file
/// @brief Canvases in the world (UiWorld.h).

#include <Meow2/GameUi/UiEffects.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiWorld.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <cmath>

namespace Meow2::GameUi
{
namespace
{
/// @brief Below this bend (radians) a panel is flat: its cylinder would be too large for floats to tell apart.
constexpr float c_flat = 0.01F;
/// @brief The most a page may measure, units: far past any use, but it keeps absurd values from a script finite.
constexpr float c_maxPage = 65536.0F;

/// @brief A positive, finite number, or a stand-in.
float positive(float value, float otherwise) noexcept
{
    return std::isfinite(value) && value > 0.0F ? value : otherwise;
}

/// @brief The length of a matrix's row (an axis of its space in the world).
float rowLength(float x, float y, float z) noexcept
{
    return std::hypot(x, y, z);
}
} // namespace

std::optional<UiPanel> worldPanel(const Scene::Scene& scene, entt::entity canvas)
{
    const Scene::Scene::Registry& registry = scene.registry();
    if (!registry.valid(canvas) || !registry.all_of<UiCanvas>(canvas))
    {
        return std::nullopt;
    }
    const UiWorldCanvas* settings = registry.try_get<UiWorldCanvas>(canvas);
    const Scene::WorldTransform* place = registry.try_get<Scene::WorldTransform>(canvas);
    if (settings == nullptr || place == nullptr)
    {
        return std::nullopt;
    }
    const float degrees = std::isfinite(settings->curve) ? std::clamp(settings->curve, -350.0F, 350.0F) : 0.0F;
    const float bend = Math::toRadians(degrees);
    return UiPanel{.canvas = canvas,
                   .world = place->matrix,
                   .width = positive(settings->width, 1.0F),
                   .height = positive(settings->height, 1.0F),
                   .unitsPerMeter = positive(settings->unitsPerMeter, 1000.0F),
                   .bend = std::abs(bend) < c_flat ? 0.0F : bend,
                   .facing = settings->facing,
                   .onTop = settings->onTop,
                   .brightness = std::max(settings->brightness, 0.0F),
                   .lens = canvasLens(scene, canvas)};
}

std::vector<UiPanel> worldPanels(const Scene::Scene& scene)
{
    const Scene::Scene::Registry& registry = scene.registry();
    std::vector<UiPanel> panels;
    for (const entt::entity entity : registry.view<const UiWorldCanvas>())
    {
        const UiRect* rect = registry.try_get<UiRect>(entity);
        if ((rect != nullptr && !rect->visible) || canvasOf(scene, entity) != entity)
        {
            continue;
        }
        if (std::optional<UiPanel> panel = worldPanel(scene, entity))
        {
            panels.push_back(*panel);
        }
    }
    std::ranges::sort(panels, [&scene](const UiPanel& a, const UiPanel& b)
                      { return scene.idOf(a.canvas) < scene.idOf(b.canvas); });
    return panels;
}

Math::Vec2 panelPage(const UiPanel& panel) noexcept
{
    return {std::min(panel.width * panel.unitsPerMeter, c_maxPage),
            std::min(panel.height * panel.unitsPerMeter, c_maxPage)};
}

Math::Mat4 panelMatrix(const UiPanel& panel, const Math::Transform& camera) noexcept
{
    if (panel.facing == UiFacing::Fixed)
    {
        return panel.world;
    }
    // The entity's place and size with the camera's rotation: the reader is at −Z, so the panel's +Z is the way the
    // camera looks. Turned like the camera rather than towards its position, a panel at the picture's side isn't
    // skewed.
    const Math::Mat4& m = panel.world;
    Math::Quat rotation = camera.rotation;
    if (panel.facing == UiFacing::CameraUpright)
    {
        const Math::Vec3 ahead = Math::rotate(camera.rotation, {0.0F, 0.0F, 1.0F});
        const Math::Vec3 up = Math::rotate(camera.rotation, {0.0F, 1.0F, 0.0F});
        // Looking straight down or up, "ahead" has no direction along the ground; the picture's up does.
        const bool steep = std::hypot(ahead.x, ahead.z) < 1e-3F;
        const float yaw =
            steep ? std::atan2(up.x * (ahead.y < 0.0F ? 1.0F : -1.0F), up.z * (ahead.y < 0.0F ? 1.0F : -1.0F))
                  : std::atan2(ahead.x, ahead.z);
        rotation = Math::fromEuler({0.0F, yaw, 0.0F});
    }
    return Math::storeMat4(Math::toMatrix(Math::Transform{
        .position = {m._41, m._42, m._43},
        .rotation = rotation,
        .scale = {rowLength(m._11, m._12, m._13), rowLength(m._21, m._22, m._23), rowLength(m._31, m._32, m._33)}}));
}

Math::Vec3 panelPoint(const UiPanel& panel, float x, float y) noexcept
{
    const float along = x / panel.unitsPerMeter - panel.width * 0.5F;
    const float up = panel.height * 0.5F - y / panel.unitsPerMeter;
    if (panel.bend == 0.0F)
    {
        return {along, up, 0.0F};
    }
    const float radius = panel.width / panel.bend;
    const float angle = along / radius;
    return {radius * std::sin(angle), up, -radius * (1.0F - std::cos(angle))};
}

std::optional<UiPanelHit> hitPanel(const UiPanel& panel, const Math::Mat4& world, const Math::Ray& ray) noexcept
{
    using namespace DirectX;
    XMVECTOR determinant{};
    const XMMATRIX inverse = XMMatrixInverse(&determinant, Math::load(world));
    if (std::abs(XMVectorGetX(determinant)) < 1e-20F)
    {
        return std::nullopt; // scaled to nothing
    }
    // The direction isn't made a unit again, so a distance along the local ray is the same one along the world's.
    const Math::Vec3 o = Math::storeVec3(XMVector3TransformCoord(Math::load(ray.origin), inverse));
    const Math::Vec3 d = Math::storeVec3(XMVector3TransformNormal(Math::load(ray.direction), inverse));
    std::optional<UiPanelHit> best;
    const auto consider = [&](float t)
    {
        if (!(t > 0.0F) || !std::isfinite(t) || (best && best->distance <= t))
        {
            return;
        }
        const Math::Vec3 p{o.x + d.x * t, o.y + d.y * t, o.z + d.z * t};
        float along = p.x;
        if (panel.bend != 0.0F)
        {
            const float radius = panel.width / panel.bend;
            along = std::atan2(p.x / radius, (p.z + radius) / radius) * radius;
        }
        if (std::abs(along) <= panel.width * 0.5F && std::abs(p.y) <= panel.height * 0.5F)
        {
            const Math::Vec2 at = lensSource(panel.lens, panelPage(panel),
                                             {(along + panel.width * 0.5F) * panel.unitsPerMeter,
                                              (panel.height * 0.5F - p.y) * panel.unitsPerMeter});
            best = UiPanelHit{.x = at.x, .y = at.y, .distance = t};
        }
    };
    if (panel.bend == 0.0F)
    {
        consider(-o.z / d.z);
        return best;
    }
    // The bend's cylinder: x² + (z + R)² = R², met at most twice; the nearer meeting that's on the page counts.
    const float radius = panel.width / panel.bend;
    const float oz = o.z + radius;
    const float a = d.x * d.x + d.z * d.z;
    const float b = o.x * d.x + oz * d.z;
    const float c = o.x * o.x + oz * oz - radius * radius;
    const float root = b * b - a * c;
    if (a <= 0.0F || root < 0.0F)
    {
        return std::nullopt;
    }
    consider((-b - std::sqrt(root)) / a);
    consider((-b + std::sqrt(root)) / a);
    return best;
}
} // namespace Meow2::GameUi
