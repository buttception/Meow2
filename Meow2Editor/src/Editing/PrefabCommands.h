#pragma once

/// @file
/// @brief PrefabCommands: the commands that make, place and change prefabs in the scene (`prefab.*`).

#include "Commands/EditorCommandRegistry.h"
#include "Viewports/GameTypes.h"

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/EntityRecord.h>

#include <QJsonObject>
#include <QString>
#include <string>
#include <vector>

namespace Meow2::Editor
{
class SceneDocument;

/// @brief What PrefabCommands works with. Plain data; everything must outlive it.
struct PrefabCommandsDeps
{
    EditorCommandRegistry& commands;            ///< Where its commands are registered.
    SceneDocument& document;                    ///< The project folder, and the prefab open on its own.
    GameWorld& world;                           ///< The scene, its prefab library and assets.
    const Scene::ComponentRegistry& components; ///< The components.
    Log::Logger& log;                           ///< What happened.
};

/// @brief Prefabs in the scene: an entity with everything under it saved as an asset, and copies of it that follow it
///        and may differ from it.
///
/// | Command | Kind | What it does |
/// |---|---|---|
/// | `prefab.create` | action | Saves an entity as a `.m2prefab`; the entity becomes its first copy |
/// | `prefab.place` | action | Adds a copy to the scene |
/// | `prefab.apply` | action | Puts a copy's changes into the prefab; every other copy follows |
/// | `prefab.revert` | action | Takes a copy, one of its entities, a component or a field back to the prefab |
/// | `prefab.unpack` | action | Makes a copy ordinary entities |
/// | `prefab.info` | query | An entity's prefab and how it differs |
///
/// `prefab.open` and `prefab.close` (the prefab editor) are the SceneDocument's. Every action can be undone. Undoing
/// `prefab.create` keeps the file, since other scenes may use it by then; undoing `prefab.apply` writes the file back.
/// @par Thread safety
/// Not thread-safe; the GUI thread, like every command.
class PrefabCommands
{
public:
    /// @brief Registers the commands.
    /// @param deps What it works with.
    explicit PrefabCommands(const PrefabCommandsDeps& deps);

    /// @brief Removes the commands.
    ~PrefabCommands();

    PrefabCommands(const PrefabCommands&) = delete;            ///< Registers commands.
    PrefabCommands& operator=(const PrefabCommands&) = delete; ///< Registers commands.

private:
    [[nodiscard]] Result<entt::entity> entityOf(const QJsonObject& parameters, const QString& key) const;
    /// @brief The root of the copy an entity is part of.
    [[nodiscard]] Result<entt::entity> copyRootOf(entt::entity entity) const;
    /// @brief A prefab named by its ID or its project path.
    [[nodiscard]] Result<AssetId> prefabOf(const QString& reference) const;
    /// @brief The project-relative path of an asset's file; empty for an asset the project doesn't have.
    [[nodiscard]] QString projectPathOf(AssetId asset) const;
    /// @brief Writes a prefab's file (unless `text` is empty) and puts the scene back from `scene`, so its copies are
    ///        read again. Failures are logged: undo steps can't fail.
    void setPrefab(const std::string& path, const std::string& text, const std::string& scene);
    /// @brief matchEntities() on a copy's root, found by its ID.
    void match(EntityId root, const std::vector<Scene::EntityRecord>& records);
    /// @brief Makes recorded entities.
    void make(const std::vector<Scene::EntityRecord>& records);
    /// @brief Destroys recorded entities, children first.
    void destroy(const std::vector<Scene::EntityRecord>& records);
    [[nodiscard]] Result<CommandOutcome> create(const QJsonObject& parameters);
    [[nodiscard]] Result<CommandOutcome> place(const QJsonObject& parameters);
    [[nodiscard]] Result<CommandOutcome> apply(const QJsonObject& parameters);
    [[nodiscard]] Result<CommandOutcome> revert(const QJsonObject& parameters);
    [[nodiscard]] Result<CommandOutcome> unpack(const QJsonObject& parameters);
    [[nodiscard]] Result<CommandOutcome> info(const QJsonObject& parameters) const;
    void registerCommands();

    PrefabCommandsDeps m_deps;
    std::vector<QString> m_commandNames; ///< What it registered.
};
} // namespace Meow2::Editor
