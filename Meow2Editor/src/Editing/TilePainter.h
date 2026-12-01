#pragma once

/// @file
/// @brief TilePainter: the Tile palette's state (tool and tile) and painting a Tilemap in the editor viewport.

#include "Commands/EditorCommandRegistry.h"
#include "Editing/SceneEditor.h"
#include "Viewports/EditorWorld.h"

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Graphics/Renderer/DebugLines.h>
#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Math/Ray.h>
#include <Meow2/Math/Types.h>

#include <cstdint>
#include <map>
#include <optional>
#include <QJsonArray>
#include <QString>
#include <utility>
#include <vector>

namespace Meow2::Editor
{
/// @brief What a press in the editor viewport does to the selected Tilemap.
enum class TileTool : std::uint8_t
{
    Select, ///< Nothing: the viewport selects and the gizmo moves, as without a palette.
    Brush,  ///< Paint the palette's tile into each cell a drag crosses.
    Fill,   ///< Fill the region of the clicked cell's tile (a paint bucket).
    Erase,  ///< Empty each cell a drag crosses.
};

/// @brief The name of a tool for commands: `select`, `brush`, `fill` or `erase`.
/// @param tool The tool.
/// @return Its name.
[[nodiscard]] QString tileToolName(TileTool tool);

/// @brief One cell of a Tilemap. Plain data.
struct TileCell
{
    std::int32_t column = 0; ///< From the left.
    std::int32_t row = 0;    ///< From the top.

    /// @brief Cells compare by column, then row.
    friend auto operator<=>(const TileCell&, const TileCell&) = default;
};

/// @brief The cell of a Tilemap a ray hits: where the ray meets the map's plane, in the map's cells.
/// @param map   The map (its size and cell size).
/// @param world The entity's world matrix: the map's top-left corner is its origin, rows go down its −Y, and it lies
///              in its XY plane (so it can be moved, turned and scaled like any entity).
/// @param ray   The ray, e.g. from the cursor (Math::rayFromScreen()).
/// @return The cell, or nothing when the ray misses the map, runs along its plane or points away from it.
[[nodiscard]] std::optional<TileCell> cellAt(const Renderer::Tilemap& map, const Math::Mat4& world,
                                             const Math::Ray& ray);

/// @brief A frame of the editor viewport's mouse, for painting. Plain data.
struct PaintInput
{
    std::optional<Math::Ray> ray{}; ///< From the cursor, or nothing (outside the viewport).
    bool pressed = false;           ///< The left button went down this frame.
    bool down = false;              ///< It's held.
    bool ctrl = false;              ///< Ctrl is held: a press takes the tile under the cursor as the brush.
};

/// @brief The Tile palette's state and the paint tools in the editor viewport (M9).
///
/// - **State:** a tool (TileTool) and a tile (the brush, a tile number of the tileset). Set with
///   `tilePalette.set {tool, tile}` (each optional), read with the query `tilePalette.state`: the tool, the tile,
///   the Tilemap being painted (its `id`, or null) and the cell under the cursor. View state, not the scene's: no
///   undo, not saved.
/// - **Target:** the selected entity, when exactly one is selected and it has a Tilemap and a world transform, and
///   the tool isn't Select.
/// - **Painting** (update(), each frame the viewport has focus):
///   - Brush or Erase: a press on the map starts a stroke. Each cell the cursor crosses (with the cells between two
///     frames' positions, so a fast drag leaves no gaps) is set at once with `tilemap.setTiles {preview: true}`. The
///     release sends all of them with `from` (the tiles before the stroke): one undo step per stroke.
///   - Fill: a press runs `tilemap.floodFill` on the cell.
///   - Ctrl + press: the tile under the cursor becomes the brush, and the tool Brush (an empty cell keeps the
///     brush).
///   - A press off the map isn't used: the viewport selects as usual.
/// @par Thread safety
/// Not thread-safe; GUI thread only, like the registry.
/// @par Lifetime
/// The registry, the scene editor and the world must outlive it; it removes its commands when destroyed.
class TilePainter
{
public:
    /// @brief Registers `tilePalette.set` and `tilePalette.state`.
    /// @param commands Where; also what painting runs (`tilemap.*`, which must be registered too).
    /// @param editor   The selection.
    /// @param world    The scene.
    /// @param log      Commands that fail.
    TilePainter(EditorCommandRegistry& commands, const SceneEditor& editor, EditorWorld& world, Log::Logger& log);

    /// @brief Ends a stroke under way and removes the commands.
    ~TilePainter();

    TilePainter(const TilePainter&) = delete;            ///< Not copyable: owns registered commands.
    TilePainter& operator=(const TilePainter&) = delete; ///< Not copyable.

    /// @brief The tool.
    /// @return It.
    [[nodiscard]] TileTool tool() const
    {
        return m_tool;
    }

    /// @brief The brush's tile.
    /// @return A tile number of the tileset (0 first).
    [[nodiscard]] std::int32_t tile() const
    {
        return m_tile;
    }

    /// @brief The entity being painted, if a tool is on and one Tilemap is selected.
    /// @return It, or nothing.
    [[nodiscard]] std::optional<entt::entity> target() const;

    /// @brief The cell under the cursor at the last update(), if it's over the target.
    /// @return It, or nothing.
    [[nodiscard]] std::optional<TileCell> hover() const
    {
        return m_hover;
    }

    /// @brief Whether a Brush or Erase stroke is under way.
    /// @return True between the press and the release.
    [[nodiscard]] bool stroking() const
    {
        return m_stroking;
    }

    /// @brief Paints from a frame of the viewport's mouse (see the class).
    /// @param input The mouse.
    /// @return True when it used the mouse (a press on the map, or a stroke): the viewport doesn't pick or drag the
    ///         gizmo then.
    bool update(const PaintInput& input);

    /// @brief Ends a stroke under way, recording it (the viewport lost focus, the selection changed).
    void finishStroke();

    /// @brief Lines for the viewport: the target map's outline and the hovered cell, in world space.
    /// @return The lines, or none without a target.
    [[nodiscard]] std::vector<Renderer::DebugLine> lines() const;

private:
    /// @brief Paints cells at once (a preview), remembering them for the stroke's step.
    void paint(const std::vector<TileCell>& cells);
    /// @brief Runs a command; a failure is logged.
    bool run(const QString& command, const QJsonObject& parameters);
    /// @brief The target's ID as text (the commands' `id`).
    [[nodiscard]] QString targetId() const;

    EditorCommandRegistry& m_commands;
    const SceneEditor& m_editor;
    EditorWorld& m_world;
    Log::Logger& m_log;
    TileTool m_tool = TileTool::Select;
    std::int32_t m_tile = 0;
    std::optional<TileCell> m_hover;
    bool m_stroking = false;
    EntityId m_strokeTarget{};                  ///< What the stroke paints.
    QJsonArray m_before;                        ///< Its tiles when the stroke began (`from`).
    std::map<TileCell, std::int32_t> m_painted; ///< Cells the stroke set, and to what.
    std::optional<TileCell> m_last;             ///< The stroke's last cell.
    std::vector<QString> m_names;               ///< The commands it registered.
};
} // namespace Meow2::Editor
