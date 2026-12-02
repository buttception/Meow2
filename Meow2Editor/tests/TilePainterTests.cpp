/// @file
/// @brief Tests for painting Tilemaps: the cell under a ray, strokes, fill, erase and the eyedropper through
///        TilePainter, and the Tile palette dock (offscreen, no GPU).

#include "EditorTestRig.h"
#include "Panels/TilePaletteDock.h"

#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QListWidget>
#include <QToolButton>

namespace
{
using namespace Qt::StringLiterals;
using Meow2::Editor::TileCell;
using Meow2::Editor::TileTool;
using TilePainterTest = Meow2::Tests::EditorTest;
using TilePaletteDockTest = Meow2::Tests::EditorTest;

/// @brief A ray straight along +Z through a point of the XY plane.
Meow2::Math::Ray rayAt(float x, float y, float z = -10.0F)
{
    return Meow2::Math::Ray{.origin = {x, y, z}, .direction = {0.0F, 0.0F, 1.0F}};
}

/// @brief A ray through the middle of a cell of a map at the origin with 1 m cells.
Meow2::Math::Ray rayAtCell(int column, int row)
{
    return rayAt(static_cast<float>(column) + 0.5F, -static_cast<float>(row) - 0.5F);
}

Meow2::Math::Mat4 matrixOf(const DirectX::XMMATRIX& matrix)
{
    Meow2::Math::Mat4 stored;
    DirectX::XMStoreFloat4x4(&stored, matrix);
    return stored;
}

/// @brief Runs a command that must succeed and returns its result.
QJsonObject ok(Meow2::Editor::EditorCommandRegistry& commands, QStringView name, const QJsonObject& parameters = {})
{
    const Meow2::Result<QJsonValue> ran = commands.execute(name, parameters);
    EXPECT_TRUE(ran) << name.toString().toStdString() << ": " << (ran ? "" : ran.error().message);
    return ran ? ran->toObject() : QJsonObject{};
}
} // namespace

// #263 T1: the cell a ray hits, on the map's own plane: its top-left corner at the entity, rows going down, the
// entity's position and scale applied; nothing off the map, along its plane or behind the ray.
TEST(TilePainterCellTest, CellUnderTheCursor)
{
    using Meow2::Editor::cellAt;
    const Meow2::Renderer::Tilemap map{.width = 4, .height = 3, .cellSize = 0.5F, .tiles = {}};
    const Meow2::Math::Mat4 identity = matrixOf(DirectX::XMMatrixIdentity());
    EXPECT_EQ(cellAt(map, identity, rayAt(0.3F, -0.2F)), (TileCell{.column = 0, .row = 0}));
    EXPECT_EQ(cellAt(map, identity, rayAt(1.1F, -1.3F)), (TileCell{.column = 2, .row = 2}));
    EXPECT_FALSE(cellAt(map, identity, rayAt(2.1F, -0.1F))) << "past the 4th column";
    EXPECT_FALSE(cellAt(map, identity, rayAt(0.3F, 0.2F))) << "above the top row";
    EXPECT_FALSE(
        cellAt(map, identity, Meow2::Math::Ray{.origin = {0.3F, -0.2F, -1.0F}, .direction = {1.0F, 0.0F, 0.0F}}))
        << "along the plane";
    EXPECT_FALSE(cellAt(map, identity, rayAt(0.3F, -0.2F, 5.0F))) << "the plane is behind the ray";

    // Moved to (10, 5, 3) and twice the size: local (0.75, −0.25) is cell (1, 0).
    const Meow2::Math::Mat4 moved =
        matrixOf(DirectX::XMMatrixScaling(2.0F, 2.0F, 2.0F) * DirectX::XMMatrixTranslation(10.0F, 5.0F, 3.0F));
    EXPECT_EQ(cellAt(map, moved, rayAt(11.5F, 4.5F)), (TileCell{.column = 1, .row = 0}));
    // Turned to face +X (90° about Y): its plane is x = 0 there, and rows still go down.
    const Meow2::Math::Mat4 turned = matrixOf(DirectX::XMMatrixRotationY(DirectX::XM_PIDIV2));
    const Meow2::Math::Ray sideways{.origin = {-5.0F, -0.8F, -0.6F}, .direction = {1.0F, 0.0F, 0.0F}};
    EXPECT_EQ(cellAt(map, turned, sideways), (TileCell{.column = 1, .row = 1}));
}

// #263 T3: with a tool and one selected Tilemap, a drag paints every cell it crosses in one undo step; Erase
// empties; Fill floods a region; Ctrl + press takes the tile under the cursor; a press off the map isn't used.
TEST_F(TilePainterTest, PaintsAStroke)
{
    Meow2::Editor::TilePainter& painter = m_tilePainter;
    const QString id = ok(m_commands, u"entity.create", {{u"name"_s, u"Level"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"Tilemap"_s}});
    ok(m_commands, u"tilemap.resize", {{u"id"_s, id}, {u"width"_s, 4}, {u"height"_s, 3}});
    m_world.update(nullptr); // its world transform
    const auto rows = [this, &id]
    {
        return ok(m_commands, u"tilemap.get", {{u"id"_s, id}}).value(u"rows").toArray();
    };

    // No target without a tool or a selection.
    EXPECT_FALSE(painter.update({.ray = rayAtCell(0, 0), .pressed = true, .down = true}));
    ok(m_commands, u"tilePalette.set", {{u"tool"_s, u"brush"_s}, {u"tile"_s, 3}});
    EXPECT_FALSE(painter.target()) << "nothing selected";
    ok(m_commands, u"selection.set", {{u"ids"_s, QJsonArray{id}}});
    ASSERT_TRUE(painter.target());

    // A stroke from (0, 0) to (2, 0) in two frames: (1, 0) between them is painted too.
    const qsizetype steps = m_history.undoLabels().size();
    EXPECT_TRUE(painter.update({.ray = rayAtCell(0, 0), .pressed = true, .down = true}));
    EXPECT_TRUE(painter.stroking());
    EXPECT_TRUE(painter.update({.ray = rayAtCell(2, 0), .down = true}));
    EXPECT_EQ(painter.hover(), (TileCell{.column = 2, .row = 0}));
    EXPECT_EQ(rows().at(0).toArray(), (QJsonArray{3, 3, 3, -1})) << "painted live";
    EXPECT_EQ(m_history.undoLabels().size(), steps) << "no steps during the stroke";
    EXPECT_TRUE(painter.update({.ray = rayAtCell(2, 0), .down = false}));
    EXPECT_FALSE(painter.stroking());
    ASSERT_EQ(m_history.undoLabels().size(), steps + 1) << "one step for the stroke";
    EXPECT_EQ(m_history.undoLabels().front(), u"Paint tiles"_s);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_EQ(rows().at(0).toArray(), (QJsonArray{-1, -1, -1, -1}));
    ASSERT_TRUE(m_commands.execute(u"edit.redo"));
    EXPECT_EQ(rows().at(0).toArray(), (QJsonArray{3, 3, 3, -1}));

    // Erase.
    ok(m_commands, u"tilePalette.set", {{u"tool"_s, u"erase"_s}});
    painter.update({.ray = rayAtCell(1, 0), .pressed = true, .down = true});
    painter.update({.ray = rayAtCell(1, 0), .down = false});
    EXPECT_EQ(rows().at(0).toArray(), (QJsonArray{3, -1, 3, -1}));

    // Fill: the empty region around (0, 2), which reaches (1, 0) and (3, 0) through the empty rows.
    ok(m_commands, u"tilePalette.set", {{u"tool"_s, u"fill"_s}, {u"tile"_s, 4}});
    EXPECT_TRUE(painter.update({.ray = rayAtCell(0, 2), .pressed = true, .down = true}));
    EXPECT_EQ(rows(), (QJsonArray{QJsonArray{3, 4, 3, 4}, QJsonArray{4, 4, 4, 4}, QJsonArray{4, 4, 4, 4}}));

    // Ctrl + press: the tile under the cursor becomes the brush.
    painter.update({.ray = rayAtCell(0, 0), .pressed = true, .down = true, .ctrl = true});
    EXPECT_EQ(painter.tile(), 3);
    EXPECT_EQ(painter.tool(), TileTool::Brush);
    const QJsonObject state = ok(m_commands, u"tilePalette.state");
    EXPECT_EQ(state.value(u"tool").toString(), u"brush"_s);
    EXPECT_EQ(state.value(u"tile").toInt(), 3);
    EXPECT_EQ(state.value(u"target").toString(), id);

    // Off the map: not used (the viewport selects instead); Select: no target.
    EXPECT_FALSE(painter.update({.ray = rayAtCell(9, 9), .pressed = true, .down = true}));
    EXPECT_FALSE(painter.update({.ray = rayAtCell(9, 9), .down = false}));
    ok(m_commands, u"tilePalette.set", {{u"tool"_s, u"select"_s}});
    EXPECT_FALSE(painter.target());
    EXPECT_FALSE(m_commands.execute(u"tilePalette.set", {{u"tool"_s, u"spray"_s}}));
    EXPECT_FALSE(painter.lines().size() > 0) << "nothing drawn without a target";
}

// #263 T4: the Tile palette shows the selected Tilemap's tiles, cut from its tileset with the map's tile size and
// spacing; clicking a tile and a tool runs tilePalette.set; the main window has it in the Window menu.
TEST_F(TilePaletteDockTest, ShowsTilesAndTools)
{
    const QString id = ok(m_commands, u"entity.create", {{u"name"_s, u"Level"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"Tilemap"_s}});
    const QString tileset = QString::fromStdString(m_ids.next<Meow2::IdKind::Asset>().uuid().toString());
    ok(m_commands, u"component.setField",
       {{u"id"_s, id}, {u"component"_s, u"Tilemap"_s}, {u"field"_s, u"tileset"_s}, {u"value"_s, tileset}});
    ok(m_commands, u"component.setField",
       {{u"id"_s, id}, {u"component"_s, u"Tilemap"_s}, {u"field"_s, u"spacing"_s}, {u"value"_s, 2}});
    QString asked;
    Meow2::Editor::TilePaletteDock dock{{.commands = m_commands,
                                         .editor = m_sceneEditor,
                                         .world = m_world,
                                         .painter = m_tilePainter,
                                         .picture = [&asked](const QString& texture) -> Meow2::Result<QImage>
                                         {
                                             asked = texture;
                                             QImage image{34, 16, QImage::Format_RGBA8888}; // two 16 px tiles, 2 apart
                                             image.fill(Qt::red);
                                             return image;
                                         },
                                         .log = m_log}};
    dock.refresh();
    EXPECT_EQ(dock.tiles().count(), 0) << "nothing selected";
    ok(m_commands, u"selection.set", {{u"ids"_s, QJsonArray{id}}});
    dock.refresh();
    EXPECT_EQ(asked, tileset);
    ASSERT_EQ(dock.tiles().count(), 2);
    EXPECT_TRUE(dock.toolButton(TileTool::Select).isChecked());

    // A tile: the brush, and the Brush tool (from Select).
    emit dock.tiles().itemClicked(dock.tiles().item(1));
    EXPECT_EQ(m_tilePainter.tile(), 1);
    EXPECT_EQ(m_tilePainter.tool(), TileTool::Brush);
    dock.toolButton(TileTool::Fill).click();
    EXPECT_EQ(m_tilePainter.tool(), TileTool::Fill);
    dock.refresh();
    EXPECT_TRUE(dock.toolButton(TileTool::Fill).isChecked());
    EXPECT_FALSE(dock.toolButton(TileTool::Brush).isChecked());
    EXPECT_TRUE(dock.tiles().item(1)->isSelected());

    // The main window makes one, shown with view.showPanel.
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    ASSERT_NE(window.tilePaletteDock(), nullptr);
    ok(m_commands, u"view.showPanel", {{u"panel"_s, u"tilePalette"_s}, {u"visible"_s, true}});
    EXPECT_FALSE(window.tilePaletteDock()->isHidden());
}
