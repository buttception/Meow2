/// @file
/// @brief TilemapCommands (TilemapCommands.h).

#include "Editing/TilemapCommands.h"

#include "Commands/CommandSchema.h"

#include <Meow2/Core/Assert.h>

#include <algorithm>
#include <format>
#include <QJsonArray>
#include <QJsonObject>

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
    // Replaces an entity's Tilemap with `after` and returns the undo step that puts `before` back.
    const auto change = [this](EntityId id, const Renderer::Tilemap& before, const Renderer::Tilemap& after,
                               const QString& label) -> CommandOutcome
    {
        const auto apply = [this, id](const Renderer::Tilemap& to)
        {
            if (const std::optional<entt::entity> entity = m_world.scene().find(id))
            {
                if (auto* map = m_world.scene().registry().try_get<Renderer::Tilemap>(*entity))
                {
                    *map = to;
                    m_world.markChanged();
                }
            }
        };
        apply(after);
        return CommandOutcome{.undoStep = UndoStep{.label = label,
                                                   .undo = [apply, before] { apply(before); },
                                                   .redo =
                                                       [apply, after]
                                                   {
                                                       apply(after);
                                                   }}};
    };

    QJsonObject tileList = propertySchema(u"array"_s, u"Cells to set: [{\"column\": c, \"row\": r, \"tile\": t}], "
                                                      u"rows counted from the top, tile −1 to empty a cell."_s);
    add({.name = u"tilemap.setTiles"_s,
         .description = u"Sets cells of a Tilemap to tiles of its tileset (numbered left to right, top to bottom "
                        u"from 0; −1 empties a cell). One undo step."_s,
         .parameters = objectSchema({idProperty, {.name = u"tiles"_s, .schema = tileList, .required = true}})},
        [mapOf, change](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<std::pair<EntityId, Renderer::Tilemap*>> found = mapOf(parameters);
            if (!found)
            {
                return Unexpected<Error>{found.error()};
            }
            const Renderer::Tilemap before = *found->second;
            Renderer::Tilemap after = before;
            after.tiles = fullTiles(before);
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
            return change(found->first, before, after, u"Set tiles"_s);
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
