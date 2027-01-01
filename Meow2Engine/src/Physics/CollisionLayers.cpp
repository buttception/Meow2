/// @file
/// @brief Named collision layers (CollisionLayers.h).

#include <Meow2/Physics/CollisionLayers.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <format>
#include <utility>

namespace Meow2::Physics
{
Result<CollisionLayers> CollisionLayers::create(const std::vector<CollisionLayerDesc>& layers)
{
    if (layers.size() + 1 > c_maxCollisionLayers)
    {
        return fail(
            ErrorCode::InvalidArgument,
            std::format("there can be {} collision layers besides \"Default\", not more", c_maxCollisionLayers - 1));
    }
    CollisionLayers made;
    for (const CollisionLayerDesc& layer : layers)
    {
        if (layer.name.empty())
        {
            return fail(ErrorCode::InvalidArgument, "a collision layer needs a name");
        }
        if (made.find(layer.name))
        {
            return fail(ErrorCode::InvalidArgument, std::format("there's a collision layer '{}' already", layer.name));
        }
        made.m_names.push_back(layer.name);
    }
    // Both directions of every pair, whichever of the two names it: the worlds need both to let them collide.
    for (std::size_t i = 0; i < layers.size(); ++i)
    {
        const std::size_t number = i + 1;
        for (const std::string& ignored : layers[i].ignores)
        {
            const std::optional<CollisionLayer> other = ignored.empty() ? std::nullopt : made.find(ignored);
            if (!other)
            {
                return fail(
                    ErrorCode::InvalidArgument,
                    std::format("the collision layer '{}' ignores '{}', which there isn't", layers[i].name, ignored));
            }
            made.m_masks[number] &= ~(1U << *other);
            made.m_masks[*other] &= ~(1U << number);
        }
    }
    return made;
}

std::optional<CollisionLayer> CollisionLayers::find(std::string_view name) const
{
    if (name.empty())
    {
        return CollisionLayer{0};
    }
    const auto found = std::ranges::find(m_names, name);
    return found != m_names.end() ? std::optional{static_cast<CollisionLayer>(found - m_names.begin())} : std::nullopt;
}

std::string_view layerNameOf(const Scene::Scene& scene, entt::entity entity)
{
    const auto& registry = scene.registry();
    for (entt::entity at = entity; at != entt::null && registry.valid(at);)
    {
        if (const auto* layer = registry.try_get<PhysicsLayer>(at))
        {
            return layer->layer;
        }
        const auto* parent = registry.try_get<Scene::Parent>(at);
        at = parent != nullptr ? parent->entity : entt::null;
    }
    return {};
}

CollisionLayer layerOf(const CollisionLayers* layers, const Scene::Scene& scene, entt::entity entity,
                       std::vector<std::string>& warnings)
{
    const std::string_view name = layerNameOf(scene, entity);
    if (const std::optional<CollisionLayer> found = (layers != nullptr ? *layers : CollisionLayers{}).find(name))
    {
        return *found;
    }
    const auto* named = scene.registry().try_get<Scene::NameComponent>(entity);
    std::string warning =
        std::format("{}: the project has no collision layer '{}'; it's in \"Default\"",
                    named != nullptr && !named->name.empty() ? named->name : std::string{"an entity"}, name);
    if (std::ranges::find(warnings, warning) == warnings.end()) // a tilemap makes a body per outline
    {
        warnings.push_back(std::move(warning));
    }
    return 0;
}
} // namespace Meow2::Physics
