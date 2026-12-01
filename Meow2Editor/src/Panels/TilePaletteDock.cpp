/// @file
/// @brief TilePaletteDock (TilePaletteDock.h).

#include "Panels/TilePaletteDock.h"

#include <algorithm>
#include <format>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPixmap>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief How large a tile is shown in the palette, in logical pixels: pixel-art tiles scaled up, big tiles down.
constexpr int c_tileIcon = 40;
} // namespace

TilePaletteDock::TilePaletteDock(TilePaletteDockDeps deps, QWidget* parent)
    : QDockWidget(u"Tile palette"_s, parent)
    , m_deps(std::move(deps))
{
    setObjectName(u"TilePaletteDock"_s); // QMainWindow::saveState() keys docks by object name
    auto* content = new QWidget(this);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(6, 6, 6, 6);
    m_title = new QLabel(content);
    m_title->setWordWrap(true);
    layout->addWidget(m_title);

    auto* tools = new QHBoxLayout();
    const std::array<std::pair<TileTool, QString>, 4> named{{{TileTool::Select, u"Select"_s},
                                                             {TileTool::Brush, u"Brush"_s},
                                                             {TileTool::Fill, u"Fill"_s},
                                                             {TileTool::Erase, u"Erase"_s}}};
    for (const auto& [tool, text] : named)
    {
        auto* button = new QToolButton(content);
        button->setText(text);
        button->setObjectName(u"TileTool."_s + tileToolName(tool));
        button->setCheckable(true);
        button->setAutoRaise(true);
        connect(button, &QToolButton::clicked, this,
                [this, tool] { set({{u"tool"_s, tileToolName(tool)}}); }); // the check follows in refresh()
        tools->addWidget(button);
        m_tools[static_cast<std::size_t>(tool)] = button;
    }
    m_tools[static_cast<std::size_t>(TileTool::Select)]->setToolTip(u"The viewport selects, as usual"_s);
    m_tools[static_cast<std::size_t>(TileTool::Brush)]->setToolTip(
        u"Drag over the map to paint the chosen tile (Ctrl + click picks a tile from the map)"_s);
    m_tools[static_cast<std::size_t>(TileTool::Fill)]->setToolTip(
        u"Click a cell to fill its region (the cells joined to it with the same tile)"_s);
    m_tools[static_cast<std::size_t>(TileTool::Erase)]->setToolTip(u"Drag over the map to empty cells"_s);
    tools->addStretch(1);
    layout->addLayout(tools);

    m_tiles = new QListWidget(content);
    m_tiles->setObjectName(u"TilePaletteTiles"_s);
    m_tiles->setViewMode(QListView::IconMode);
    m_tiles->setIconSize(QSize{c_tileIcon, c_tileIcon});
    m_tiles->setResizeMode(QListView::Adjust);
    m_tiles->setMovement(QListView::Static);
    m_tiles->setSpacing(2);
    m_tiles->setUniformItemSizes(true);
    connect(m_tiles, &QListWidget::itemClicked, this,
            [this](QListWidgetItem* item)
            {
                // Choosing a tile also picks the brush, unless a tool that uses it is already on.
                QJsonObject parameters{{u"tile"_s, item->data(Qt::UserRole).toInt()}};
                if (m_deps.painter.tool() == TileTool::Select || m_deps.painter.tool() == TileTool::Erase)
                {
                    parameters.insert(u"tool", u"brush"_s);
                }
                set(parameters);
            });
    layout->addWidget(m_tiles, 1);
    setWidget(content);
    setMinimumSize(200, 160);
}

void TilePaletteDock::set(const QJsonObject& parameters)
{
    if (const Result<QJsonValue> ran = m_deps.commands.execute(u"tilePalette.set", parameters); !ran)
    {
        MEOW2_LOG_WARN(m_deps.log, "tilePalette.set: {}", ran.error());
    }
}

void TilePaletteDock::refresh()
{
    for (std::size_t i = 0; i < m_tools.size(); ++i)
    {
        m_tools[i]->setChecked(static_cast<std::size_t>(m_deps.painter.tool()) == i);
    }
    // The map shown: the one selected entity's, as the painter paints.
    const std::vector<EntityId> selection = m_deps.editor.selection();
    const Renderer::Tilemap* map = nullptr;
    if (selection.size() == 1)
    {
        if (const std::optional<entt::entity> entity = m_deps.world.scene().find(selection.front()))
        {
            map = m_deps.world.scene().registry().try_get<Renderer::Tilemap>(*entity);
        }
    }
    if (map == nullptr)
    {
        if (!m_shownKey.isEmpty() || m_title->text().isEmpty())
        {
            m_shownKey.clear();
            m_tiles->clear();
            m_title->setText(u"Select an entity with a Tilemap to paint it."_s);
        }
        return;
    }
    const QString key = QString::fromStdString(std::format("{} {} {} {} {}", selection.front().uuid().toString(),
                                                           map->tileset.uuid().toString(), map->tileWidth,
                                                           map->tileHeight, map->spacing));
    if (key != m_shownKey)
    {
        m_shownKey = key;
        showTiles(*map);
    }
    // The painter's tile chosen in the list, without running the command again.
    const QSignalBlocker quiet{m_tiles};
    for (int i = 0; i < m_tiles->count(); ++i)
    {
        QListWidgetItem* item = m_tiles->item(i);
        item->setSelected(item->data(Qt::UserRole).toInt() == m_deps.painter.tile());
    }
}

void TilePaletteDock::showTiles(const Renderer::Tilemap& map)
{
    m_tiles->clear();
    if (!map.tileset.isValid())
    {
        m_title->setText(u"The Tilemap has no tileset: pick one in the Inspector."_s);
        return;
    }
    if (!m_deps.picture)
    {
        m_title->setText(u"The tileset's picture can't be shown here."_s);
        return;
    }
    const Result<QImage> image = m_deps.picture(QString::fromStdString(map.tileset.uuid().toString()));
    if (!image)
    {
        m_title->setText(QString::fromStdString(std::format("The tileset can't be read: {}", image.error().message)));
        return;
    }
    if (map.tileWidth <= 0 || map.tileHeight <= 0 || map.spacing < 0)
    {
        m_title->setText(u"The Tilemap's tile size is empty."_s);
        return;
    }
    // Cut as the renderer cuts it (buildTilemapQuads()): left to right, top to bottom, the spacing between tiles.
    const int columns = (image->width() + map.spacing) / (map.tileWidth + map.spacing);
    const int rows = (image->height() + map.spacing) / (map.tileHeight + map.spacing);
    for (int row = 0; row < rows; ++row)
    {
        for (int column = 0; column < columns; ++column)
        {
            const QImage tile = image->copy(column * (map.tileWidth + map.spacing),
                                            row * (map.tileHeight + map.spacing), map.tileWidth, map.tileHeight);
            // Nearest-neighbour scaling, so pixel-art tiles stay crisp at the icon's size.
            const QPixmap icon =
                QPixmap::fromImage(tile.scaled(c_tileIcon, c_tileIcon, Qt::KeepAspectRatio, Qt::FastTransformation));
            auto* item = new QListWidgetItem(QIcon{icon}, QString::number(row * columns + column), m_tiles);
            item->setData(Qt::UserRole, row * columns + column);
            item->setToolTip(u"Tile %1"_s.arg(row * columns + column));
        }
    }
    m_title->setText(u"%1 tiles of %2 × %3 pixels. Pick one, then a tool."_s.arg(columns * rows)
                         .arg(map.tileWidth)
                         .arg(map.tileHeight));
}
} // namespace Meow2::Editor
