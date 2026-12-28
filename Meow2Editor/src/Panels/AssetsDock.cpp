/// @file
/// @brief AssetsDock (AssetsDock.h).

#include "Panels/AssetsDock.h"

#include "Panels/TreeBranches.h"

#include <QAbstractFileIconProvider>
#include <QCollator>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHash>
#include <QHeaderView>
#include <QIcon>
#include <QRegularExpression>
#include <QSortFilterProxyModel>
#include <QTreeView>
#if MEOW2_EDITOR_SVG_ICONS
#include <QPainter>
#include <QPixmap>
#include <QSvgRenderer>
#endif

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

QString assetIconName(const QFileInfo& file)
{
    if (file.isDir())
    {
        return u"Folder"_s;
    }
    const QString suffix = file.suffix().toLower();
    if (suffix == u"m2scene"_s)
    {
        return u"Scene"_s;
    }
    if (suffix == u"m2prefab"_s)
    {
        return u"Prefab"_s;
    }
    if (suffix == u"gltf"_s || suffix == u"glb"_s)
    {
        return u"Mesh"_s;
    }
    if (suffix == u"png"_s || suffix == u"jpg"_s || suffix == u"jpeg"_s || suffix == u"m2texture"_s)
    {
        return u"Texture"_s;
    }
    if (suffix == u"m2material"_s)
    {
        return u"Material"_s;
    }
    if (suffix == u"lua"_s || suffix == u"cs"_s || suffix == u"m2tree"_s)
    {
        return u"Script"_s;
    }
    if (suffix == u"hlsl"_s || suffix == u"m2shader"_s)
    {
        return u"Shader"_s;
    }
    if (suffix == u"wav"_s || suffix == u"mp3"_s || suffix == u"flac"_s || suffix == u"ogg"_s ||
        suffix == u"m2soundgroup"_s)
    {
        return u"Audio"_s;
    }
    if (suffix == u"ttf"_s || suffix == u"otf"_s)
    {
        return u"Font"_s;
    }
    if (suffix == u"m2save"_s)
    {
        return u"Save"_s;
    }
    return u"Unknown"_s;
}

namespace
{
/// @brief The engine's asset icons (assets/icons/assets/*.svg, built in as :/icons/<Name>.svg) for the Assets tree.
///        Drawn once per icon into a pixmap; without Qt's Svg module, Qt's own file icons.
class AssetIconProvider final : public QAbstractFileIconProvider
{
public:
    [[nodiscard]] QIcon icon(const QFileInfo& info) const override
    {
#if MEOW2_EDITOR_SVG_ICONS
        const QString name = assetIconName(info);
        auto cached = m_icons.find(name);
        if (cached == m_icons.end())
        {
            QSvgRenderer renderer(u":/icons/%1.svg"_s.arg(name));
            QIcon icon;
            for (const int size : {16, 24, 32, 48, 64, 96}) // sharp at the tree's size on high-DPI displays too
            {
                QPixmap pixmap(size, size);
                pixmap.fill(Qt::transparent);
                QPainter painter(&pixmap);
                renderer.render(&painter);
                icon.addPixmap(pixmap);
            }
            cached = m_icons.insert(name, icon);
        }
        return *cached;
#else
        return QAbstractFileIconProvider::icon(info);
#endif
    }

private:
    mutable QHash<QString, QIcon> m_icons; ///< By icon name, made on first use.
};

/// @brief What the Assets tree shows of the file model, in order: folders first, then by name, numbers by their value.
///
/// The file model sorts too, but only some time after it has listed files in the disk's order, which is any order on
/// Linux. Here each file goes to its place as it appears.
class AssetOrder final : public QSortFilterProxyModel
{
public:
    /// @brief Orders the files of `files`.
    /// @param files  The model to show; must outlive this.
    /// @param parent Qt parent, which deletes this.
    AssetOrder(QFileSystemModel& files, QObject* parent)
        : QSortFilterProxyModel(parent)
        , m_files(files)
    {
        m_names.setNumericMode(true);
        m_names.setCaseSensitivity(Qt::CaseInsensitive);
        setSourceModel(&files);
        sort(0);
    }

protected:
    [[nodiscard]] bool lessThan(const QModelIndex& left, const QModelIndex& right) const override
    {
        const bool folder = m_files.isDir(left);
        if (folder != m_files.isDir(right))
        {
            return folder;
        }
        return m_names.compare(m_files.fileName(left), m_files.fileName(right)) < 0;
    }

private:
    QFileSystemModel& m_files; ///< The source model, by its own type.
    QCollator m_names;         ///< "slot 2" before "slot 10".
};
} // namespace

AssetsDock::AssetsDock(QWidget* parent)
    : QDockWidget(u"Assets"_s, parent)
    , m_model(new QFileSystemModel(this)) // Qt parent–child ownership
    , m_shown(new AssetOrder(*m_model, this))
    , m_tree(new ArrowTreeView(this))
{
    setObjectName(u"AssetsDock"_s); // QMainWindow::saveState() keys docks by object name
    m_icons = std::make_unique<AssetIconProvider>();
    m_model->setIconProvider(m_icons.get());
    // Every file of the project, known or not, so nothing on disk goes missing here. Only the .meta sidecars stay out:
    // the editor writes one beside each asset, and they'd double the list.
    m_shown->setFilterRegularExpression(
        QRegularExpression(u"^(?!.*\\.meta$)"_s, QRegularExpression::CaseInsensitiveOption));
    m_tree->setModel(m_shown);
    m_tree->setObjectName(u"AssetsTree"_s);
    m_tree->setHeaderHidden(true);
    // Files can be dragged out (a prefab into the Hierarchy), never moved: that would lose their .meta.
    m_tree->setDragEnabled(true);
    m_tree->setDragDropMode(QAbstractItemView::DragOnly);
    m_tree->setIconSize(QSize(28, 28)); // the asset icons are pictures, too small to read at the default 16 px
    for (int column = 1; column < m_model->columnCount(); ++column)
    {
        m_tree->hideColumn(column); // size, type, date: the name is enough here
    }
    connect(m_tree, &QTreeView::activated, this, [this](const QModelIndex& index) { activate(pathOf(index)); });
    // Right-click: the window's menu (create a material, an instance of the one clicked, ...).
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeView::customContextMenuRequested, this,
            [this](const QPoint& at)
            {
                if (!m_onMenu)
                {
                    return;
                }
                const QModelIndex index = m_tree->indexAt(at);
                m_onMenu(index.isValid() ? pathOf(index) : m_folder, m_tree->viewport()->mapToGlobal(at));
            });
    setWidget(m_tree);
}

AssetsDock::~AssetsDock()
{
    m_model->setIconProvider(nullptr); // the model (a child, deleted after this) must not ask a deleted provider
}

void AssetsDock::setProject(const QString& folder)
{
    if (folder == m_folder)
    {
        return;
    }
    m_folder = folder;
    m_tree->setRootIndex(m_shown->mapFromSource(m_model->setRootPath(folder)));
}

QString AssetsDock::pathOf(const QModelIndex& index) const
{
    return m_model->filePath(m_shown->mapToSource(index));
}

void AssetsDock::activate(const QString& path)
{
    if (m_onActivate && QFileInfo{path}.isFile())
    {
        m_onActivate(path);
    }
}
} // namespace Meow2::Editor
