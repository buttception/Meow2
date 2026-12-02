#pragma once

/// @file
/// @brief TilemapCommands: the `tilemap.*` commands that change a Tilemap's tiles and size, each one undo step.

#include "Commands/EditorCommandRegistry.h"
#include "Viewports/EditorWorld.h"

#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Physics2D/PhysicsScene2D.h>

#include <QString>
#include <vector>

namespace Meow2::Editor
{
/// @brief A tilemap's non-empty cells as a grid of solid cells, for its `tilemap` Collider2D.
/// @param map The map.
/// @return Its grid: width, height, cell size and a flag per cell.
[[nodiscard]] Physics2D::TileGrid tileGridOf(const Renderer::Tilemap& map);

/// @brief Registers the tilemap commands, for the paint tools (TilePainter), the Inspector and AI agents
///        (techstack §20):
///
/// | Command | Parameters | What it does |
/// |---|---|---|
/// | `tilemap.setTiles` | `id`, `tiles` ([{column, row, tile}]), `preview`, `from` | Sets cells; tile −1 empties one |
/// | `tilemap.fill` | `id`, `column`, `row`, `width`, `height`, `tile` | Fills a rectangle of cells |
/// | `tilemap.floodFill` | `id`, `column`, `row`, `tile` | Fills the side-joined region of a cell's tile |
/// | `tilemap.resize` | `id`, `width`, `height` | Changes the size, keeping every tile in its cell |
/// | `tilemap.get` | `id` | The size and the tiles, row by row (a query) |
///
/// Each change is one undo step that puts the whole Tilemap back, so a resize (size and tiles) undoes at once. A paint
/// stroke previews each cell (`preview`: no step) and then sends them all with `from`, the tiles before it: one step.
/// Cells outside the map are refused rather than growing it.
/// @par Thread safety
/// Not thread-safe; GUI thread only, like the registry.
/// @par Lifetime
/// The registry and the world must outlive it; it removes its commands when destroyed.
class TilemapCommands
{
public:
    /// @brief Registers the commands.
    /// @param commands Where.
    /// @param world    The scene whose Tilemaps they change.
    TilemapCommands(EditorCommandRegistry& commands, EditorWorld& world);

    /// @brief Removes the commands.
    ~TilemapCommands();

    TilemapCommands(const TilemapCommands&) = delete;            ///< Not copyable: owns registered commands.
    TilemapCommands& operator=(const TilemapCommands&) = delete; ///< Not copyable.

private:
    EditorCommandRegistry& m_commands;
    EditorWorld& m_world;
    std::vector<QString> m_names; ///< The commands it registered.
};
} // namespace Meow2::Editor
