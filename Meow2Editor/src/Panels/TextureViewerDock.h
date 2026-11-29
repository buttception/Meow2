#pragma once

/// @file
/// @brief TextureViewerDock: one texture asset's viewer, as Unreal's texture editor: the picture with channel, mip and
///        zoom controls, its size, format and memory, and its import settings.

#include "Commands/EditorCommandRegistry.h"

#include <Meow2/Core/Log/Logger.h>

#include <array>
#include <cstdint>
#include <functional>
#include <QDockWidget>
#include <QImage>
#include <QPoint>
#include <QString>

class QCheckBox;
class QComboBox;
class QLabel;
class QScrollArea;
class QToolButton;

namespace Meow2::Editor
{
/// @brief A dock showing one texture (`texture.image`, `texture.info`) and editing its import settings
///        (`texture.setSettings`): everything through commands, so it changes nothing itself.
///
/// - **Channels:** R, G, B and A buttons; one channel alone shows as grey (roughness, alpha). Alpha shows over a
///   checkerboard.
/// - **Mips:** a drop-down of the levels, each with its size.
/// - **Zoom:** Ctrl + wheel or the buttons, 1/16× to 32×; past 1× pixels show as squares, not blurred. Drag to pan.
/// - **Settings:** kind (colour, data, normal map), compression and mipmaps; a change cooks the texture again and every
///   material using it updates.
///
/// The picture is the uncompressed mip chain (compression changes the pixels only slightly). The dock refreshes when
/// `revision` changes (an undo, an agent's edit).
///
/// **Speed:** the current mip's picture is kept, every channel as stored, and fetched again only when the mip or the
/// revision changes; the channel buttons only re-mask it (showChannels()). It comes from `mipPicture`
/// (AssetCommands::textureMip(), no PNG), or from `texture.image` when that isn't given.
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every widget.
class TextureViewerDock final : public QDockWidget
{
public:
    /// @brief A viewer for one texture.
    /// @param commands Runs the texture commands.
    /// @param texture  The texture's asset ID.
    /// @param revision Counts edits to assets (AssetCommands::revision()); a change shows the texture again. Unset:
    ///                 only the dock's own edits refresh it.
    /// @param mipPicture A mip level's picture, every channel (AssetCommands::textureMip() for this texture). Unset:
    ///                   read through `texture.image`, which is much slower (a PNG each time).
    /// @param log      Receives commands that fail.
    /// @param parent   Qt owner, usually the main window.
    TextureViewerDock(EditorCommandRegistry& commands, QString texture, std::function<std::uint64_t()> revision,
                      std::function<Result<QImage>(int mip)> mipPicture, Log::Logger& log, QWidget* parent = nullptr);

    TextureViewerDock(const TextureViewerDock&) = delete;            ///< A widget.
    TextureViewerDock& operator=(const TextureViewerDock&) = delete; ///< A widget.

    /// @brief The texture shown.
    /// @return Its asset ID.
    [[nodiscard]] const QString& texture() const
    {
        return m_texture;
    }

    /// @brief Shows the texture again if an asset changed since the last refresh (called every frame while visible).
    void refresh();

    /// @brief The zoom: 1 shows one texel per screen pixel.
    /// @return The factor.
    [[nodiscard]] double zoom() const
    {
        return m_zoom;
    }

    /// @brief Changes the zoom, kept between 1/16 and 32.
    /// @param zoom The factor.
    void setZoom(double zoom);

    /// @brief The picture as last shown (the mip and channels chosen, before zooming): for tests.
    /// @return The image.
    [[nodiscard]] const QImage& picture() const
    {
        return m_picture;
    }

    /// @brief The info line under the picture (size, format, memory): for tests.
    /// @return The label.
    [[nodiscard]] QLabel& info() const
    {
        return *m_info;
    }

    /// @brief The kind drop-down (colour, data, normal map): for tests.
    /// @return The drop-down.
    [[nodiscard]] QComboBox& kind() const
    {
        return *m_kind;
    }

    /// @brief A channel button: 0 R, 1 G, 2 B, 3 A. For tests.
    /// @param channel The channel.
    /// @return The button.
    [[nodiscard]] QToolButton& channel(int channel) const
    {
        return *m_channels.at(static_cast<std::size_t>(channel));
    }

    /// @brief The mip drop-down: for tests.
    /// @return The drop-down.
    [[nodiscard]] QComboBox& mips() const
    {
        return *m_mips;
    }

protected:
    /// @brief Ctrl + wheel zooms; drags pan the picture.
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /// @brief Reads the info and settings and shows the picture.
    void load();
    /// @brief Shows the current mip with the chosen channels, fetching the mip's picture only if it isn't kept.
    void showPicture();
    /// @brief The current mip's picture, every channel: from `mipPicture`, or `texture.image` without it.
    [[nodiscard]] Result<QImage> fetchMip(int mip);
    /// @brief Shows m_picture at the zoom.
    void showZoomed();
    /// @brief Runs texture.setSettings with the controls' values.
    void applySettings();

    EditorCommandRegistry& m_commands;
    QString m_texture;
    std::function<std::uint64_t()> m_revision;
    std::function<Result<QImage>(int mip)> m_mipPicture;
    Log::Logger& m_log;
    QImage m_mip;        ///< The kept mip's picture, every channel (null: none kept).
    int m_mipShown = -1; ///< Which mip m_mip is; -1 after a load(), so the next showPicture() fetches.
    std::uint64_t m_shownRevision = ~std::uint64_t{0}; ///< The revision last shown.
    bool m_updating = false;                           ///< Set while the controls change from code, not the user.
    double m_zoom = 1.0;                               ///< setZoom().
    QImage m_picture;                                  ///< picture().
    std::array<QToolButton*, 4> m_channels{};          ///< R, G, B, A; owned by Qt.
    QComboBox* m_mips = nullptr;                       ///< Owned by Qt.
    QLabel* m_zoomLabel = nullptr;                     ///< Owned by Qt.
    QScrollArea* m_scroll = nullptr;                   ///< Owned by Qt.
    QLabel* m_image = nullptr;                         ///< Owned by Qt.
    QLabel* m_info = nullptr;                          ///< Owned by Qt.
    QComboBox* m_kind = nullptr;                       ///< Owned by Qt.
    QCheckBox* m_compress = nullptr;                   ///< Owned by Qt.
    QCheckBox* m_mipmaps = nullptr;                    ///< Owned by Qt.
    QPoint m_dragFrom;                                 ///< Where a pan drag was last.
    bool m_dragging = false;                           ///< Whether a pan drag is going on.
};
} // namespace Meow2::Editor
