/// @file
/// @brief TilemapCommands (TilemapCommands.h).

#include "Editing/TilemapCommands.h"

#include "Commands/CommandSchema.h"

#include <Meow2/Core/Assert.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <QJsonArray>
#include <QJsonObject>
#include <utility>
#include <vector>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief The largest map a resize makes, cells a side: big enough for any level, small enough that a typo can't
///        ask for billions of cells. The collision grid is capped at it too, since `width` and `height` are also
///        free fields in the Inspector.
constexpr std::int32_t c_maxSide = 4096;
} // namespace

Physics2D::TileGrid tileGridOf(const Renderer::Tilemap& map)
{
    Physics2D::TileGrid grid{.width = std::clamp(map.width, 0, c_maxSide),
                             .height = std::clamp(map.height, 0, c_maxSide),
                             .cellSize = map.cellSize,
                             .solid = {}};
    grid.solid.resize(static_cast<std::size_t>(grid.width) * static_cast<std::size_t>(grid.height));
    for (std::int32_t row = 0; row < grid.height; ++row)
    {
        for (std::int32_t column = 0; column < grid.width; ++column)
        {
            grid.solid[static_cast<std::size_t>(row) * static_cast<std::size_t>(grid.width) +
                       static_cast<std::size_t>(column)] = Renderer::tileAt(map, column, row) >= 0 ? 1 : 0;
        }
    }
    return grid;
}

namespace
{
/// @brief A map's tiles as a full width × height list (a short list padded with empty cells), so cells can be set by
///        index.
std::vector<std::int32_t> fullTiles(const Renderer::Tilemap& map)
{
    std::vector<std::int32_t> tiles(
        static_cast<std::size_t>(std::max(map.width, 0)) * static_cast<std::size_t>(std::max(map.height, 0)), -1);
    for (std::size_t i = 0; i < tiles.size() && i < map.tiles.size(); ++i)
    {
        tiles[i] = map.tiles[i];
    }
    return tiles;
}

QJsonObject integerSchema(const QString& description, int minimum, int maximum)
{
    QJsonObject schema = propertySchema(u"integer"_s, description);
    schema.insert(u"minimum", minimum);
    schema.insert(u"maximum", maximum);
    return schema;
}
} // namespace

TilemapCommands::TilemapCommands(EditorCommandRegistry& commands, EditorWorld& world)
    : m_commands(commands)
    , m_world(world)
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        m_names.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_commands.add(std::move(info), std::move(handler));
        MEOW2_ASSERT(added, "tilemap commands are registered once");
    };
    const SchemaProperty idProperty{.name = u"id"_s,
                                    .schema = propertySchema(u"string"_s, u"The ID of an entity with a Tilemap."_s),
                                    .required = true};

    // The entity's Tilemap, by ID.
    const auto mapOf = [this](const QJsonObject& parameters) -> Result<std::pair<EntityId, Renderer::Tilemap*>>
    {
        Result<Uuid> uuid = Uuid::parse(parameters.value(u"id").toString().toStdString());
        if (!uuid)
        {
            return fail(ErrorCode::InvalidArgument, std::format("id: not an entity ID ({})", uuid.error().message));
        }
        const EntityId id = EntityId::fromUuid(*uuid).value_or(EntityId{});
        const std::optional<entt::entity> entity = m_world.scene().find(id);
        if (!entity)
        {
            return fail(ErrorCode::NotFound, std::format("no entity {} in the scene", uuid->toString()));
        }
        auto* map = m_world.scene().registry().try_get<Renderer::Tilemap>(*entity);
        if (map == nullptr)
        {
            return fail(ErrorCode::NotFound, "the entity has no Tilemap");
        }
        return std::pair{id, map};
    };
    // Replaces an entity's Tilemap with `after` and returns the undo step that puts `before` back. A preview (a
    // paint stroke under way) applies it without an undo step and without announcing a change: the docks would
    // rebuild at every cell, and the viewports draw the map from the scene each frame anyway.
    const auto change = [this](EntityId id, const Renderer::Tilemap& before, const Renderer::Tilemap& after,
                               const QString& label, bool preview = false) -> CommandOutcome
    {
        const auto apply = [this, id](const Renderer::Tilemap& to, bool announce)
        {
            if (const std::optional<entt::entity> entity = m_world.scene().find(id))
            {
                if (auto* map = m_world.scene().registry().try_get<Renderer::Tilemap>(*entity))
                {
                    *map = to;
                    if (announce)
                    {
                        m_world.markChanged();
                    }
                }
            }
        };
        apply(after, !preview);
        if (preview)
        {
            return CommandOutcome{};
        }
        return CommandOutcome{.undoStep = UndoStep{.label = label,
                                                   .undo = [apply, before] { apply(before, true); },
                                                   .redo =
                                                       [apply, after]
                                                   {
                                                       apply(after, true);
                                                   }}};
    };

    QJsonObject tileList = propertySchema(u"array"_s, u"Cells to set: [{\"column\": c, \"row\": r, \"tile\": t}], "
                                                      u"rows counted from the top, tile −1 to empty a cell."_s);
    add({.name = u"tilemap.setTiles"_s,
         .description = u"Sets cells of a Tilemap to tiles of its tileset (numbered left to right, top to bottom "
                        u"from 0; −1 empties a cell). One undo step. preview: apply without an undo step (while a "
                        u"paint stroke goes on). from: the whole tiles list undo goes back to (where the stroke "
                        u"began), row by row from the top; by default the one before this call."_s,
         .parameters = objectSchema(
             {idProperty,
              {.name = u"tiles"_s, .schema = tileList, .required = true},
              {.name = u"preview"_s, .schema = propertySchema(u"boolean"_s, u"Apply without an undo step."_s)},
              {.name = u"from"_s,
               .schema = propertySchema(u"array"_s, u"The tiles undo restores: whole numbers, −1 empty."_s)}})},
        [mapOf, change](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<std::pair<EntityId, Renderer::Tilemap*>> found = mapOf(parameters);
            if (!found)
            {
                return Unexpected<Error>{found.error()};
            }
            Renderer::Tilemap before = *found->second;
            if (parameters.contains(u"from"))
            {
                std::vector<std::int32_t> from;
                for (const QJsonValue& tile : parameters.value(u"from").toArray())
                {
                    const double number = tile.toDouble(-2.0);
                    if (!tile.isDouble() || number < -1.0 || std::floor(number) != number || number > 1 << 24)
                    {
                        return fail(ErrorCode::InvalidArgument, "from: whole numbers from −1 up");
                    }
                    from.push_back(static_cast<std::int32_t>(number));
                }
                before.tiles = std::move(from);
            }
            Renderer::Tilemap after = *found->second;
            after.tiles = fullTiles(after);
            for (const QJsonValue& entry : parameters.value(u"tiles").toArray())
            {
                const QJsonObject cell = entry.toObject();
                const QJsonValue column = cell.value(u"column");
                const QJsonValue row = cell.value(u"row");
                const QJsonValue tile = cell.value(u"tile");
                if (!column.isDouble() || !row.isDouble() || !tile.isDouble())
                {
                    return fail(ErrorCode::InvalidArgument, "each cell needs a column, a row and a tile");
                }
                const int c = column.toInt(-1);
                const int r = row.toInt(-1);
                if (c < 0 || r < 0 || c >= before.width || r >= before.height)
                {
                    return fail(ErrorCode::InvalidArgument, std::format("cell ({}, {}) is outside the {} × {} map", c,
                                                                        r, before.width, before.height));
                }
                after.tiles[static_cast<std::size_t>(r) * static_cast<std::size_t>(before.width) +
                            static_cast<std::size_t>(c)] = std::max(tile.toInt(-1), -1);
            }
            return change(found->first, before, after, u"Paint tiles"_s, parameters.value(u"preview").toBool());
        });

    add({.name = u"tilemap.floodFill"_s,
         .description = u"Fills the region around a cell: the cell and every cell joined to it by sides (not corners) "
                        u"that holds the same tile (or is empty, if it is), with one tile (−1 empties them), like a "
                        u"paint bucket. One undo step; nothing changes when the region already holds that tile."_s,
         .parameters = objectSchema(
             {idProperty,
              {.name = u"column"_s, .schema = integerSchema(u"The cell's column."_s, 0, c_maxSide), .required = true},
              {.name = u"row"_s, .schema = integerSchema(u"Its row, from the top."_s, 0, c_maxSide), .required = true},
              {.name = u"tile"_s, .schema = integerSchema(u"The tile, or −1."_s, -1, 1 << 24), .required = true}})},
        [mapOf, change](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<std::pair<EntityId, Renderer::Tilemap*>> found = mapOf(parameters);
            if (!found)
            {
                return Unexpected<Error>{found.error()};
            }
            const Renderer::Tilemap before = *found->second;
            const int column = parameters.value(u"column").toInt();
            const int row = parameters.value(u"row").toInt();
            if (column >= before.width || row >= before.height)
            {
                return fail(ErrorCode::InvalidArgument, std::format("cell ({}, {}) is outside the {} × {} map", column,
                                                                    row, before.width, before.height));
            }
            const int tile = std::max(parameters.value(u"tile").toInt(), -1);
            Renderer::Tilemap after = before;
            after.tiles = fullTiles(before);
            const auto width = static_cast<std::size_t>(before.width);
            const auto at = [width](int c, int r)
            {
                return static_cast<std::size_t>(r) * width + static_cast<std::size_t>(c);
            };
            const std::int32_t old = after.tiles[at(column, row)];
            if (old == tile)
            {
                return CommandOutcome{}; // already that tile: nothing to record
            }
            // A breadth-first walk with an explicit list (no recursion: a big map would overflow the stack).
            std::vector<std::pair<int, int>> open{{column, row}};
            after.tiles[at(column, row)] = tile;
            while (!open.empty())
            {
                const auto [c, r] = open.back();
                open.pop_back();
                for (const auto& [dc, dr] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}})
                {
                    const int nc = c + dc;
                    const int nr = r + dr;
                    if (nc >= 0 && nr >= 0 && nc < before.width && nr < before.height && after.tiles[at(nc, nr)] == old)
                    {
                        after.tiles[at(nc, nr)] = tile; // marked as it's queued, so no cell is queued twice
                        open.emplace_back(nc, nr);
                    }
                }
            }
            return change(found->first, before, after, u"Fill region"_s);
        });

    add({.name = u"tilemap.fill"_s,
         .description = u"Fills a rectangle of a Tilemap's cells with one tile (−1 empties them). One undo step."_s,
         .parameters = objectSchema(
             {idProperty,
              {.name = u"column"_s,
               .schema = integerSchema(u"The rectangle's left column."_s, 0, c_maxSide),
               .required = true},
              {.name = u"row"_s, .schema = integerSchema(u"Its top row."_s, 0, c_maxSide), .required = true},
              {.name = u"width"_s, .schema = integerSchema(u"Its width in cells."_s, 1, c_maxSide), .required = true},
              {.name = u"height"_s, .schema = integerSchema(u"Its height in cells."_s, 1, c_maxSide), .required = true},
              {.name = u"tile"_s, .schema = integerSchema(u"The tile, or −1."_s, -1, 1 << 24), .required = true}})},
        [mapOf, change](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<std::pair<EntityId, Renderer::Tilemap*>> found = mapOf(parameters);
            if (!found)
            {
                return Unexpected<Error>{found.error()};
            }
            const Renderer::Tilemap before = *found->second;
            const int column = parameters.value(u"column").toInt();
            const int row = parameters.value(u"row").toInt();
            const int width = parameters.value(u"width").toInt();
            const int height = parameters.value(u"height").toInt();
            if (column + width > before.width || row + height > before.height)
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("the rectangle runs off the {} × {} map", before.width, before.height));
            }
            Renderer::Tilemap after = before;
            after.tiles = fullTiles(before);
            const int tile = std::max(parameters.value(u"tile").toInt(), -1);
            for (int r = row; r < row + height; ++r)
            {
                for (int c = column; c < column + width; ++c)
                {
                    after.tiles[static_cast<std::size_t>(r) * static_cast<std::size_t>(before.width) +
                                static_cast<std::size_t>(c)] = tile;
                }
            }
            return change(found->first, before, after, u"Fill tiles"_s);
        });

    add({.name = u"tilemap.resize"_s,
         .description = u"Changes a Tilemap's size in cells, keeping every tile in its cell: columns and rows are "
                        u"added or cut at the right and the bottom. One undo step."_s,
         .parameters = objectSchema(
             {idProperty,
              {.name = u"width"_s, .schema = integerSchema(u"Cells across."_s, 0, c_maxSide), .required = true},
              {.name = u"height"_s, .schema = integerSchema(u"Cells down."_s, 0, c_maxSide), .required = true}})},
        [mapOf, change](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<std::pair<EntityId, Renderer::Tilemap*>> found = mapOf(parameters);
            if (!found)
            {
                return Unexpected<Error>{found.error()};
            }
            const Renderer::Tilemap before = *found->second;
            Renderer::Tilemap after = before;
            after.width = parameters.value(u"width").toInt();
            after.height = parameters.value(u"height").toInt();
            after.tiles.assign(static_cast<std::size_t>(after.width) * static_cast<std::size_t>(after.height), -1);
            for (std::int32_t r = 0; r < std::min(before.height, after.height); ++r)
            {
                for (std::int32_t c = 0; c < std::min(before.width, after.width); ++c)
                {
                    after.tiles[static_cast<std::size_t>(r) * static_cast<std::size_t>(after.width) +
                                static_cast<std::size_t>(c)] = Renderer::tileAt(before, c, r);
                }
            }
            return change(found->first, before, after, u"Resize tilemap"_s);
        });

    add({.name = u"tilemap.get"_s,
         .description = u"A Tilemap's size and tiles: one array per row, from the top, −1 for an empty cell."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema({idProperty})},
        [mapOf](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<std::pair<EntityId, Renderer::Tilemap*>> found = mapOf(parameters);
            if (!found)
            {
                return Unexpected<Error>{found.error()};
            }
            const Renderer::Tilemap& map = *found->second;
            QJsonArray rows;
            for (std::int32_t r = 0; r < map.height; ++r)
            {
                QJsonArray row;
                for (std::int32_t c = 0; c < map.width; ++c)
                {
                    row.append(Renderer::tileAt(map, c, r));
                }
                rows.append(row);
            }
            return CommandOutcome{
                .result = QJsonObject{{u"width"_s, map.width}, {u"height"_s, map.height}, {u"rows"_s, rows}}};
        });
}

TilemapCommands::~TilemapCommands()
{
    for (const QString& name : m_names)
    {
        m_commands.remove(name);
    }
}
} // namespace Meow2::Editor
