#pragma once

/// @file
/// @brief LayerCommands: the project's collision layers, edited over commands (`physics.*Layer*`).

#include "Commands/EditorCommandRegistry.h"

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Physics/CollisionLayers.h>

#include <QString>
#include <vector>

namespace Meow2::Editor
{
class SceneDocument;

/// @brief What LayerCommands works with. Plain data; everything must outlive it.
struct LayerCommandsDeps
{
    EditorCommandRegistry& commands; ///< Where the commands are registered.
    SceneDocument& document;         ///< The project whose layers they are.
    Log::Logger& log;                ///< Receives an undo that couldn't be written.
};

/// @brief The commands on the open project's collision layers, kept in its project file:
///
/// | Command | Kind | What it does |
/// |---|---|---|
/// | `physics.layers` | query | The layers, "Default" first, each with the ones it passes through |
/// | `physics.setLayer` | action | Adds a layer, or changes which ones it passes through |
/// | `physics.removeLayer` | action | Removes a layer |
///
/// Actions can be undone. They're refused while playing, as input actions are: a game reads its layers when it starts.
/// Layers aren't renamed: scenes, prefabs and scripts name them, and would all have to change with them.
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class LayerCommands
{
public:
    /// @brief Registers the commands.
    /// @param deps What it works with.
    explicit LayerCommands(const LayerCommandsDeps& deps);

    /// @brief Removes its commands.
    ~LayerCommands();

    LayerCommands(const LayerCommands&) = delete;            ///< Not copyable: registers commands.
    LayerCommands& operator=(const LayerCommands&) = delete; ///< Not copyable.

private:
    /// @brief Writes a new list to the project, with the step that takes it back.
    /// @param layers The whole list; nothing happens when it's what the project has.
    /// @param label  The undo step's label.
    [[nodiscard]] Result<CommandOutcome> change(std::vector<Physics::CollisionLayerDesc> layers, QString label);

    LayerCommandsDeps m_deps;
    std::vector<QString> m_commandNames; ///< What it registered.
};
} // namespace Meow2::Editor
