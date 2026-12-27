#pragma once
/// @file
/// @brief EntityRecord: entities as plain data, to make them again: undoing a delete, duplicating, prefabs, spawning.

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/PrefabLink.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Meow2::Scene
{
/// @brief One saved entity as it was: enough to make it again with the same ID or, after renumberEntities(), another.
///        Plain data.
struct EntityRecord
{
    EntityId id;                                                ///< Its ID.
    std::string name;                                           ///< Its name (may be empty).
    std::vector<std::pair<std::string, FieldTable>> components; ///< Registered components, by name, all fields.
    std::vector<UnknownComponent> unknown;                      ///< Components this build doesn't know.
    std::optional<PrefabLink> prefab{};                         ///< Its place in a prefab copy, if it's in one.
    std::optional<MissingPrefab> missing{};                     ///< On the root of a copy whose prefab is missing.
};

/// @brief Records an entity and every saved entity under it.
/// @param scene    The scene.
/// @param registry The components to record.
/// @param root     The entity.
/// @return The records, parents before their children, the root first. The root's Parent is recorded like the others'.
/// @pre `scene.contains(root)` (asserted).
[[nodiscard]] std::vector<EntityRecord> recordEntities(const Scene& scene, const ComponentRegistry& registry,
                                                       entt::entity root);

/// @brief Points every reference to an entity (fields of FieldType::Entity) somewhere else.
/// @param registry The components.
/// @param record   The record to change.
/// @param newIdOf  The new ID of an entity, its own to leave it, or an invalid one to name none.
void remapReferences(const ComponentRegistry& registry, EntityRecord& record,
                     const std::function<EntityId(EntityId)>& newIdOf);

/// @brief Gives recorded entities new IDs and points the references between them at those.
///
/// The entities of a prefab copy that's in the records whole get the IDs that belong to its new root
/// (prefabEntityId()). One whose copy's root isn't in the records becomes an ordinary entity.
/// @param registry The components.
/// @param records  The records to change.
/// @param newId    Makes an ID; called for the first record first.
/// @param outside  What references to entities outside the records become: kept (true) or none (false).
void renumberEntities(const ComponentRegistry& registry, std::vector<EntityRecord>& records,
                      const std::function<EntityId()>& newId, bool outside = true);

/// @brief Makes recorded entities.
/// @param scene     Where; its components must be registered.
/// @param hierarchy The scene's transform hierarchy; entities with a LocalTransform join it.
/// @param registry  The components.
/// @param records   The entities.
/// @param warnings  Receives a line per value that couldn't be set.
/// @return The entities, in the records' order; or ErrorCode::AlreadyExists or ErrorCode::InvalidArgument, with nothing
///         made, when an ID is taken or invalid.
[[nodiscard]] Result<std::vector<entt::entity>> createEntities(Scene& scene, TransformHierarchy& hierarchy,
                                                               const ComponentRegistry& registry,
                                                               const std::vector<EntityRecord>& records,
                                                               std::vector<std::string>& warnings);

/// @brief Changes an entity and those under it, in place, into what records say: entities that exist (by ID) get the
///        records' components and names, missing ones are made, and those the records don't have are destroyed.
///        Handles to entities that stay are still good, so nothing that refers to them notices.
/// @param scene     The scene.
/// @param hierarchy Its transform hierarchy.
/// @param registry  The components.
/// @param root      The entity; it keeps its name, its place (position and rotation) and its parent.
/// @param records   The entities, the root first.
/// @param warnings  Receives a line per value that couldn't be set.
/// @return Nothing, or ErrorCode::InvalidArgument when the first record isn't the root.
[[nodiscard]] Result<void> matchEntities(Scene& scene, TransformHierarchy& hierarchy, const ComponentRegistry& registry,
                                         entt::entity root, const std::vector<EntityRecord>& records,
                                         std::vector<std::string>& warnings);

/// @brief Makes an existing entity part of a prefab copy: gives it its link and the ID that belongs to it
///        (prefabEntityId(); the copy's root keeps its own). Handles to the entity stay good.
/// @param scene  The scene.
/// @param entity The entity.
/// @param link   Its place in the copy.
void linkToPrefab(Scene& scene, entt::entity entity, const PrefabLink& link);
} // namespace Meow2::Scene
