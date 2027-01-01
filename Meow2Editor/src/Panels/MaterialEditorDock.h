#pragma once

/// @file
/// @brief MaterialEditorDock: one material asset's editor, as Unreal's material instance editor: a preview sphere and
///        a row per value, which an instance overrides or inherits from its parent.

#include "Commands/EditorCommandRegistry.h"

#include <Meow2/Assets/Material/MaterialFile.h>
#include <Meow2/Core/Log/Logger.h>

#include <array>
#include <cstdint>
#include <functional>
#include <QDockWidget>
#include <QImage>
#include <QJsonObject>
#include <QString>
#include <unordered_map>

class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QWidget;

namespace Meow2::Editor
{
/// @brief A dock editing one material (`material.get`, `material.set`, `material.inherit`): everything through
///        commands, so every edit is saved at once, can be undone, and shows in the viewports straight away.
///
/// - **Preview:** a sphere with the material (renderMaterialPreview()), redrawn on every change.
/// - **Values:** a row per value: colours (a swatch that opens a colour picker; emissive has a brightness, as light can
///   be brighter than white), numbers, textures (a drop-down of the project's textures), alpha mode, double-sided.
/// - **Instances:** each row has an Override box. Off, the value comes from the parent (shown greyed); ticking it keeps
///   the current value as the instance's own, unticking takes the parent's again.
///
/// The dock shows the material again when `revision` changes (an undo, an agent's edit).
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every widget.
class MaterialEditorDock final : public QDockWidget
{
public:
    /// @brief An editor for one material.
    /// @param commands Runs the material and texture commands.
    /// @param material The material's asset ID.
    /// @param revision Counts edits to assets (AssetCommands::revision()); a change shows the material again. Unset:
    ///                 only the dock's own edits refresh it.
    /// @param log      Receives commands that fail.
    /// @param parent   Qt owner, usually the main window.
    MaterialEditorDock(EditorCommandRegistry& commands, QString material, std::function<std::uint64_t()> revision,
                       Log::Logger& log, QWidget* parent = nullptr);

    MaterialEditorDock(const MaterialEditorDock&) = delete;            ///< A widget.
    MaterialEditorDock& operator=(const MaterialEditorDock&) = delete; ///< A widget.

    /// @brief The material shown.
    /// @return Its asset ID.
    [[nodiscard]] const QString& material() const
    {
        return m_material;
    }

    /// @brief Shows the material again if an asset changed since the last refresh (called every frame while visible).
    void refresh();

    /// @brief The preview as last drawn: for tests.
    /// @return The picture.
    [[nodiscard]] const QImage& preview() const
    {
        return m_preview;
    }

    /// @brief The editor widget of a value (a QDoubleSpinBox, QComboBox, QCheckBox or QPushButton): for tests.
    /// @param param The value.
    /// @return The widget.
    [[nodiscard]] QWidget& editorOf(Assets::MaterialParam param) const
    {
        return *m_rows.at(static_cast<std::size_t>(param)).editor;
    }

    /// @brief The Override box of a value (hidden for a material that isn't an instance): for tests.
    /// @param param The value.
    /// @return The box.
    [[nodiscard]] QCheckBox& overrideOf(Assets::MaterialParam param) const
    {
        return *m_rows.at(static_cast<std::size_t>(param)).overrideBox;
    }

    /// @brief Sets a value through `material.set`, as editing its widget does.
    /// @param param The value.
    /// @param value Its JSON form (MaterialValue's: numbers, [r, g, b, a], IDs, names).
    void setValue(Assets::MaterialParam param, const QJsonValue& value);

private:
    /// @brief One value's row.
    struct Row
    {
        QCheckBox* overrideBox = nullptr; ///< Override box; owned by Qt.
        QLabel* label = nullptr;          ///< The value's name; owned by Qt.
        QWidget* editor = nullptr;        ///< The editor widget; owned by Qt.
        QWidget* extra = nullptr;         ///< Emissive's brightness; owned by Qt; null for the rest.
    };

    /// @brief Reads the material and shows it.
    void load();
    /// @brief Fills the texture drop-downs with the project's textures.
    void fillTextureLists();
    /// @brief Redraws the preview from the shown values.
    void drawPreview();
    /// @brief drawPreview() with the textures already read: quick enough for every move of a drag.
    void renderPreview();
    /// @brief Lets a value's number be dragged by its box or its name. The preview follows; the material's file is
    ///        written once, at the release, so a drag doesn't write it at every move.
    /// @param param The value.
    /// @param box   Its number box.
    /// @param step  Value per pixel.
    /// @param show  Puts the box's number into m_values, for the preview.
    /// @param save  Saves the box's number.
    void scrubValue(Assets::MaterialParam param, QDoubleSpinBox& box, double step, std::function<void()> show,
                    std::function<void()> save);
    /// @brief Runs material.inherit for a value.
    void inherit(Assets::MaterialParam param);
    /// @brief The picture of a texture for the preview (cached).
    const QImage* textureImage(AssetId texture);

    EditorCommandRegistry& m_commands;
    QString m_material;
    std::function<std::uint64_t()> m_revision;
    Log::Logger& m_log;
    std::uint64_t m_shownRevision = ~std::uint64_t{0}; ///< The revision last shown.
    bool m_scrubbing = false;                          ///< A number is pressed or dragged: refresh() waits.
    bool m_picking = false;  ///< The colour picker is open: refresh() waits, so nothing is made again under it.
    bool m_updating = false; ///< Set while the widgets change from code, not the user.
    Assets::MaterialParameters m_values;            ///< As drawn: the resolved values.
    QJsonObject m_shown;                            ///< The last material.get answer.
    QImage m_preview;                               ///< preview().
    std::unordered_map<AssetId, QImage> m_textures; ///< textureImage().
    std::array<Row, static_cast<std::size_t>(Assets::MaterialParam::Count)> m_rows{}; ///< By MaterialParam.
    QLabel* m_previewLabel = nullptr;                                                 ///< Owned by Qt.
    QLabel* m_parentLabel = nullptr;                                                  ///< Owned by Qt.
};
} // namespace Meow2::Editor
