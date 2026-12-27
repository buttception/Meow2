#pragma once

/// @file
/// @brief AssetsDock: the project folder's files as a tree.

#include <functional>
#include <memory>
#include <QDockWidget>
#include <QPoint>
#include <QString>

class QAbstractFileIconProvider;
class QFileInfo;
class QFileSystemModel;
class QModelIndex;
class QSortFilterProxyModel;
class QTreeView;

namespace Meow2::Editor
{
/// @brief A dock listing every file of the project in its folders, but the `.meta` sidecars.
///
/// Activating an entry (double-click, or Enter) hands its native path to onActivate(); the window turns that into a
/// command (`scene.open` for a scene, `asset.importModel` for a model), so the dock changes nothing itself. The tree
/// follows the folder on disk as files come and go (QFileSystemModel watches it).
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every widget.
/// @brief Which of the engine's asset icons stands for a file: Folder, Scene, Mesh, Texture, ..., or Unknown.
/// @param file The file or folder.
/// @return The icon's name (assets/icons/assets/<name>.svg).
[[nodiscard]] QString assetIconName(const QFileInfo& file);

class AssetsDock final : public QDockWidget
{
public:
    /// @brief An empty dock; setProject() fills it.
    /// @param parent Qt owner, usually the main window.
    explicit AssetsDock(QWidget* parent = nullptr);

    /// @brief Detaches the icons from the model before they go.
    ~AssetsDock() override;

    AssetsDock(const AssetsDock&) = delete;            ///< A widget.
    AssetsDock& operator=(const AssetsDock&) = delete; ///< A widget.

    /// @brief Shows a project folder.
    /// @param folder The folder, a native path.
    void setProject(const QString& folder);

    /// @brief The folder shown.
    /// @return A native path, or empty.
    [[nodiscard]] const QString& project() const
    {
        return m_folder;
    }

    /// @brief What to do with an activated entry: called with its native path.
    /// @param handler The handler; replaces any earlier one.
    void onActivate(std::function<void(const QString&)> handler)
    {
        m_onActivate = std::move(handler);
    }

    /// @brief What to do on a right-click: called with the clicked entry's native path (the project folder when the
    ///        click is on empty space) and where to show a menu, in screen coordinates.
    /// @param handler The handler; replaces any earlier one.
    void onMenu(std::function<void(const QString&, const QPoint&)> handler)
    {
        m_onMenu = std::move(handler);
    }

    /// @brief Activates an entry as a double-click would (tests, and the tree's own signal).
    /// @param path The file, a native path; folders are ignored.
    void activate(const QString& path);

private:
    /// @brief The native path of a row of the tree.
    [[nodiscard]] QString pathOf(const QModelIndex& index) const;

    QFileSystemModel* m_model;                                   ///< Owned by Qt (parent–child).
    QSortFilterProxyModel* m_shown;                              ///< m_model without the .meta files; owned by Qt.
    QTreeView* m_tree;                                           ///< Owned by Qt.
    QString m_folder;                                            ///< setProject().
    std::function<void(const QString&)> m_onActivate;            ///< onActivate().
    std::function<void(const QString&, const QPoint&)> m_onMenu; ///< onMenu().
    std::unique_ptr<QAbstractFileIconProvider> m_icons; ///< The asset icons; the model doesn't own its provider.
};
} // namespace Meow2::Editor
