#pragma once
/// @file
/// @brief PrefabLibrary: `.m2prefab` files read once and kept, for scenes with copies of them and for spawning.
/// @see docs/wiki/Prefabs.md

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/EntityRecord.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Meow2::Assets
{
/// @brief The extension of prefab files. They hold what a scene file holds, with one root entity and no settings.
inline constexpr std::string_view c_prefabExtension = ".m2prefab";

/// @brief A prefab as read: its entities, prefabs inside it already filled in. Plain data.
struct Prefab
{
    AssetId id;                                ///< The asset.
    std::vector<Scene::EntityRecord> entities; ///< The root first, parents before their children; no PrefabLinks.
    std::vector<AssetId> uses;                 ///< The prefabs it's made of, theirs included.
};

/// @brief What a PrefabLibrary uses. Plain data; everything must outlive the library.
struct PrefabLibraryDeps
{
    AssetManager& assets;                       ///< Finds a prefab's file by its ID.
    const Scene::ComponentRegistry& components; ///< The components prefabs may hold.
    UuidGenerator& ids;                         ///< For the scene a prefab is read into.
    Jobs::JobSystem& jobs;                      ///< Likewise.
    Log::Logger& log;                           ///< Warnings about a prefab's values.
};

/// @brief Reads prefabs by their asset ID and keeps them.
///
/// A prefab may contain copies of others (and its root may be one: a variant); those are read too and filled in. One
/// that contains itself, directly or through others, is an error.
/// @par Thread safety
/// Not thread-safe; the main thread.
class PrefabLibrary
{
public:
    /// @brief An empty library.
    /// @param deps What it uses.
    explicit PrefabLibrary(const PrefabLibraryDeps& deps);

    /// @brief A prefab, read the first time it's asked for. A failure isn't kept: the next call tries again.
    /// @param id The `.m2prefab` asset.
    /// @return The prefab; or the error: no such asset, a file that can't be read, not exactly one root, or a prefab
    ///         that contains itself.
    [[nodiscard]] Result<std::shared_ptr<const Prefab>> load(AssetId id);

    /// @brief Whether a prefab is, or is made of, another: placing it inside that one would never end.
    /// @param prefab The prefab to place.
    /// @param inside The prefab it would be placed in.
    /// @return True if it is; false too when `prefab` can't be read.
    [[nodiscard]] bool contains(AssetId prefab, AssetId inside);

    /// @brief Forgets every prefab, so changed files are read again. Prefabs handed out stay valid.
    void clear()
    {
        m_prefabs.clear();
    }

private:
    PrefabLibraryDeps m_deps;
    std::unordered_map<AssetId, std::shared_ptr<const Prefab>> m_prefabs;
    std::vector<AssetId> m_loading; ///< The prefabs being read, outermost first.
    bool m_cycle = false;           ///< One of m_loading was asked for again.
};

/// @brief The entities of a copy of a prefab, ready for Scene::createEntities().
/// @param prefab     The prefab.
/// @param root       The ID of the copy's root.
/// @param components The components, to point references inside the copy at its own entities.
/// @return The records, linked to the prefab, in the prefab's order.
[[nodiscard]] std::vector<Scene::EntityRecord> copyPrefab(const Prefab& prefab, EntityId root,
                                                          const Scene::ComponentRegistry& components);

/// @brief An entity and everything under it as the text of a prefab file.
///
/// The root goes to the origin (keeping its rotation and scale) and has no parent; references to entities outside
/// become none. Copies of other prefabs in it stay copies.
/// @param records    The entities (Scene::recordEntities()), renumbered already if the scene keeps the originals.
/// @param components The components.
/// @param library    The prefabs in it.
/// @param ids        For the scene the file is written from.
/// @param jobs       Likewise.
/// @return The text, or the error.
[[nodiscard]] Result<std::string> writePrefab(const std::vector<Scene::EntityRecord>& records,
                                              const Scene::ComponentRegistry& components, PrefabLibrary& library,
                                              UuidGenerator& ids, Jobs::JobSystem& jobs);

/// @brief The one entity of a prefab's scene that has no parent.
/// @param scene The scene of a prefab being edited.
/// @return The entity; or ErrorCode::InvalidArgument when there's none, or several, naming them.
[[nodiscard]] Result<entt::entity> prefabRoot(const Scene::Scene& scene);

/// @brief Whether a copy's value is its prefab's. Rotations are normalised whenever they're set, which can change the
///        last bit, so those are compared with that much room.
/// @param type The field's type.
/// @param a    One value.
/// @param b    The other.
/// @return True when they're the same.
[[nodiscard]] bool samePrefabValue(Scene::FieldType type, const Scene::FieldValue& a, const Scene::FieldValue& b);

/// @brief How an entity of a copy differs from the prefab in one place.
enum class PrefabDifferenceKind : std::uint8_t
{
    Changed, ///< A field has another value.
    Added,   ///< The prefab's entity doesn't have the component.
    Removed  ///< The copy doesn't have the component.
};

/// @brief One difference between an entity of a copy and its prefab. Plain data.
struct PrefabDifference
{
    PrefabDifferenceKind kind = PrefabDifferenceKind::Changed; ///< What differs.
    std::string component;                                     ///< The component; empty for the entity's name.
    std::string field;                                         ///< For Changed, the field ("name" for the name).
};

/// @brief What an entity of a copy has as its prefab says, references pointing at the copy's own entities.
/// @param scene      The scene.
/// @param entity     The entity.
/// @param components The components.
/// @param library    The prefabs.
/// @return The record; NotFound when the entity isn't part of a copy, or its prefab doesn't have it (any more).
[[nodiscard]] Result<Scene::EntityRecord> prefabRecord(const Scene::Scene& scene, entt::entity entity,
                                                       const Scene::ComponentRegistry& components,
                                                       PrefabLibrary& library);

/// @brief How an entity of a copy differs from its prefab. Where a copy's root stands and what it's called aren't
///        differences: those are always the copy's own.
/// @param scene      The scene.
/// @param entity     The entity.
/// @param components The components.
/// @param library    The prefabs.
/// @return The differences, in the registry's order; none for an entity that isn't part of a copy.
[[nodiscard]] std::vector<PrefabDifference> prefabDifferences(const Scene::Scene& scene, entt::entity entity,
                                                              const Scene::ComponentRegistry& components,
                                                              PrefabLibrary& library);

/// @brief A prefab's file with a copy's changes in it. Plain data.
struct AppliedPrefab
{
    std::string text; ///< The new file.
    /// @brief The copy's entities the prefab didn't have, with the IDs they got in it.
    std::vector<std::pair<entt::entity, EntityId>> added;
};

/// @brief Writes a copy's changes into its prefab's file text: values, added and removed components and entities.
/// Copies
///        of other prefabs inside stay copies; what was changed in them becomes the outer prefab's change.
/// @param scene      The scene.
/// @param root       The copy's root.
/// @param components The components.
/// @param library    The prefabs, not yet changed.
/// @param assets     Finds the file.
/// @param ids        For the entities the prefab gets.
/// @param jobs       For the scene the file is written from.
/// @return The new text, or the error; nothing is written to disk.
[[nodiscard]] Result<AppliedPrefab> applyToPrefab(const Scene::Scene& scene, entt::entity root,
                                                  const Scene::ComponentRegistry& components, PrefabLibrary& library,
                                                  AssetManager& assets, UuidGenerator& ids, Jobs::JobSystem& jobs);
} // namespace Meow2::Assets
