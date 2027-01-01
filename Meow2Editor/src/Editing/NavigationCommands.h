#pragma once

/// @file
/// @brief NavigationCommands: the `navigation.*` commands (show, bake, clear, status, findPath) and what the editor
///        viewport draws of the navigation mesh.

#include "Commands/EditorCommandRegistry.h"
#include "Commands/EditorSettings.h"
#include "Editing/NavigationLines.h"
#include "Project/SceneDocument.h"
#include "Viewports/GameTypes.h"

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Navigation/NavigationScene.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <QJsonObject>
#include <vector>

namespace Meow2::Assets
{
class AssetManager;
} // namespace Meow2::Assets

namespace Meow2::Navigation
{
class FlightScene;
}

namespace Meow2::Editor
{
/// @brief `editor.showNavigation`: whether the editor viewport draws the navigation mesh.
inline constexpr const char* c_showNavigationKey = "editor.showNavigation";

/// @brief What NavigationCommands works with. Plain data; everything must outlive it.
struct NavigationCommandsDeps
{
    EditorCommandRegistry& commands; ///< Where they're registered.
    EditorSettings& settings;        ///< Its config keeps whether the mesh is shown.
    SceneDocument& document;         ///< Where the scene's file is: the baked mesh goes beside it.
    Assets::AssetManager& assets;    ///< Reads and writes baked meshes.
    GameWorld& world;                ///< The scene.
    Log::Logger& log;                ///< Receives problems.
};

/// @brief The scene's navigation in the editor.
///
/// - `navigation.show {on}`: the mesh, links and agents' ways in the editor viewport (without `on`, the other way
///   round); saved, not undoable;
/// - `navigation.bake`: builds the mesh and saves it beside the scene as `<scene>.m2nav`, which the scene's Navigation
///   setting then names, so games load it instead of building it. Undoable;
/// - `navigation.clear`: the scene no longer uses its baked mesh (the file stays). Undoable;
/// - `navigation.status` (query): the mesh's size, its baked file's state, the agents and the problems;
/// - `navigation.findPath {from, to}` (query): the way between two places.
///
/// While editing it keeps a NavigationScene of its own, made when it's first needed and following the scene's changes;
/// while playing it looks at the game's (setSession()).
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class NavigationCommands
{
public:
    /// @brief Registers the commands.
    /// @param deps What it works with.
    explicit NavigationCommands(const NavigationCommandsDeps& deps);

    /// @brief Removes the commands.
    ~NavigationCommands();

    NavigationCommands(const NavigationCommands&) = delete;            ///< Not copyable: owns registered commands.
    NavigationCommands& operator=(const NavigationCommands&) = delete; ///< Not copyable.

    /// @brief Whether the mesh is shown.
    /// @return True after `navigation.show {on: true}`.
    [[nodiscard]] bool shown() const
    {
        return m_shown;
    }

    /// @brief Uses a playing game's navigation instead of its own, or goes back.
    /// @param session The game's; null when it stops, which must be before it's destroyed.
    /// @param flight  The game's too, for what its FlightAgents do; null with `session`.
    void setSession(const Navigation::NavigationScene* session, const Navigation::FlightScene* flight = nullptr);

    /// @brief What to draw over the editor viewport.
    /// @param eye Where the camera is.
    /// @return The shapes; empty when nothing is shown.
    [[nodiscard]] NavigationShapes shapes(const Math::Vec3& eye);

private:
    /// @brief A NavigationScene over the edited scene, without a mesh.
    [[nodiscard]] std::unique_ptr<Navigation::NavigationScene> makeScene();
    /// @brief The navigation to look at, up to date with the scene.
    /// @param atOnce False: a change just made may wait a moment, so dragging a wall doesn't build every frame.
    const Navigation::NavigationScene& current(bool atOnce);
    [[nodiscard]] Result<CommandOutcome> bake();
    [[nodiscard]] Result<CommandOutcome> clear();
    /// @brief Changes which baked mesh the scene names, and forgets the mesh here, so its file is read again.
    void setBaked(AssetId baked);
    [[nodiscard]] QJsonObject statusJson();

    NavigationCommandsDeps m_deps;
    std::vector<QString> m_names;                           ///< The commands it registered.
    bool m_shown = false;                                   ///< shown().
    const Navigation::NavigationScene* m_session = nullptr; ///< The playing game's.
    const Navigation::FlightScene* m_flight = nullptr;      ///< The playing game's.
    std::unique_ptr<Navigation::NavigationScene> m_scene;   ///< The edited scene's; null until needed.
    std::uint64_t m_sceneCount = 0;                         ///< GameWorld::sceneCount() m_scene was made for.
    std::uint64_t m_revision = 0;                           ///< GameWorld::revision() m_scene has seen.
    std::chrono::steady_clock::time_point m_refreshed;      ///< When it last followed the scene.
    const Navigation::NavMesh* m_shapeOf = nullptr;         ///< The mesh m_shape is of, only compared.
    std::uint64_t m_shapeHash = 0;                          ///< Its sourceHash() then: another level, another shape.
    Navigation::NavMeshShape m_shape;                       ///< The mesh as drawn, kept between frames.
};
} // namespace Meow2::Editor
