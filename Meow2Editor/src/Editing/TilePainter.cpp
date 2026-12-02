/// @file
/// @brief TilePainter (TilePainter.h).

#include "Editing/TilePainter.h"

#include "Commands/CommandSchema.h"

#include <Meow2/Core/Assert.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <QJsonObject>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

QString tileToolName(TileTool tool)
{
    switch (tool)
    {
        case TileTool::Brush:
            return u"brush"_s;
        case TileTool::Fill:
            return u"fill"_s;
        case TileTool::Erase:
            return u"erase"_s;
        case TileTool::Select:
            break;
    }
    return u"select"_s;
}

std::optional<TileCell> cellAt(const Renderer::Tilemap& map, const Math::Mat4& world, const Math::Ray& ray)
{
    using namespace DirectX;
    if (!(map.cellSize > 0.0F) || map.width <= 0 || map.height <= 0)
    {
        return std::nullopt;
    }
    const XMMATRIX matrix = XMLoadFloat4x4(&world);
    XMVECTOR determinant;
    const XMMATRIX inverse = XMMatrixInverse(&determinant, matrix);
    if (std::abs(XMVectorGetX(determinant)) < 1e-12F)
    {
        return std::nullopt; // scaled flat: no plane to paint on
    }
    // In the map's own space the plane is z = 0: there the ray is a line whose z can be solved for directly, which
    // also handles a turned or non-uniformly scaled map exactly.
    const XMVECTOR origin = XMVector3TransformCoord(XMLoadFloat3(&ray.origin), inverse);
    const XMVECTOR direction = XMVector3TransformNormal(XMLoadFloat3(&ray.direction), inverse);
    const float dz = XMVectorGetZ(direction);
    if (std::abs(dz) < 1e-8F)
    {
        return std::nullopt; // along the plane
    }
    const float t = -XMVectorGetZ(origin) / dz;
    if (t < 0.0F)
    {
        return std::nullopt; // the plane is behind
    }
    const float x = XMVectorGetX(origin) + XMVectorGetX(direction) * t;
    const float y = XMVectorGetY(origin) + XMVectorGetY(direction) * t;
    // The top-left corner is the origin and rows go down −Y: cell (c, r) covers x ∈ [c, c + 1], y ∈ [−r − 1, −r].
    const auto column = static_cast<std::int32_t>(std::floor(x / map.cellSize));
    const auto row = static_cast<std::int32_t>(std::floor(-y / map.cellSize));
    if (column < 0 || row < 0 || column >= map.width || row >= map.height)
    {
        return std::nullopt;
    }
    return TileCell{.column = column, .row = row};
}

namespace
{
/// @brief The cells on the line from `from` to `to`, both included, each sharing a side or a corner with the one
///        before (Bresenham's line): a fast drag paints every cell it passed over, not one every few.
std::vector<TileCell> cellsBetween(TileCell from, TileCell to)
{
    std::vector<TileCell> cells;
    const int dx = std::abs(to.column - from.column);
    const int dy = -std::abs(to.row - from.row);
    const int sx = from.column < to.column ? 1 : -1;
    const int sy = from.row < to.row ? 1 : -1;
    int error = dx + dy;
    TileCell at = from;
    while (true)
    {
        cells.push_back(at);
        if (at == to)
        {
            break;
        }
        const int twice = 2 * error;
        if (twice >= dy)
        {
            error += dy;
            at.column += sx;
        }
        if (twice <= dx)
        {
            error += dx;
            at.row += sy;
        }
    }
    return cells;
}
} // namespace

TilePainter::TilePainter(EditorCommandRegistry& commands, const SceneEditor& editor, EditorWorld& world,
                         Log::Logger& log)
    : m_commands(commands)
    , m_editor(editor)
    , m_world(world)
    , m_log(log)
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        m_names.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_commands.add(std::move(info), std::move(handler));
        MEOW2_ASSERT(added, "tile palette commands are registered once");
    };
    QJsonObject tool = propertySchema(u"string"_s, u"select: the viewport selects as usual; brush: paint the tile; "
                                                   u"fill: fill a region; erase: empty cells."_s);
    tool.insert(u"enum", QJsonArray{u"select"_s, u"brush"_s, u"fill"_s, u"erase"_s});
    QJsonObject tile = propertySchema(u"integer"_s, u"The brush's tile: its number in the tileset (0 first)."_s);
    tile.insert(u"minimum", 0);
    add({.name = u"tilePalette.set"_s,
         .description = u"The Tile palette's tool and tile (each optional): with a tool other than select and one "
                        u"entity with a Tilemap selected, the editor viewport paints it."_s,
         .parameters = objectSchema({{.name = u"tool"_s, .schema = tool}, {.name = u"tile"_s, .schema = tile}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (parameters.contains(u"tool"))
            {
                const QString name = parameters.value(u"tool").toString();
                const TileTool next = name == u"brush"   ? TileTool::Brush
                                      : name == u"fill"  ? TileTool::Fill
                                      : name == u"erase" ? TileTool::Erase
                                                         : TileTool::Select;
                if (next != m_tool)
                {
                    finishStroke();
                    m_tool = next;
                }
            }
            if (parameters.contains(u"tile"))
            {
                m_tile = parameters.value(u"tile").toInt();
            }
            return CommandOutcome{};
        });
    add({.name = u"tilePalette.state"_s,
         .description = u"The Tile palette: tool, tile, the Tilemap being painted (id, or null) and the cell under "
                        u"the cursor (null off the map)."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            QJsonObject state{{u"tool"_s, tileToolName(m_tool)}, {u"tile"_s, m_tile}};
            state.insert(u"target", target() ? QJsonValue{targetId()} : QJsonValue{});
            state.insert(u"hover",
                         m_hover ? QJsonValue{QJsonObject{{u"column"_s, m_hover->column}, {u"row"_s, m_hover->row}}}
                                 : QJsonValue{});
            return CommandOutcome{.result = state};
        });
}

TilePainter::~TilePainter()
{
    finishStroke();
    for (const QString& name : m_names)
    {
        m_commands.remove(name);
    }
}

std::optional<entt::entity> TilePainter::target() const
{
    if (m_tool == TileTool::Select)
    {
        return std::nullopt;
    }
    const std::vector<EntityId> selection = m_editor.selection();
    if (selection.size() != 1)
    {
        return std::nullopt;
    }
    const std::optional<entt::entity> entity = m_world.scene().find(selection.front());
    if (!entity || !m_world.scene().registry().all_of<Renderer::Tilemap, Scene::WorldTransform>(*entity))
    {
        return std::nullopt;
    }
    return entity;
}

QString TilePainter::targetId() const
{
    const std::vector<EntityId> selection = m_editor.selection();
    return selection.empty() ? QString{} : QString::fromStdString(selection.front().uuid().toString());
}

bool TilePainter::run(const QString& command, const QJsonObject& parameters)
{
    const Result<QJsonValue> ran = m_commands.execute(command, parameters);
    if (!ran)
    {
        MEOW2_LOG_WARN(m_log, "{}: {}", command.toStdString(), ran.error());
    }
    return ran.has_value();
}

bool TilePainter::update(const PaintInput& input)
{
    const std::optional<entt::entity> entity = target();
    if (m_stroking && (!entity || m_world.scene().idOf(*entity) != m_strokeTarget))
    {
        finishStroke(); // the selection or the tool changed under the stroke
    }
    m_hover.reset();
    if (!entity)
    {
        return false;
    }
    const auto& registry = m_world.scene().registry();
    const Renderer::Tilemap& map = registry.get<Renderer::Tilemap>(*entity);
    if (input.ray)
    {
        m_hover = cellAt(map, registry.get<Scene::WorldTransform>(*entity).matrix, *input.ray);
    }
    if (m_stroking)
    {
        if (!input.down)
        {
            finishStroke();
            return true;
        }
        if (m_hover && m_hover != m_last)
        {
            std::vector<TileCell> cells = m_last ? cellsBetween(*m_last, *m_hover) : std::vector<TileCell>{*m_hover};
            m_last = m_hover;
            paint(cells);
        }
        return true;
    }
    if (!input.pressed || !m_hover)
    {
        return false; // a press off the map: the viewport selects as usual
    }
    const QString id = targetId();
    if (input.ctrl)
    {
        // The eyedropper: the tile under the cursor becomes the brush.
        if (const std::int32_t picked = Renderer::tileAt(map, m_hover->column, m_hover->row); picked >= 0)
        {
            m_tile = picked;
            m_tool = TileTool::Brush;
        }
        return true;
    }
    if (m_tool == TileTool::Fill)
    {
        run(u"tilemap.floodFill"_s,
            {{u"id"_s, id}, {u"column"_s, m_hover->column}, {u"row"_s, m_hover->row}, {u"tile"_s, m_tile}});
        return true;
    }
    // Brush or Erase: a stroke, recorded at the release as one step back to the tiles it began from.
    m_stroking = true;
    m_strokeTarget = m_world.scene().idOf(*entity);
    m_painted.clear();
    m_before = QJsonArray{};
    for (std::int32_t row = 0; row < map.height; ++row)
    {
        for (std::int32_t column = 0; column < map.width; ++column)
        {
            m_before.append(Renderer::tileAt(map, column, row));
        }
    }
    m_last = m_hover;
    paint({*m_hover});
    return true;
}

void TilePainter::paint(const std::vector<TileCell>& cells)
{
    const std::int32_t value = m_tool == TileTool::Erase ? -1 : m_tile;
    QJsonArray tiles;
    for (const TileCell& cell : cells)
    {
        const auto found = m_painted.find(cell);
        if (found != m_painted.end() && found->second == value)
        {
            continue; // already painted in this stroke
        }
        m_painted[cell] = value;
        tiles.append(QJsonObject{{u"column"_s, cell.column}, {u"row"_s, cell.row}, {u"tile"_s, value}});
    }
    if (!tiles.isEmpty())
    {
        run(u"tilemap.setTiles"_s, {{u"id"_s, QString::fromStdString(m_strokeTarget.uuid().toString())},
                                    {u"tiles"_s, tiles},
                                    {u"preview"_s, true}});
    }
}

void TilePainter::finishStroke()
{
    if (!m_stroking)
    {
        return;
    }
    m_stroking = false;
    m_last.reset();
    if (m_painted.empty() || !m_world.scene().find(m_strokeTarget))
    {
        return;
    }
    // Every cell of the stroke again, with the tiles before it as `from`: one undo step for the whole stroke.
    QJsonArray tiles;
    for (const auto& [cell, value] : m_painted)
    {
        tiles.append(QJsonObject{{u"column"_s, cell.column}, {u"row"_s, cell.row}, {u"tile"_s, value}});
    }
    m_painted.clear();
    run(u"tilemap.setTiles"_s, {{u"id"_s, QString::fromStdString(m_strokeTarget.uuid().toString())},
                                {u"tiles"_s, tiles},
                                {u"from"_s, m_before}});
}

std::vector<Renderer::DebugLine> TilePainter::lines() const
{
    const std::optional<entt::entity> entity = target();
    if (!entity)
    {
        return {};
    }
    const auto& registry = m_world.scene().registry();
    const Renderer::Tilemap& map = registry.get<Renderer::Tilemap>(*entity);
    const Math::Mat4& world = registry.get<Scene::WorldTransform>(*entity).matrix;
    const auto toWorld = [&world](float x, float y)
    {
        using namespace DirectX;
        Math::Vec3 point;
        XMStoreFloat3(&point, XMVector3TransformCoord(XMVectorSet(x, y, 0.0F, 1.0F), XMLoadFloat4x4(&world)));
        return point;
    };
    std::vector<Renderer::DebugLine> lines;
    const auto rectangle = [&](float left, float top, float right, float bottom, Math::Color color)
    {
        const Math::Vec3 a = toWorld(left, top);
        const Math::Vec3 b = toWorld(right, top);
        const Math::Vec3 c = toWorld(right, bottom);
        const Math::Vec3 d = toWorld(left, bottom);
        lines.push_back({a, b, color});
        lines.push_back({b, c, color});
        lines.push_back({c, d, color});
        lines.push_back({d, a, color});
    };
    const float cell = map.cellSize;
    // The map's bounds, dim; the hovered cell bright: the tool's colour (the theme's red to erase).
    rectangle(0.0F, 0.0F, static_cast<float>(map.width) * cell, -static_cast<float>(map.height) * cell,
              Math::Color{0.5F, 0.5F, 0.55F, 1.0F});
    if (m_hover)
    {
        const float left = static_cast<float>(m_hover->column) * cell;
        const float top = -static_cast<float>(m_hover->row) * cell;
        const Math::Color color = m_tool == TileTool::Erase  ? Math::Color{0.9F, 0.12F, 0.18F, 1.0F}
                                  : m_tool == TileTool::Fill ? Math::Color{0.25F, 0.55F, 1.0F, 1.0F}
                                                             : Math::Color{1.0F, 0.85F, 0.2F, 1.0F};
        rectangle(left, top, left + cell, top - cell, color);
    }
    return lines;
}
} // namespace Meow2::Editor
