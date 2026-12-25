/// @file
/// @brief The navigation components' and setting's registration (NavigationComponents.h).

#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Scene/ComponentRegistry.h>

#include <utility>

namespace Meow2::Navigation
{
NavigationSettings navigationSettings(const Scene::Scene& scene)
{
    const NavigationSettings* settings = scene.registry().ctx().find<NavigationSettings>();
    return settings != nullptr ? *settings : NavigationSettings{};
}

void setNavigationSettings(Scene::Scene& scene, const NavigationSettings& settings)
{
    scene.registry().ctx().insert_or_assign(settings);
}

void registerNavigationComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    using A = NavAgent;
    registry.add(component<A>("NavAgent", 1,
                              {field<A>("speed", [](A& c) -> auto& { return c.speed; }),
                               field<A>("acceleration", [](A& c) -> auto& { return c.acceleration; }),
                               field<A>("stoppingDistance", [](A& c) -> auto& { return c.stoppingDistance; }),
                               field<A>("radius", [](A& c) -> auto& { return c.radius; }),
                               field<A>("avoid", [](A& c) -> auto& { return c.avoid; }),
                               field<A>("turnSpeed", [](A& c) -> auto& { return c.turnSpeed; }),
                               field<A>("target", [](A& c) -> auto& { return c.target; })}));
    using L = NavLink;
    registry.add(component<L>("NavLink", 1,
                              {field<L>("end", [](L& c) -> auto& { return c.end; }),
                               field<L>("bidirectional", [](L& c) -> auto& { return c.bidirectional; }),
                               field<L>("radius", [](L& c) -> auto& { return c.radius; }),
                               field<L>("arcHeight", [](L& c) -> auto& { return c.arcHeight; }),
                               field<L>("enabled", [](L& c) -> auto& { return c.enabled; })}));
    using O = NavObstacle;
    registry.add(component<O>("NavObstacle", 1, {field<O>("enabled", [](O& c) -> auto& { return c.enabled; })}));

    using N = NavigationSettings;
    Scene::ComponentDesc setting =
        component<N>("Navigation", 1,
                     {field<N>("agentRadius", [](N& c) -> auto& { return c.mesh.agentRadius; }),
                      field<N>("agentHeight", [](N& c) -> auto& { return c.mesh.agentHeight; }),
                      field<N>("maxSlope", [](N& c) -> auto& { return c.mesh.maxSlope; }),
                      field<N>("stepHeight", [](N& c) -> auto& { return c.mesh.stepHeight; }),
                      field<N>("cellSize", [](N& c) -> auto& { return c.mesh.cellSize; }),
                      field<N>("flatMargin", [](N& c) -> auto& { return c.flatMargin; }),
                      Scene::withAssetKind(field<N>("baked", [](N& c) -> auto& { return c.baked; }), "navigation")});
    setting.setting = true;
    setting.settingOf = [](Scene::Scene& scene) -> void*
    {
        return &scene.registry().ctx().emplace<NavigationSettings>();
    };
    setting.findSetting = [](const Scene::Scene& scene) -> const void*
    {
        return scene.registry().ctx().find<NavigationSettings>();
    };
    setting.settingDefault = []() -> const void*
    {
        static const NavigationSettings c_default{};
        return &c_default;
    };
    registry.add(std::move(setting));
}
} // namespace Meow2::Navigation
