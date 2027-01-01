/// @file
/// @brief Registering the physics components (PhysicsComponents.h).

#include <Meow2/Physics/CollisionLayers.h>
#include <Meow2/Physics/PhysicsComponents.h>

namespace Meow2::Physics
{
void registerPhysicsComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    registry.add(component<RigidBody>(
        "RigidBody", 1,
        {field<RigidBody>("motion", [](RigidBody& c) -> auto& { return c.motion; }),
         field<RigidBody>("mass", [](RigidBody& c) -> auto& { return c.mass; }),
         field<RigidBody>("linearDamping", [](RigidBody& c) -> auto& { return c.linearDamping; }),
         field<RigidBody>("angularDamping", [](RigidBody& c) -> auto& { return c.angularDamping; }),
         field<RigidBody>("gravityScale", [](RigidBody& c) -> auto& { return c.gravityScale; }),
         field<RigidBody>("continuous", [](RigidBody& c) -> auto& { return c.continuous; }),
         field<RigidBody>("allowSleep", [](RigidBody& c) -> auto& { return c.allowSleep; })}));

    Scene::ComponentDesc collider = component<Collider>(
        "Collider", 2,
        {field<Collider>("shape", [](Collider& c) -> auto& { return c.shape; }),
         field<Collider>("center", [](Collider& c) -> auto& { return c.center; }),
         field<Collider>("size", [](Collider& c) -> auto& { return c.size; }),
         field<Collider>("radius", [](Collider& c) -> auto& { return c.radius; }),
         field<Collider>("height", [](Collider& c) -> auto& { return c.height; }),
         field<Collider>("friction", [](Collider& c) -> auto& { return c.friction; }),
         field<Collider>("restitution", [](Collider& c) -> auto& { return c.restitution; }),
         field<Collider>("sensor", [](Collider& c) -> auto& { return c.sensor; }),
         Scene::withAssetKind(field<Collider>("heightMap", [](Collider& c) -> auto& { return c.heightMap; }),
                              "texture")});
    // Version 2 added height fields (`heightMap`, shape `heightField`). An older build sees a box of the same size.
    collider.migrations.push_back({.from = 1,
                                   .up = [](Scene::FieldTable& table) { table.emplace("heightMap", std::string{}); },
                                   .down =
                                       [](Scene::FieldTable& table)
                                   {
                                       table.erase("heightMap");
                                       if (const auto found = table.find("shape");
                                           found != table.end() &&
                                           found->second == Scene::FieldValue{std::string{"heightField"}})
                                       {
                                           found->second = std::string{"box"};
                                       }
                                   }});
    registry.add(std::move(collider));

    registry.add(
        component<Joint>("Joint", 1,
                         {field<Joint>("type", [](Joint& c) -> auto& { return c.type; }),
                          field<Joint>("connected", [](Joint& c) -> auto& { return c.connected; }),
                          field<Joint>("anchor", [](Joint& c) -> auto& { return c.anchor; }),
                          field<Joint>("axis", [](Joint& c) -> auto& { return c.axis; }),
                          field<Joint>("limited", [](Joint& c) -> auto& { return c.limited; }),
                          field<Joint>("minLimit", [](Joint& c) -> auto& { return c.minLimit; }),
                          field<Joint>("maxLimit", [](Joint& c) -> auto& { return c.maxLimit; }),
                          field<Joint>("connectedAnchor", [](Joint& c) -> auto& { return c.connectedAnchor; })}));

    registry.add(component<CharacterController>(
        "CharacterController", 1,
        {field<CharacterController>("height", [](CharacterController& c) -> auto& { return c.height; }),
         field<CharacterController>("radius", [](CharacterController& c) -> auto& { return c.radius; }),
         field<CharacterController>("maxSlope", [](CharacterController& c) -> auto& { return c.maxSlope; }),
         field<CharacterController>("stepHeight", [](CharacterController& c) -> auto& { return c.stepHeight; }),
         field<CharacterController>("moveSpeed", [](CharacterController& c) -> auto& { return c.moveSpeed; }),
         field<CharacterController>("jumpSpeed", [](CharacterController& c) -> auto& { return c.jumpSpeed; }),
         field<CharacterController>("playerInput", [](CharacterController& c) -> auto& { return c.playerInput; })}));

    registry.add(component<PhysicsLayer>(
        "PhysicsLayer", 1,
        {withAssetKind(field<PhysicsLayer>("layer", [](PhysicsLayer& c) -> auto& { return c.layer; }),
                       "collisionLayer")}));
}
} // namespace Meow2::Physics
