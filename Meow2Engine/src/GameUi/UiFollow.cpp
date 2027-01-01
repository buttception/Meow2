/// @file
/// @brief Placing the UI's followers (UiFollow.h).

#include <Meow2/GameUi/UiEffects.h>
#include <Meow2/GameUi/UiFollow.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <cmath>

namespace Meow2::GameUi
{
UiPlacements placeFollowers(const Scene::Scene& scene, const UiFollowView& view, const UiTargetBounds& bounds)
{
    UiPlacements placements;
    const Scene::Scene::Registry& registry = scene.registry();
    if (view.width <= 0.0F || view.height <= 0.0F)
    {
        return placements;
    }
    for (const auto [entity, follow] : registry.view<const UiFollow>().each())
    {
        const entt::entity canvas = canvasOf(scene, entity);
        if (canvas == entt::null || canvas == entity || registry.all_of<UiWorldCanvas>(canvas))
        {
            continue;
        }
        const Scene::WorldTransform* target =
            registry.valid(follow.target) ? registry.try_get<Scene::WorldTransform>(follow.target) : nullptr;
        if (target == nullptr)
        {
            if (view.playing)
            {
                placements[entity].hidden = true; // it has been destroyed, or isn't chosen yet
            }
            continue;
        }
        const float scale = canvasScale(registry.get<UiCanvas>(canvas), view.width, view.height);
        Math::Vec3 point{target->matrix._41, target->matrix._42, target->matrix._43};
        float radius = 0.0F;
        if (follow.fit && bounds)
        {
            if (const std::optional<Math::Sphere> sphere = bounds(follow.target))
            {
                point = sphere->center;
                radius = sphere->radius;
            }
        }
        point = {point.x + follow.offset.x, point.y + follow.offset.y, point.z + follow.offset.z};
        const float margin = follow.stayOnScreen ? std::max(follow.edgeMargin, 0.0F) * scale : 0.0F;
        const Math::ScreenPlace place =
            Math::placeOnScreen(view.camera, view.lens, view.width / view.height, point,
                                std::min(margin / view.width, 0.45F), std::min(margin / view.height, 0.45F));
        // In view while any of it is: a large ship half out of the picture keeps its brackets.
        const float reach = radius * place.heightPerMeter * view.height; // the sphere's radius in pixels
        const float x = place.x * view.width;
        const float y = (1.0F - place.y) * view.height;
        const bool inView = !place.behind && x + reach >= 0.0F && x - reach <= view.width && y + reach >= 0.0F &&
                            y - reach <= view.height;
        const bool waiting = follow.stayOnScreen && place.atEdge;
        const bool tooFar = follow.maxDistance > 0.0F && place.distance > follow.maxDistance;
        UiPlacement& placement = placements[entity];
        placement.hidden = tooFar || (!inView && !follow.stayOnScreen);
        placement.moved = true;
        // On a bulging canvas, where it has to be laid out to show there.
        const Math::Vec2 laidOut =
            lensSource(canvasLens(scene, canvas), {view.width, view.height},
                       {waiting ? place.edgeX * view.width : x, waiting ? (1.0F - place.edgeY) * view.height : y});
        placement.x = laidOut.x;
        placement.y = laidOut.y;
        if (follow.fit && !waiting)
        {
            // Not past the screen's own size: inside the sphere it would grow without end.
            const float size = std::clamp(2.0F * (reach + follow.padding * scale),
                                          std::max(follow.minSize, 0.0F) * scale, 2.0F * (view.width + view.height));
            placement.width = size;
            placement.height = size;
        }
        else if (follow.fit)
        {
            placement.width = std::max(follow.minSize, 0.0F) * scale;
            placement.height = placement.width;
        }
        if (follow.frame != entt::null)
        {
            placements[follow.frame].hidden = waiting;
        }
        if (follow.pointer != entt::null)
        {
            UiPlacement& pointer = placements[follow.pointer];
            pointer.hidden = !waiting;
            // From anticlockwise from the right to clockwise from the top, as a UiArc counts.
            pointer.turn = 90.0F - Math::toDegrees(place.angle);
        }
    }
    return placements;
}
} // namespace Meow2::GameUi
