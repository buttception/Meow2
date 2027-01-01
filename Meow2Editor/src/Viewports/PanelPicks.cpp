#include "Viewports/PanelPicks.h"

#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiWorld.h>
#include <Meow2/Math/Ray.h>

#include <algorithm>
#include <functional>
#include <optional>

namespace Meow2::Editor
{
std::vector<entt::entity> withPanels(const Scene::Scene& scene, const PickView& view, const PickResult& result,
                                     std::span<const entt::entity> entities)
{
    std::vector<entt::entity> merged;
    const std::vector<GameUi::UiPanel> panels = GameUi::worldPanels(scene);
    const Math::CameraMatrices matrices = Math::cameraMatrices(view.camera, view.lens, view.width / view.height);
    const Math::Ray ray = Math::rayFromScreen(static_cast<float>(result.x) + 0.5F, static_cast<float>(result.y) + 0.5F,
                                              matrices, Math::Viewport{.width = view.width, .height = view.height});
    struct Found
    {
        entt::entity canvas = entt::null;
        entt::entity element = entt::null;
        float depth = 0.0F; // reversed Z as the pick's, larger is nearer; above 1: on top of everything
    };
    std::vector<Found> found;
    for (const GameUi::UiPanel& panel : panels)
    {
        const std::optional<GameUi::UiPanelHit> hit =
            GameUi::hitPanel(panel, GameUi::panelMatrix(panel, view.camera), ray);
        if (!hit)
        {
            continue;
        }
        const Math::Vec3 at{ray.origin.x + ray.direction.x * hit->distance,
                            ray.origin.y + ray.direction.y * hit->distance,
                            ray.origin.z + ray.direction.z * hit->distance};
        const Math::Vec3 ndc =
            Math::storeVec3(DirectX::XMVector3TransformCoord(Math::load(at), Math::load(matrices.viewProjection)));
        const Math::Vec2 page = GameUi::panelPage(panel);
        std::vector<GameUi::UiElement> elements;
        GameUi::layoutCanvas(scene, panel.canvas, page.x, page.y, 1.0F, elements);
        found.push_back({.canvas = panel.canvas,
                         .element = GameUi::elementAt(elements, hit->x, hit->y),
                         .depth = panel.onTop ? 2.0F + ndc.z : ndc.z});
    }
    std::ranges::sort(found, std::greater{}, &Found::depth);
    std::size_t next = 0;
    const auto addPanelsDownTo = [&](float depth)
    {
        for (; next < found.size() && found[next].depth >= depth; ++next)
        {
            merged.push_back(found[next].canvas);
            if (found[next].element != entt::null)
            {
                merged.push_back(found[next].element);
            }
        }
    };
    for (std::size_t i = 0; i < entities.size(); ++i)
    {
        // A mesh only near the cursor comes after every panel under it.
        addPanelsDownTo(result.hits[i].distance > 0 ? 0.0F : result.hits[i].depth);
        merged.push_back(entities[i]);
    }
    addPanelsDownTo(-1.0F);
    return merged;
}
} // namespace Meow2::Editor
