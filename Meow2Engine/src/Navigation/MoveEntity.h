#pragma once

/// @file
/// @brief What moving agents share: where an entity is in the world, and putting it somewhere else.

#include <Meow2/Math/Transform.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>
#include <entt/entity/entity.hpp>

#include <optional>

namespace Meow2::Navigation::Detail
{
/// @brief An entity's place in the world.
/// @param scene  The scene, its transforms up to date.
/// @param entity The entity; it may be gone.
/// @return It, or nothing without one.
[[nodiscard]] inline std::optional<Math::Transform> worldOf(const Scene::Scene& scene, entt::entity entity)
{
    const auto& registry = scene.registry();
    const auto* world = registry.valid(entity) ? registry.try_get<Scene::WorldTransform>(entity) : nullptr;
    return world != nullptr ? Math::fromMatrix(DirectX::XMLoadFloat4x4(&world->matrix)) : std::nullopt;
}

/// @brief Moves an entity by its transform to a place in the world. Its scale stays.
/// @param scene      The scene.
/// @param transforms Told about it.
/// @param entity     The entity.
/// @param position   Where, in the world.
/// @param rotation   How it's turned, in the world.
inline void moveEntity(Scene::Scene& scene, Scene::TransformHierarchy& transforms, entt::entity entity,
                       const Math::Vec3& position, const Math::Quat& rotation)
{
    auto& registry = scene.registry();
    const auto* local = registry.try_get<Scene::LocalTransform>(entity);
    const std::optional<Math::Transform> world = worldOf(scene, entity);
    if (local == nullptr || !world)
    {
        return;
    }
    Math::Transform next{.position = position, .rotation = rotation, .scale = world->scale};
    if (const auto* parent = registry.try_get<Scene::Parent>(entity))
    {
        if (const auto* parentWorld = registry.try_get<Scene::WorldTransform>(parent->entity))
        {
            // Row vectors: world = local × parentWorld, so local = world × parentWorld⁻¹.
            const DirectX::XMMATRIX inverse =
                DirectX::XMMatrixInverse(nullptr, DirectX::XMLoadFloat4x4(&parentWorld->matrix));
            next = Math::fromMatrix(DirectX::XMMatrixMultiply(Math::toMatrix(next), inverse)).value_or(next);
        }
    }
    next.scale = local->value.scale;
    transforms.setLocal(entity, next);
}
} // namespace Meow2::Navigation::Detail
