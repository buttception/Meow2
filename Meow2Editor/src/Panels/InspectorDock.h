#pragma once

/// @file
/// @brief InspectorDock: the selected entity's name and components, with an editor per field generated from the
///        component registry; every edit runs a command.

#include "Commands/EditorCommandRegistry.h"
#include "Editing/SceneEditor.h"
#include "Viewports/GameTypes.h"

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Math/Types.h>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <QDockWidget>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QStringView>
#include <utility>
#include <vector>

class QFormLayout;
class QLabel;
class QVBoxLayout;
class QWidget;

namespace Meow2::Editor
{
/// @brief A dock showing the selected entity: its name, then each component as a group of field editors made from
///        `component.list` (types) and `entity.get` (values).
///
/// | Field type | Editor |
/// |---|---|
/// | bool | check box |
/// | int, float | spin box |
/// | vec3 | a row of 3 spin boxes |
/// | color | a swatch that opens the colour picker, and 4 spin boxes |
/// | quat | Euler angles in degrees (X pitch, Y yaw, Z roll) |
/// | enum | drop-down |
/// | string, asset, entity | text |
///
/// A finished edit (Enter, or leaving the box) runs `component.setField`; the name runs `entity.rename`; each group's
/// Remove button `component.remove`; the Add component drop-down `component.add`. Nothing is changed directly
/// (techstack §20).
///
/// **Rotations** are stored as quaternions and shown as Euler angles. Several angle sets give the same rotation, so
/// angles computed back from the quaternion could jump (90, 0, 0 shown as 90, 0, -0.0001 or 180, …). The angles the
/// user typed are kept per entity and field while they still describe the stored rotation, so the inspector shows
/// what was typed (techstack §10).
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every widget.
/// @par Lifetime
/// The registry, the scene editor, the world and the log must outlive it.
class InspectorDock final : public QDockWidget
{
public:
    /// @brief An empty dock; refresh() fills it.
    /// @param commands Runs edits and reads the entity.
    /// @param editor   The selection.
    /// @param world    The scene's revision.
    /// @param log      Commands that fail.
    /// @param parent   Qt owner, usually the main window.
    InspectorDock(EditorCommandRegistry& commands, const SceneEditor& editor, const GameWorld& world, Log::Logger& log,
                  QWidget* parent = nullptr);

    /// @brief Rebuilds the editors if the selection or the scene changed.
    void refresh();

    /// @brief The entity shown.
    /// @return Its ID, or nothing (no selection, or several).
    [[nodiscard]] std::optional<EntityId> shown() const
    {
        return m_shown;
    }

protected:
    /// @brief Opens the Add component list on a click into its empty search field.
    /// @param watched The object the event is for.
    /// @param event   The event.
    /// @return Whether it was handled (never: the field still gets the click).
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /// @brief Runs a command; a failure is logged.
    bool run(const QString& command, const QJsonObject& parameters);
    /// @brief Runs `component.setField` for the shown entity.
    /// @param component The component's name.
    /// @param field     The field's name.
    /// @param value     The new value.
    /// @param from      What undo restores (a drag's start); undefined for the value before.
    /// @param preview   Apply without an undo step (during a drag).
    void setField(const QString& component, const QString& field, const QJsonValue& value,
                  const QJsonValue& from = QJsonValue{QJsonValue::Undefined}, bool preview = false);
    /// @brief One field's row: what it shows and what that depends on, so refresh() replaces it only when needed.
    struct FieldRow
    {
        QString component;       ///< The component's name.
        QJsonObject description; ///< The field, as `component.list` describes it.
        QJsonValue value;        ///< The value shown.
        QStringList sources;     ///< sourcesOf() then.
        QFormLayout* form;       ///< The layout the editor is in.
        QWidget* editor;         ///< The editor.
    };

    /// @brief Makes the editors (the shown entity is set) and puts them on screen.
    void build();
    /// @brief build()'s part that fills m_content.
    void buildContent();
    /// @brief Replaces the editors of the fields that changed, leaving the others, the focus and the scrolling alone.
    /// @return False if more than values changed (components came or went, the name): build() is needed.
    [[nodiscard]] bool updateFields();
    /// @brief The bar of an entity that's part of a prefab's copy: the prefab's name, Open, Apply and Revert.
    /// @param id The entity's ID.
    void addPrefabBar(const QString& id);
    /// @brief Shows which fields and components of a copy differ from its prefab: bold names, with Revert in their
    ///        right-click menu.
    void showPrefabDifferences();
    /// @brief Names to pick from, each with the ID behind it as text. Names are unique.
    using Choices = std::vector<std::pair<QString, QString>>;
    /// @brief The scene's entities by name. Ones that share a name have their parent's before it, or a number.
    /// @return Sorted by name.
    [[nodiscard]] Choices entityChoices() const;
    /// @brief The assets of a kind.
    /// @param kind As FieldDesc::assetKind names it; "" and "mesh": the meshes the scene has loaded.
    /// @return Files by their path in the project; meshes and animations by their model's name and their own.
    [[nodiscard]] Choices assetChoices(QStringView kind) const;
    /// @brief What a script property holding an ID could hold instead: assets of the same kind, or entities.
    /// @param id The ID, as text.
    /// @return Every asset when the ID's own is gone.
    [[nodiscard]] Choices choicesLike(const QString& id) const;
    /// @brief What a field's editor shows besides its value: the names a drop-down offers, a script's properties.
    /// @param component   The component's name.
    /// @param description The field, as `component.list` describes it.
    /// @return Equal lists mean the editor would offer the same.
    [[nodiscard]] QStringList sourcesOf(const QString& component, const QJsonObject& description) const;
    /// @brief The editor for one field.
    /// @param component The component's name.
    /// @param field     The field, as `component.list` describes it.
    /// @param value     Its value.
    /// @param parent    The editor's parent.
    /// @param nameLabel The label with the field's name: numbers are changed by dragging it (NumberScrub).
    /// @return The editor.
    [[nodiscard]] QWidget* fieldEditor(const QString& component, const QJsonObject& field, const QJsonValue& value,
                                       QWidget* parent, QLabel& nameLabel);
    /// @brief A list of assets (a Script's scripts, AnimationBlend's animations): a drop-down per entry, which also
    ///        removes it, and one that adds. A mesh's materials aren't one: their rows are the mesh's slots.
    /// @param component  The component's name.
    /// @param field      The list, as `component.list` describes it.
    /// @param current    The assets' IDs now.
    /// @param objectName The editor's object name (its rows are `objectName.<index>`).
    /// @param parent     Owns the editor.
    [[nodiscard]] QWidget* assetList(const QString& component, const QJsonObject& field, const QJsonArray& current,
                                     const QString& objectName, QWidget* parent);
    /// @brief The Script component's `properties`: each listed script's properties (script.describe) with their
    ///        defaults; an edited one becomes a `name=value` entry (shown bold, with a reset button).
    /// @param entries    The field's entries now.
    /// @param objectName The editor's object name (tests find its rows by `objectName.<property>`).
    /// @param parent     Owns the editor.
    [[nodiscard]] QWidget* scriptProperties(const QJsonArray& entries, const QString& objectName, QWidget* parent);
    /// @brief The ComputeEffect component's `values`: the program's values (compute.info) with their defaults; an
    ///        edited one becomes a `name=numbers` entry (shown bold, with a reset button).
    /// @param entries    The field's entries now.
    /// @param objectName The editor's object name (tests find its rows by `objectName.<value>`).
    /// @param parent     Owns the editor.
    [[nodiscard]] QWidget* computeValues(const QJsonArray& entries, const QString& objectName, QWidget* parent);

    EditorCommandRegistry& m_commands;
    const SceneEditor& m_editor;
    const GameWorld& m_world;
    Log::Logger& m_log;
    QWidget* m_content = nullptr;                      ///< Rebuilt by build(); owned by the scroll area.
    QVBoxLayout* m_layout = nullptr;                   ///< m_content's layout.
    std::optional<EntityId> m_shown;                   ///< The entity the editors are for.
    std::uint64_t m_shownRevision = ~std::uint64_t{0}; ///< The world revision they show.
    bool m_built = false;                              ///< build() ran at least once.
    bool m_scrubbing =
        false; ///< A number is pressed or dragged: refresh() waits, so the box isn't rebuilt under the mouse.
    bool m_picking = false; ///< The colour picker is open: refresh() waits, so nothing is made again under it.
    /// @brief Euler angles (degrees) the user typed, by "<entity> <component>.<field>", kept while they still give
    ///        the stored rotation.
    std::map<QString, Math::Vec3> m_typedAngles;
    std::vector<FieldRow> m_rows;        ///< The fields shown.
    std::map<QString, QLabel*> m_titles; ///< The component cards' titles, by component.
    QJsonObject m_outline;               ///< What the shown entity has besides field values (outlineOf()).
    QSet<QString> m_edited; ///< Fields ("<component>.<field>") edited here since the last refresh: shown again
                            ///< even if the value is the old one, as a refused or rounded entry would stay.
    QSet<QString> m_folded; ///< Component types folded shut, kept across rebuilds.
};
} // namespace Meow2::Editor
