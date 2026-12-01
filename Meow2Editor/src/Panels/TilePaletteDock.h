#pragma once

/// @file
/// @brief TilePaletteDock: the Tile palette, the selected Tilemap's tiles to paint with and the paint tools.

#include "Commands/EditorCommandRegistry.h"
#include "Editing/SceneEditor.h"
#include "Editing/TilePainter.h"
#include "Viewports/EditorWorld.h"

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>

#include <array>
#include <cstdint>
#include <functional>
#include <QDockWidget>
#include <QImage>
#include <QString>

class QLabel;
class QListWidget;
class QToolButton;

namespace Meow2::Editor
{
/// @brief What the Tile palette needs. Plain data.
struct TilePaletteDockDeps
{
    EditorCommandRegistry& commands; ///< Runs `tilePalette.set`.
    const SceneEditor& editor;       ///< The selection: the Tilemap shown.
    const EditorWorld& world;        ///< The scene.
    const TilePainter& painter;      ///< The tool and tile, to show which are chosen.
    /// The full-size picture of a texture (by asset ID): AssetCommands::textureMip(texture, 0). Unset: no tiles are
    /// shown, only the tools.
    std::function<Result<QImage>(const QString& texture)> picture = {};
    Log::Logger& log; ///< Commands that fail.
};

/// @brief The Tile palette dock (M9, docs/wiki/Tilemaps.md#painting): for the selected entity's Tilemap, its tileset
///        cut into its tiles (by the map's tile size and spacing) as a grid to click, and the tools Select, Brush,
///        Fill and Erase. Clicking a tile or a tool runs `tilePalette.set`; the viewport paints (TilePainter).
///
/// refresh() (each frame, from the main window) shows the painter's tool and tile, and cuts the tiles again only
/// when the map, its tileset or its tile layout change.
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every widget.
class TilePaletteDock final : public QDockWidget
{
public:
    /// @brief An empty palette; refresh() fills it.
    /// @param deps   What it uses (must outlive it).
    /// @param parent Qt owner, usually the main window.
    explicit TilePaletteDock(TilePaletteDockDeps deps, QWidget* parent = nullptr);

    /// @brief Shows the selected Tilemap's tiles and the painter's tool and tile.
    void refresh();

    /// @brief The tile list (for tests): an item per tile, its data the tile number.
    /// @return The list.
    [[nodiscard]] QListWidget& tiles()
    {
        return *m_tiles;
    }

    /// @brief A tool's button (for tests).
    /// @param tool The tool.
    /// @return Its button.
    [[nodiscard]] QToolButton& toolButton(TileTool tool)
    {
        return *m_tools[static_cast<std::size_t>(tool)];
    }

private:
    /// @brief Runs `tilePalette.set`; a failure is logged.
    void set(const QJsonObject& parameters);
    /// @brief Cuts the tileset into the tile list.
    void showTiles(const Renderer::Tilemap& map);

    TilePaletteDockDeps m_deps;
    QLabel* m_title = nullptr;
    QListWidget* m_tiles = nullptr;
    std::array<QToolButton*, 4> m_tools{}; ///< By TileTool.
    QString m_shownKey;                    ///< What the tile list shows: map, tileset, tile size, spacing.
};
} // namespace Meow2::Editor
