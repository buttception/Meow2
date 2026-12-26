#pragma once
/// @file
/// @brief PrefabLink: which prefab an entity is a copy of, and the IDs of a copy's entities.
/// @see docs/wiki/Prefabs.md

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Scene/ComponentRegistry.h>

#include <optional>
#include <string>
#include <vector>

namespace Meow2::Scene
{
/// @brief On every entity of a placed prefab: the prefab, which of its entities this one is, and the copy it's part
///        of. Scene files save such an entity as what differs from the prefab. Not in the ComponentRegistry: like the
///        entity's ID it isn't something to edit. Plain data.
struct PrefabLink
{
    AssetId prefab;  ///< The `.m2prefab` asset. Of a prefab inside a prefab only the outer one is named.
    EntityId source; ///< The entity's ID inside the prefab.
    EntityId root;   ///< The copy's root entity in the scene; the root names itself.

    /// @brief Links are equal when all fields are.
    friend bool operator==(const PrefabLink&, const PrefabLink&) = default;
};

/// @brief One entity's lines about a copy whose prefab wasn't found, kept to be written back. Plain data.
struct KeptPrefabEntity
{
    EntityId source;                            ///< The entity's ID inside the prefab; invalid for the root.
    std::optional<std::string> name{};          ///< Its name, if the file had one.
    std::vector<std::string> removedComponents; ///< As in the file.
    std::vector<UnknownComponent> components;   ///< The values the file had, with their component versions.
};

/// @brief On the root of a copy whose prefab wasn't found (deleted, or not pulled yet): what the scene file said about
///        the copy, so saving the scene loses nothing and the copy is whole again once the prefab is back. Plain data.
struct MissingPrefab
{
    AssetId prefab;                         ///< The prefab that wasn't found.
    std::vector<EntityId> removed;          ///< Its entities this copy doesn't have.
    std::vector<KeptPrefabEntity> entities; ///< What differs, per entity.
};

/// @brief The ID of a copy's entity, made from the copy's root and the entity's ID in the prefab, so it's the same
///        every time the scene is read: unchanged entities needn't be saved, and references to them last.
/// @param root   The copy's root entity.
/// @param source The entity's ID inside the prefab.
/// @return A valid entity ID with the root's creation time.
/// @pre Both are valid (asserted).
[[nodiscard]] EntityId prefabEntityId(EntityId root, EntityId source);
} // namespace Meow2::Scene
