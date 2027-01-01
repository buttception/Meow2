/// @file
/// @brief InspectorDock (InspectorDock.h).

#include "Panels/InspectorDock.h"

#include "Panels/AnchorPresetButton.h"
#include "Panels/ColorPicker.h"
#include "Panels/FieldWidgets.h"
#include "Panels/FittingScrollArea.h"
#include "Panels/NumberScrub.h"

#include <Meow2/Ai/BehaviorTree.h>
#include <Meow2/Assets/Font/Font.h>
#include <Meow2/Assets/Material/MaterialFile.h>
#include <Meow2/Assets/PrefabLibrary.h>
#include <Meow2/Assets/Shader/ComputeProgram.h>
#include <Meow2/Assets/Sound/SoundGroup.h>
#include <Meow2/Assets/Sound/SoundSettings.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Effects/ComputeScene.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Navigation/NavMesh.h>
#include <Meow2/Physics/CollisionLayers.h>
#include <Meow2/Scene/TransformHierarchy.h>
#include <Meow2/Scripting/ScriptComponents.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <set>
#include <vector>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief A drop-down of the project's collision layers by name, asked for anew each time it opens, since layers are
///        added while the Inspector stays as it is. The item data is the name as the field holds it ("" for "Default").
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class LayerBox final : public QComboBox
{
public:
    /// @brief The box, showing the field's layer.
    LayerBox(EditorCommandRegistry& commands, QString held, QWidget* parent)
        : QComboBox(parent)
        , m_commands(commands)
        , m_held(std::move(held))
    {
        fill();
    }

    /// @brief Lists the layers there are now.
    void showPopup() override
    {
        fill();
        QComboBox::showPopup();
    }

private:
    void fill()
    {
        const QSignalBlocker blocker{this};
        clear();
        const Result<QJsonValue> answer = m_commands.execute(u"physics.layers"_s, {});
        const QJsonArray layers = answer ? answer->toObject().value(u"layers").toArray() : QJsonArray{};
        const QString standard = QString::fromUtf8(Physics::c_defaultLayer);
        for (const QJsonValue& layer : layers)
        {
            const QString name = layer.toObject().value(u"name").toString();
            addItem(name, name == standard ? QString{} : name);
        }
        int index = findData(m_held == standard ? QString{} : m_held);
        if (index < 0)
        {
            addItem(u"%1 (missing)"_s.arg(m_held), m_held); // removed from the project: still said, not hidden
            index = count() - 1;
        }
        setCurrentIndex(index);
    }

    EditorCommandRegistry& m_commands;
    QString m_held; ///< What the field holds.
};

/// @brief The kind of asset a source file is, as FieldDesc::assetKind names them ("texture", "sound", ...); "" for
///        others (models are listed by their meshes). Sound groups are sounds too: they play wherever a sound does.
QString assetKindOf(const std::string& path)
{
    std::string extension = std::filesystem::path{path}.extension().string();
    std::ranges::transform(extension, extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (Assets::isSoundExtension(extension) || extension == Assets::c_soundGroupExtension)
    {
        return u"sound"_s;
    }
    if (extension == ".png" || extension == ".jpg" || extension == ".jpeg")
    {
        return u"texture"_s;
    }
    if (extension == ".lua" || extension == ".cs")
    {
        return u"script"_s;
    }
    if (extension == Assets::c_computeExtension)
    {
        return u"compute"_s;
    }
    if (extension == Ai::c_behaviorTreeExtension)
    {
        return u"behaviorTree"_s;
    }
    if (extension == Navigation::c_navMeshExtension)
    {
        return u"navigation"_s;
    }
    if (extension == Assets::c_materialExtension)
    {
        return u"material"_s;
    }
    if (Assets::isFontExtension(extension))
    {
        return u"font"_s;
    }
    if (extension == Assets::c_prefabExtension)
    {
        return u"prefab"_s;
    }
    return {};
}

/// @brief One group of the assets a script's property can hold, for the menu that picks one.
struct AssetGroup
{
    QStringView kind;  ///< As assetKindOf() names it, or "mesh" or "animation".
    QStringView title; ///< The menu's.
};

constexpr std::array c_assetGroups{AssetGroup{u"prefab", u"Prefabs"},
                                   AssetGroup{u"sound", u"Sounds"},
                                   AssetGroup{u"material", u"Materials"},
                                   AssetGroup{u"texture", u"Textures"},
                                   AssetGroup{u"mesh", u"Meshes"},
                                   AssetGroup{u"animation", u"Animations"},
                                   AssetGroup{u"behaviorTree", u"Behaviours"},
                                   AssetGroup{u"navigation", u"Nav meshes"},
                                   AssetGroup{u"font", u"Fonts"}};

/// @brief The ID a script property's text holds.
/// @param text The text.
/// @return The ID, or `std::nullopt` for any other text.
std::optional<Uuid> idIn(const QString& text)
{
    const Result<Uuid> id = Uuid::parse(text.trimmed().toStdString());
    return id && id->isValid() ? std::optional{*id} : std::nullopt;
}

/// @brief Tells choices with the same name apart by a number, in the order they come: "Crate (1)", "Crate (2)".
/// @param choices The choices; names used once stay as they are.
void numberRepeats(std::vector<std::pair<QString, QString>>& choices)
{
    std::map<QString, int> total;
    for (const auto& choice : choices)
    {
        ++total[choice.first];
    }
    std::map<QString, int> seen;
    for (auto& choice : choices)
    {
        const QString name = choice.first;
        if (total[name] > 1)
        {
            choice.first = u"%1 (%2)"_s.arg(name).arg(++seen[name]);
        }
    }
}

/// @brief Fills a drop-down with names, the ID behind each as its data, and selects the current one.
/// @param box     The drop-down.
/// @param none    The first row's text: nothing picked.
/// @param choices Names and IDs.
/// @param current The ID now; "" for none.
/// @param what    What it names ("mesh"), for one that's gone: "(missing mesh)", with its ID in the tooltip.
void fillChoices(QComboBox& box, const QString& none, const std::vector<std::pair<QString, QString>>& choices,
                 const QString& current, const QString& what)
{
    box.addItem(none, QString{});
    for (const auto& [name, id] : choices)
    {
        box.addItem(name, id);
    }
    int index = box.findData(current);
    if (index < 0)
    {
        // Kept as a row of its own, so looking at it or picking another field doesn't lose the ID.
        box.addItem(u"(missing %1)"_s.arg(what), current);
        index = box.count() - 1;
    }
    box.setCurrentIndex(index);
    box.setToolTip(current.isEmpty() ? u"None"_s : u"%1\nID: %2"_s.arg(box.currentText(), current));
}

/// @brief What an entity has besides its field values: its name, components, unknown ones, and the anchors (their
///        preset button is drawn from them). A change here needs the whole panel again.
QJsonObject outlineOf(const QJsonObject& entity)
{
    QJsonArray components;
    QJsonArray anchors;
    for (const QJsonValue& entry : entity.value(u"components").toArray())
    {
        const QString name = entry.toObject().value(u"name").toString();
        components.append(name);
        if (name == u"UiRect"_s)
        {
            const QJsonObject fields = entry.toObject().value(u"fields").toObject();
            anchors = {fields.value(u"anchorMinX"), fields.value(u"anchorMinY"), fields.value(u"anchorMaxX"),
                       fields.value(u"anchorMaxY")};
        }
    }
    return {{u"name"_s, entity.value(u"name")},
            {u"prefab"_s, entity.value(u"prefab")},
            {u"components"_s, components},
            {u"unknown"_s, entity.value(u"unknown")},
            {u"anchors"_s, anchors}};
}

/// @brief Whether two rotations are the same (q and −q are).
bool sameRotation(const Math::Quat& a, const Math::Quat& b)
{
    return std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) > 0.99999F;
}
} // namespace

InspectorDock::InspectorDock(EditorCommandRegistry& commands, const SceneEditor& editor, const GameWorld& world,
                             Log::Logger& log, QWidget* parent)
    : QDockWidget(u"Inspector"_s, parent)
    , m_commands(commands)
    , m_editor(editor)
    , m_world(world)
    , m_log(log)
{
    setObjectName(u"InspectorDock"_s);          // QMainWindow::saveState() keys docks by object name
    auto* scroll = new FittingScrollArea(this); // never narrower than its fields
    scroll->setObjectName(u"InspectorScroll"_s);
    setWidget(scroll);
    // Components as cards: a dark frame each, a header bar with the theme's red at its left edge.
    setStyleSheet(
        u"QFrame[componentCard=\"true\"] { border: 1px solid #2A2A30; border-radius: 4px; background: #08080A; }"
        u"QWidget[componentHeader=\"true\"] { background: #17171B; border-left: 3px solid #E01E2D; }"_s);
}

bool InspectorDock::run(const QString& command, const QJsonObject& parameters)
{
    const Result<QJsonValue> ran = m_commands.execute(command, parameters);
    if (!ran)
    {
        MEOW2_LOG_WARN(m_log, "{}: {}", command.toStdString(), ran.error());
    }
    return ran.has_value();
}

void InspectorDock::setField(const QString& component, const QString& field, const QJsonValue& value,
                             const QJsonValue& from, bool preview)
{
    if (m_shown)
    {
        m_edited.insert(component + u'.' + field);
        QJsonObject parameters{{u"id"_s, QString::fromStdString(m_shown->uuid().toString())},
                               {u"component"_s, component},
                               {u"field"_s, field},
                               {u"value"_s, value}};
        if (!from.isUndefined())
        {
            parameters.insert(u"from", from);
        }
        if (preview)
        {
            parameters.insert(u"preview", true);
        }
        run(u"component.setField"_s, parameters);
    }
}

void InspectorDock::refresh()
{
    if (m_picking)
    {
        return; // the colour picker is open over a field
    }
    if (m_scrubbing)
    {
        if ((QApplication::mouseButtons() & Qt::LeftButton) != 0)
        {
            return; // a number is being dragged: the editors stay until the release (its commit rebuilds them)
        }
        // The button is up but the drag never ended here (its release went elsewhere): don't stay frozen.
        m_scrubbing = false;
    }
    const std::vector<EntityId> selection = m_editor.selection();
    const std::optional<EntityId> target = selection.size() == 1 ? std::optional{selection.front()} : std::nullopt;
    if (m_built && target == m_shown && m_world.revision() == m_shownRevision)
    {
        return;
    }
    const bool sameEntity = m_built && target == m_shown;
    m_shown = target;
    m_shownRevision = m_world.revision();
    m_built = true;
    if (!sameEntity || !updateFields())
    {
        auto* bar = static_cast<FittingScrollArea*>(widget())->verticalScrollBar();
        const int scrolled = sameEntity ? bar->value() : 0;
        build();
        bar->setValue(scrolled);
    }
    m_edited.clear();
}

bool InspectorDock::updateFields()
{
    if (!m_shown)
    {
        return true; // still nothing selected
    }
    const Result<QJsonValue> entity =
        m_commands.execute(u"entity.get", {{u"id"_s, QString::fromStdString(m_shown->uuid().toString())}});
    if (!entity || outlineOf(entity->toObject()) != m_outline)
    {
        return false;
    }
    std::map<QString, QJsonObject> values;
    for (const QJsonValue& component : entity->toObject().value(u"components").toArray())
    {
        values[component.toObject().value(u"name").toString()] = component.toObject().value(u"fields").toObject();
    }
    for (FieldRow& row : m_rows)
    {
        const QString fieldName = row.description.value(u"name").toString();
        const QJsonValue value = values[row.component].value(fieldName);
        QStringList sources = sourcesOf(row.component, row.description);
        if (value == row.value && sources == row.sources && !m_edited.contains(row.component + u'.' + fieldName))
        {
            continue;
        }
        QWidget* old = row.editor;
        QWidget* focused = QApplication::focusWidget();
        const QString focusedName =
            focused != nullptr && (focused == old || old->isAncestorOf(focused)) ? focused->objectName() : QString{};
        auto* label = qobject_cast<QLabel*>(row.form->labelForField(old));
        QWidget* editor = fieldEditor(row.component, row.description, value, old->parentWidget(), *label);
        // In the old one's place for Tab too: a new widget is otherwise last in the window.
        QWidget* previous = old;
        QList<QWidget*> stops = editor->findChildren<QWidget*>();
        stops.push_front(editor);
        for (QWidget* stop : stops)
        {
            if (stop->focusPolicy() != Qt::NoFocus && stop->focusProxy() == nullptr)
            {
                QWidget::setTabOrder(previous, stop);
                previous = stop;
            }
        }
        // Going away takes the focus, which would send a half-typed text as an edit.
        old->blockSignals(true);
        for (QWidget* child : old->findChildren<QWidget*>())
        {
            child->blockSignals(true);
        }
        delete row.form->replaceWidget(old, editor);
        delete old;
        label->setBuddy(editor);
        editor->show();
        if (!focusedName.isEmpty())
        {
            if (QWidget* next = editor->objectName() == focusedName ? editor : editor->findChild<QWidget*>(focusedName))
            {
                next->setFocus(Qt::TabFocusReason); // selects the number, as arriving with Tab did
            }
        }
        row.value = value;
        row.sources = std::move(sources);
        row.editor = editor;
    }
    showPrefabDifferences();
    return true;
}

void InspectorDock::addPrefabBar(const QString& id)
{
    const Result<QJsonValue> info = m_commands.execute(u"prefab.info", {{u"id"_s, id}});
    if (!info)
    {
        return;
    }
    const QString path = info->toObject().value(u"path").toString();
    auto* bar = new QWidget(m_content);
    bar->setObjectName(u"PrefabBar"_s);
    auto* layout = new QHBoxLayout(bar);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    const QString name = path.isEmpty() ? u"Missing prefab"_s : u"Prefab: "_s + path.section(u'/', -1);
    auto* label = new QLabel(name, bar);
    label->setStyleSheet(u"color: #7FB4E6;"_s); // as in the Hierarchy
    label->setToolTip(path);
    layout->addWidget(label, 1);
    const auto button = [&](const QString& text, const QString& tip, std::function<void()> action)
    {
        auto* made = new QPushButton(text, bar);
        made->setObjectName(u"Prefab."_s + text);
        made->setToolTip(tip);
        made->setEnabled(!path.isEmpty());
        connect(made, &QPushButton::clicked, this, std::move(action));
        layout->addWidget(made);
    };
    button(u"Apply"_s, u"Put everything this copy changed into the prefab; its other copies follow."_s,
           [this, id] { run(u"prefab.apply"_s, {{u"id"_s, id}}); });
    const QString root = info->toObject().value(u"root").toString();
    button(u"Revert"_s, u"Take everything this copy changed back to the prefab (where it stands and its name stay)."_s,
           [this, root] { run(u"prefab.revert"_s, {{u"id"_s, root}}); });
    m_layout->addWidget(bar);
}

void InspectorDock::showPrefabDifferences()
{
    if (!m_shown || m_outline.value(u"prefab").toString().isEmpty())
    {
        return;
    }
    const Result<QJsonValue> info =
        m_commands.execute(u"prefab.info", {{u"id"_s, QString::fromStdString(m_shown->uuid().toString())}});
    if (!info)
    {
        return;
    }
    QSet<QString> changed; // "<component>.<field>", or "<component>." for one the prefab doesn't have
    for (const QJsonValue& difference : info->toObject().value(u"differences").toArray())
    {
        changed.insert(difference.toObject().value(u"component").toString() + u'.' +
                       difference.toObject().value(u"field").toString());
    }
    const auto show = [this](QLabel& label, bool differs, const QString& component, const QString& field)
    {
        // Set only on a change: a style sheet is parsed again each time.
        const QString style =
            differs ? u"font-weight: 700; color: #7FB4E6;"_s : (field.isEmpty() ? u"font-weight: 600;"_s : QString{});
        if (label.styleSheet() != style)
        {
            label.setStyleSheet(style);
        }
        if (label.actions().isEmpty())
        {
            auto* revert = new QAction(u"Revert to prefab"_s, &label);
            connect(revert, &QAction::triggered, this,
                    [this, component, field]
                    {
                        if (!m_shown)
                        {
                            return;
                        }
                        QJsonObject parameters{{u"id"_s, QString::fromStdString(m_shown->uuid().toString())},
                                               {u"component"_s, component}};
                        if (!field.isEmpty())
                        {
                            parameters.insert(u"field", field);
                        }
                        run(u"prefab.revert"_s, parameters);
                    });
            label.addAction(revert);
            label.setContextMenuPolicy(Qt::ActionsContextMenu);
        }
        label.actions().front()->setEnabled(differs);
    };
    for (const FieldRow& row : m_rows)
    {
        const QString field = row.description.value(u"name").toString();
        if (auto* label = qobject_cast<QLabel*>(row.form->labelForField(row.editor)))
        {
            show(*label, changed.contains(row.component + u'.' + field), row.component, field);
        }
    }
    for (const auto& [component, title] : m_titles)
    {
        show(*title, changed.contains(component + u'.'), component, QString{});
    }
}

InspectorDock::Choices InspectorDock::entityChoices() const
{
    const auto& registry = m_world.scene().registry();
    const auto nameOf = [&registry](entt::entity entity)
    {
        const auto* named = registry.try_get<Scene::NameComponent>(entity);
        return named != nullptr && !named->name.empty() ? QString::fromStdString(named->name) : u"(unnamed)"_s;
    };
    std::map<QString, int> total;
    const auto& entities = *registry.storage<Scene::IdComponent>();
    for (const auto [entity, idComponent] : entities.each())
    {
        ++total[nameOf(entity)];
    }
    Choices choices;
    for (const auto [entity, idComponent] : entities.each())
    {
        QString name = nameOf(entity);
        const auto* parent = total[name] > 1 ? registry.try_get<Scene::Parent>(entity) : nullptr;
        if (parent != nullptr && registry.valid(parent->entity))
        {
            name = nameOf(parent->entity) + u" / "_s + name; // the parent says which one, where it can
        }
        choices.emplace_back(name, QString::fromStdString(idComponent.id.uuid().toString()));
    }
    std::ranges::sort(choices); // the same name: by ID, which is by age, so numbers follow the order they were made
    numberRepeats(choices);
    return choices;
}

InspectorDock::Choices InspectorDock::assetChoices(QStringView kind) const
{
    Choices choices;
    if (kind.isEmpty() || kind == u"mesh" || kind == u"animation")
    {
        for (const auto& [id, name] : kind == u"animation" ? m_world.animationNames() : m_world.meshNames())
        {
            choices.emplace_back(QString::fromStdString(name), QString::fromStdString(id.uuid().toString()));
        }
    }
    else
    {
        // The project's files of that kind, named by their path.
        for (const Assets::AssetRecord& record : m_world.assets().records())
        {
            if (assetKindOf(record.sourcePath) == kind)
            {
                const std::string& path = record.sourcePath;
                choices.emplace_back(QString::fromStdString(path.substr(path.find('/') + 1)), // the mount goes
                                     QString::fromStdString(record.id.uuid().toString()));
            }
        }
        std::ranges::sort(choices); // records come in no order
    }
    numberRepeats(choices);
    return choices;
}

InspectorDock::Choices InspectorDock::choicesLike(const QString& id) const
{
    const std::optional<Uuid> uuid = idIn(id);
    if (uuid && uuid->kind() == IdKind::Entity)
    {
        return entityChoices();
    }
    Choices all;
    for (const AssetGroup& group : c_assetGroups)
    {
        Choices choices = assetChoices(group.kind);
        if (std::ranges::any_of(choices, [&id](const auto& choice) { return choice.second == id; }))
        {
            return choices;
        }
        std::ranges::move(choices, std::back_inserter(all));
    }
    return all; // its file has gone, and with it what kind it was
}

QStringList InspectorDock::sourcesOf(const QString& component, const QJsonObject& description) const
{
    const QString type = description.value(u"type").toString();
    const QString kind = description.value(u"assetKind").toString();
    QStringList sources;
    const auto addChoices = [&sources](const Choices& choices)
    {
        for (const auto& [name, id] : choices)
        {
            sources << id << name;
        }
    };
    if (type == u"entity"_s)
    {
        addChoices(entityChoices());
    }
    else if (type == u"asset"_s || (type == u"assetList"_s && component != u"MeshRenderer"_s))
    {
        addChoices(assetChoices(kind));
    }
    else if (type == u"assetList"_s)
    {
        if (const Result<QJsonValue> materials = m_commands.execute(u"material.list"))
        {
            sources << QString::fromUtf8(QJsonDocument{materials->toObject()}.toJson());
        }
    }
    const std::optional<entt::entity> entity = m_shown ? m_world.scene().find(*m_shown) : std::nullopt;
    if (type == u"assetList"_s && component == u"MeshRenderer"_s && entity)
    {
        // Its rows are the mesh's slots.
        if (const auto* renderer = m_world.scene().registry().try_get<Renderer::MeshRenderer>(*entity))
        {
            for (const GameWorld::MaterialSlot& slot : m_world.materialSlots(renderer->mesh))
            {
                sources << QString::number(slot.slot) << QString::fromStdString(slot.name);
            }
        }
    }
    if (component == u"ComputeEffect"_s && description.value(u"name").toString() == u"values"_s && entity)
    {
        // Its rows are the program's values, and what's wrong with it.
        if (const auto* effect = m_world.scene().registry().try_get<Effects::ComputeEffect>(*entity);
            effect != nullptr && effect->program.isValid())
        {
            const QString id = QString::fromStdString(effect->program.uuid().toString());
            const Result<QJsonValue> info = m_commands.execute(u"compute.info", {{u"program"_s, id}});
            sources << id
                    << (info ? QString::fromUtf8(QJsonDocument{info->toObject()}.toJson())
                             : QString::fromStdString(info.error().message));
        }
    }
    if (component == u"Script"_s && description.value(u"name").toString() == u"properties"_s && entity)
    {
        // Its rows are the scripts' properties.
        if (const auto* script = m_world.scene().registry().try_get<Scripting::Script>(*entity))
        {
            for (const AssetId id : script->scripts)
            {
                const QString text = QString::fromStdString(id.uuid().toString());
                const Result<QJsonValue> described = m_commands.execute(u"script.describe", {{u"script"_s, text}});
                sources << text
                        << (described ? QString::fromUtf8(QJsonDocument{described->toObject()}.toJson())
                                      : QString::fromStdString(described.error().message));
                for (const QJsonValue& property :
                     described ? described->toObject().value(u"properties").toArray() : QJsonArray{})
                {
                    if (const QString held = property.toObject().value(u"default").toString(); idIn(held))
                    {
                        addChoices(choicesLike(held.trimmed()));
                    }
                }
            }
            for (const std::string& entry : script->properties)
            {
                // IDs are shown by name: a renamed file must reach them.
                if (const QString held = QString::fromStdString(entry).section(u'=', 1); idIn(held))
                {
                    addChoices(choicesLike(held.trimmed()));
                }
            }
        }
    }
    return sources;
}

void InspectorDock::build()
{
    auto* scroll = static_cast<FittingScrollArea*>(widget());
    m_content = new QWidget();
    m_layout = new QVBoxLayout(m_content);
    m_layout->setContentsMargins(6, 6, 6, 6);
    m_rows.clear();
    m_titles.clear();
    m_outline = {};
    buildContent();
    showPrefabDifferences();
    // Only now, complete: filled while it was on screen, it showed half laid out for a frame.
    scroll->setWidget(m_content); // deletes the previous editors
    scroll->contentChanged();     // the dock's minimum width follows the new fields
}

void InspectorDock::buildContent()
{
    if (!m_shown)
    {
        m_layout->addWidget(new QLabel(u"Select one entity to see its components."_s, m_content));
        m_layout->addStretch(1);
        return;
    }
    const QString id = QString::fromStdString(m_shown->uuid().toString());
    const Result<QJsonValue> entity = m_commands.execute(u"entity.get", {{u"id"_s, id}});
    const Result<QJsonValue> list = m_commands.execute(u"component.list");
    if (!entity || !list)
    {
        m_layout->addWidget(new QLabel(u"The entity can't be read."_s, m_content));
        return;
    }
    const QJsonObject info = entity->toObject();
    m_outline = outlineOf(info);

    auto* name = new QLineEdit(info.value(u"name").toString(), m_content);
    name->setObjectName(u"Name"_s);
    name->setPlaceholderText(u"Name"_s);
    connect(name, &QLineEdit::editingFinished, this,
            [this, name, id, before = info.value(u"name").toString()]() mutable
            {
                if (name->text() != before)
                {
                    before = name->text();
                    run(u"entity.rename"_s, {{u"id"_s, id}, {u"name"_s, name->text()}});
                }
            });
    m_layout->addWidget(name);
    // The ID in grey under the name: what scene files, commands and agents call the entity. Selectable, to copy.
    auto* idLabel = new QLabel(id, m_content);
    idLabel->setObjectName(u"EntityId"_s);
    idLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    idLabel->setStyleSheet(u"color: #6E6E76; font-size: 8px;"_s);
    m_layout->addWidget(idLabel);
    if (!info.value(u"prefab").toString().isEmpty())
    {
        addPrefabBar(id);
    }
    m_layout->addSpacing(6);

    // Field types by component, from the registry's descriptions.
    std::map<QString, QJsonArray> fieldsOf;
    QStringList addable;
    QStringList present;
    for (const QJsonValue& component : info.value(u"components").toArray())
    {
        present.push_back(component.toObject().value(u"name").toString());
    }
    for (const QJsonValue& component : list->toObject().value(u"components").toArray())
    {
        const QString componentName = component.toObject().value(u"name").toString();
        fieldsOf[componentName] = component.toObject().value(u"fields").toArray();
        if (!present.contains(componentName) && componentName != u"Parent"_s)
        {
            addable.push_back(componentName);
        }
    }

    // Each component a card: a header bar (a fold arrow, the name, Remove) over its fields, with space between cards,
    // so where one ends and the next begins is plain at a glance.
    for (const QJsonValue& entry : info.value(u"components").toArray())
    {
        const QJsonObject component = entry.toObject();
        const QString componentName = component.value(u"name").toString();
        auto* card = new QFrame(m_content);
        card->setObjectName(componentName);
        card->setProperty("componentCard", true);
        auto* cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(0, 0, 0, 0);
        cardLayout->setSpacing(0);

        auto* header = new QWidget(card);
        header->setProperty("componentHeader", true);
        header->setAttribute(Qt::WA_StyledBackground); // so the style sheet's header colour is drawn
        auto* headerLayout = new QHBoxLayout(header);
        // A slim bar: tool buttons are sized for toolbars, which made the header far taller than a field row.
        headerLayout->setContentsMargins(2, 0, 2, 0);
        headerLayout->setSpacing(4);
        const int headerHeight = fontMetrics().height() + 4;
        header->setFixedHeight(headerHeight);
        auto* fold = new QToolButton(header);
        fold->setFixedSize(headerHeight - 2, headerHeight - 2);
        fold->setIconSize(QSize(8, 8));
        fold->setProperty("slim", true); // no toolbar padding (EditorTheme.cpp), or the arrow has no room
        fold->setObjectName(u"Fold."_s + componentName);
        fold->setAutoRaise(true);
        fold->setCheckable(true);
        fold->setChecked(!m_folded.contains(componentName));
        fold->setArrowType(fold->isChecked() ? Qt::DownArrow : Qt::RightArrow);
        headerLayout->addWidget(fold);
        auto* title = new QLabel(componentName, header);
        title->setStyleSheet(u"font-weight: 600;"_s);
        headerLayout->addWidget(title, 1);
        m_titles[componentName] = title;
        if (componentName != u"Parent"_s)
        {
            auto* remove = new QToolButton(header);
            remove->setObjectName(u"Remove."_s + componentName);
            remove->setText(u"×"_s); // a multiplication sign as the close cross
            remove->setAutoRaise(true);
            remove->setFixedSize(headerHeight - 2, headerHeight - 2);
            remove->setProperty("slim", true);
            remove->setToolTip(u"Remove %1"_s.arg(componentName));
            connect(remove, &QToolButton::clicked, this, [this, id, componentName]
                    { run(u"component.remove"_s, {{u"id"_s, id}, {u"component"_s, componentName}}); });
            headerLayout->addWidget(remove);
        }
        cardLayout->addWidget(header);

        auto* body = new QWidget(card);
        auto* form = new QFormLayout(body);
        form->setContentsMargins(8, 4, 6, 6);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        const QJsonObject values = component.value(u"fields").toObject();
        for (const QJsonValue& field : fieldsOf[componentName])
        {
            const QJsonObject description = field.toObject();
            const QString fieldName = description.value(u"name").toString();
            auto* label = new QLabel(fieldName, body);
            QWidget* editor = fieldEditor(componentName, description, values.value(fieldName), body, *label);
            label->setBuddy(editor);
            form->addRow(label, editor);
            m_rows.push_back({.component = componentName,
                              .description = description,
                              .value = values.value(fieldName),
                              .sources = sourcesOf(componentName, description),
                              .form = form,
                              .editor = editor});
        }
        if (componentName == u"UiRect"_s && !present.contains(u"UiCanvas"_s))
        {
            // Unity's anchor presets above the numbers: a canvas has no anchors (it is the screen).
            const auto number = [&values](QStringView field)
            {
                return static_cast<float>(values.value(field).toDouble());
            };
            auto* presets = new AnchorPresetButton(
                number(u"anchorMinX"), number(u"anchorMinY"), number(u"anchorMaxX"), number(u"anchorMaxY"),
                [this, id](const QString& column, const QString& row, bool pivot, bool position)
                {
                    run(u"ui.anchorPreset"_s, {{u"id"_s, id},
                                               {u"x"_s, column},
                                               {u"y"_s, row},
                                               {u"pivot"_s, pivot},
                                               {u"position"_s, position}});
                },
                body);
            form->insertRow(0, u"Anchors"_s, presets);
        }
        body->setVisible(fold->isChecked());
        cardLayout->addWidget(body);
        // Folding is how the panel is viewed, not an edit: remembered per component type while the editor runs.
        connect(fold, &QToolButton::toggled, this,
                [this, fold, body, componentName](bool open)
                {
                    fold->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
                    body->setVisible(open);
                    if (open)
                    {
                        m_folded.remove(componentName);
                    }
                    else
                    {
                        m_folded.insert(componentName);
                    }
                });
        m_layout->addWidget(card);
        m_layout->addSpacing(6);
    }
    if (const QJsonArray unknown = info.value(u"unknown").toArray(); !unknown.isEmpty())
    {
        QStringList names;
        for (const QJsonValue& value : unknown)
        {
            names.push_back(value.toString());
        }
        auto* kept = new QLabel(u"Kept from the scene file (not known here): "_s + names.join(u", "_s), m_content);
        kept->setWordWrap(true);
        m_layout->addWidget(kept);
    }
    if (!addable.isEmpty())
    {
        // A search field rather than a list to scroll: with scripts there will be many components to add.
        auto* add = new QLineEdit(m_content);
        add->setObjectName(u"AddComponent"_s);
        add->setPlaceholderText(u"Add component… (type to search)"_s);
        add->setClearButtonEnabled(true);
        auto* completer = new QCompleter(addable, add);
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        completer->setFilterMode(Qt::MatchContains);
        completer->setCompletionMode(QCompleter::PopupCompletion);
        add->setCompleter(completer);
        const auto addNamed = [this, id, addable](const QString& typed)
        {
            const auto found = std::ranges::find_if(addable, [&typed](const QString& candidate)
                                                    { return candidate.compare(typed, Qt::CaseInsensitive) == 0; });
            if (found != addable.end())
            {
                run(u"component.add"_s, {{u"id"_s, id}, {u"component"_s, *found}});
            }
        };
        connect(completer, qOverload<const QString&>(&QCompleter::activated), this, addNamed);
        connect(add, &QLineEdit::returnPressed, this, [add, addNamed] { addNamed(add->text().trimmed()); });
        // The whole list on a click into the empty field, so there's something to pick without knowing names.
        add->installEventFilter(this);
        m_layout->addWidget(add);
    }
    m_layout->addStretch(1);
}

bool InspectorDock::eventFilter(QObject* watched, QEvent* event)
{
    auto* add = qobject_cast<QLineEdit*>(watched);
    if (add != nullptr && add->objectName() == u"AddComponent"_s && event->type() == QEvent::MouseButtonPress &&
        add->text().isEmpty() && add->completer() != nullptr)
    {
        add->completer()->setCompletionPrefix(QString{});
        add->completer()->complete();
    }
    return QDockWidget::eventFilter(watched, event);
}

QWidget* InspectorDock::fieldEditor(const QString& component, const QJsonObject& field, const QJsonValue& value,
                                    QWidget* parent, QLabel& nameLabel)
{
    const QString fieldName = field.value(u"name").toString();
    const QString type = field.value(u"type").toString();
    const QString objectName = component + u'.' + fieldName;

    if (type == u"bool"_s)
    {
        auto* box = new QCheckBox(parent);
        box->setObjectName(objectName);
        box->setChecked(value.toBool());
        connect(box, &QCheckBox::toggled, this,
                [this, component, fieldName](bool on) { setField(component, fieldName, on); });
        return box;
    }
    if (type == u"int"_s)
    {
        auto* box = new CompactBox<QSpinBox>(parent);
        box->setButtonSymbols(QAbstractSpinBox::NoButtons);
        box->setProperty("compact", true); // see numberBox()
        box->setObjectName(objectName);
        box->setRange(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
        box->setKeyboardTracking(false);
        box->setValue(value.toInt());
        // What was last sent, shared with the drag: a second editingFinished (Enter, then focus leaving), or one
        // after a drag, records nothing.
        auto last = std::make_shared<int>(value.toInt());
        connect(box, &QSpinBox::editingFinished, this,
                [this, box, component, fieldName, last]
                {
                    if (box->value() != *last)
                    {
                        *last = box->value();
                        setField(component, fieldName, box->value());
                    }
                });
        scrubBox(
            *box, c_intScrubStep,
            {.value = [box] { return QJsonValue{box->value()}; },
             .send =
                 [this, box, component, fieldName, last](const QJsonValue& now, const QJsonValue& from, bool preview)
             {
                 *last = preview ? *last : box->value();
                 setField(component, fieldName, now, from, preview);
             },
             .busy = &m_scrubbing})
            .addHandle(nameLabel);
        return box;
    }
    if (type == u"float"_s)
    {
        QDoubleSpinBox* box = numberBox(value.toDouble(), parent);
        box->setObjectName(objectName);
        auto last = std::make_shared<double>(box->value());
        connect(box, &QDoubleSpinBox::editingFinished, this,
                [this, box, component, fieldName, last]
                {
                    if (box->value() != *last)
                    {
                        *last = box->value();
                        setField(component, fieldName, box->value());
                    }
                });
        scrubBox(
            *box, c_numberScrubStep,
            {.value = [box] { return QJsonValue{box->value()}; },
             .send =
                 [this, box, component, fieldName, last](const QJsonValue& now, const QJsonValue& from, bool preview)
             {
                 *last = preview ? *last : box->value();
                 setField(component, fieldName, now, from, preview);
             },
             .busy = &m_scrubbing})
            .addHandle(nameLabel);
        return box;
    }
    if (type == u"enum"_s)
    {
        auto* box = new QComboBox(parent);
        box->setObjectName(objectName);
        for (const QJsonValue& name : field.value(u"values").toArray())
        {
            box->addItem(name.toString());
        }
        box->setCurrentText(value.toString());
        connect(box, &QComboBox::activated, this,
                [this, box, component, fieldName](int) { setField(component, fieldName, box->currentText()); });
        return box;
    }
    if (type == u"vec3"_s || type == u"color"_s || type == u"quat"_s)
    {
        auto* row = new QWidget(parent);
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        const QJsonArray numbers = value.toArray();
        std::vector<double> shown;
        QString hintKey;
        if (type == u"quat"_s)
        {
            // Euler angles in degrees; the ones the user typed while they still give the stored rotation.
            const Math::Quat rotation{
                static_cast<float>(numbers.at(0).toDouble()), static_cast<float>(numbers.at(1).toDouble()),
                static_cast<float>(numbers.at(2).toDouble()), static_cast<float>(numbers.at(3).toDouble(1.0))};
            hintKey = QString::fromStdString(m_shown->uuid().toString()) + u' ' + objectName;
            Math::Vec3 degrees{};
            const auto hint = m_typedAngles.find(hintKey);
            if (hint != m_typedAngles.end() &&
                sameRotation(Math::fromEuler({Math::toRadians(hint->second.x), Math::toRadians(hint->second.y),
                                              Math::toRadians(hint->second.z)}),
                             rotation))
            {
                degrees = hint->second;
            }
            else
            {
                const Math::Vec3 radians = Math::toEuler(rotation);
                degrees = {Math::toDegrees(radians.x), Math::toDegrees(radians.y), Math::toDegrees(radians.z)};
            }
            shown = {static_cast<double>(degrees.x), static_cast<double>(degrees.y), static_cast<double>(degrees.z)};
            row->setToolTip(u"Degrees: X pitch, Y yaw, Z roll"_s);
        }
        else
        {
            for (const QJsonValue& number : numbers)
            {
                shown.push_back(number.toDouble());
            }
        }
        ColorSwatch* swatch = nullptr;
        if (type == u"color"_s)
        {
            swatch = new ColorSwatch(numbers, row);
            swatch->setObjectName(objectName + u".pick"_s);
            connect(swatch, &QPushButton::clicked, this,
                    [this, numbers, component, fieldName]
                    {
                        pickColor(
                            *this, numbers, {}, m_picking, [this, component, fieldName](const QJsonArray& now)
                            { setField(component, fieldName, now, QJsonValue::Undefined, true); },
                            [this, component, fieldName, numbers](const QJsonArray& now)
                            { setField(component, fieldName, now, numbers); });
                    });
            layout->addWidget(swatch);
        }
        std::vector<QDoubleSpinBox*> boxes;
        std::vector<QLabel*> axes; // per box; null past the letters
        const QStringList letters =
            type == u"color"_s ? QStringList{u"R"_s, u"G"_s, u"B"_s, u"A"_s} : QStringList{u"X"_s, u"Y"_s, u"Z"_s};
        for (std::size_t i = 0; i < shown.size(); ++i)
        {
            QLabel* axis = i < static_cast<std::size_t>(letters.size())
                               ? axisLabel(letters.at(static_cast<qsizetype>(i)), row)
                               : nullptr;
            if (axis != nullptr)
            {
                layout->addWidget(axis);
            }
            axes.push_back(axis);
            QDoubleSpinBox* box = numberBox(shown[i], row);
            box->setObjectName(objectName + u'.' + QString::number(i));
            if (type == u"color"_s)
            {
                box->setRange(0.0, 1e6); // linear colour: 0 up, HDR above 1
            }
            layout->addWidget(box);
            boxes.push_back(box);
        }
        // Shared by every box of the row: what was last sent, so leaving a box without a change records nothing.
        auto last = std::make_shared<std::vector<double>>(shown);
        const auto boxValues = [boxes]
        {
            std::vector<double> now;
            for (const QDoubleSpinBox* box : boxes)
            {
                now.push_back(box->value());
            }
            return now;
        };
        // The field's value from the boxes: the numbers, or for a rotation the quaternion of the angles shown (which
        // are kept as the angles typed, so they don't jump to an equivalent set).
        const auto rowValue = [this, boxValues, type, hintKey]() -> QJsonValue
        {
            const std::vector<double> now = boxValues();
            if (type == u"quat"_s)
            {
                const Math::Vec3 degrees{static_cast<float>(now[0]), static_cast<float>(now[1]),
                                         static_cast<float>(now[2])};
                m_typedAngles[hintKey] = degrees;
                const Math::Quat rotation = Math::fromEuler(
                    {Math::toRadians(degrees.x), Math::toRadians(degrees.y), Math::toRadians(degrees.z)});
                return QJsonArray{static_cast<double>(rotation.x), static_cast<double>(rotation.y),
                                  static_cast<double>(rotation.z), static_cast<double>(rotation.w)};
            }
            QJsonArray values;
            for (const double number : now)
            {
                values.append(number);
            }
            return values;
        };
        const auto commit = [this, boxValues, rowValue, component, fieldName, last]
        {
            const std::vector<double> now = boxValues();
            if (now == *last)
            {
                return; // focus left without a change: nothing to record
            }
            *last = now;
            setField(component, fieldName, rowValue());
        };
        const double step = type == u"quat"_s    ? c_angleScrubStep
                            : type == u"color"_s ? c_colorScrubStep
                                                 : c_numberScrubStep;
        const ScrubField dragged{.value = rowValue,
                                 .send =
                                     [this, boxValues, component, fieldName, last,
                                      swatch](const QJsonValue& now, const QJsonValue& from, bool preview)
                                 {
                                     *last = preview ? *last : boxValues();
                                     if (swatch != nullptr)
                                     {
                                         swatch->setColor(now.toArray());
                                     }
                                     setField(component, fieldName, now, from, preview);
                                 },
                                 .busy = &m_scrubbing};
        for (std::size_t i = 0; i < boxes.size(); ++i)
        {
            connect(boxes[i], &QDoubleSpinBox::editingFinished, this, commit);
            NumberScrub& scrub = scrubBox(*boxes[i], step, dragged);
            if (axes[i] != nullptr)
            {
                scrub.addHandle(*axes[i]);
            }
        }
        scrubRow(*row, boxes, nameLabel, step, dragged);
        return row;
    }
    if (type == u"string"_s && field.value(u"assetKind").toString() == u"collisionLayer"_s)
    {
        auto* box = new LayerBox(m_commands, value.toString(), parent);
        box->setObjectName(objectName);
        connect(box, &QComboBox::activated, this, [this, box, component, fieldName](int index)
                { setField(component, fieldName, box->itemData(index).toString()); });
        return box;
    }
    if (type == u"asset"_s || type == u"entity"_s)
    {
        // Names to pick from, the ID behind each (item data): people read names, files and commands keep IDs.
        auto* box = new QComboBox(parent);
        box->setObjectName(objectName);
        const QString assetKind = field.value(u"assetKind").toString();
        Choices choices = type == u"entity"_s ? entityChoices() : assetChoices(assetKind);
        if (type == u"entity"_s && m_shown)
        {
            // Not itself (its own parent, its own target).
            std::erase_if(choices, [self = QString::fromStdString(m_shown->uuid().toString())](const auto& choice)
                          { return choice.second == self; });
        }
        fillChoices(*box, u"(none)"_s, choices, value.toString(),
                    type == u"entity"_s   ? u"entity"_s
                    : assetKind.isEmpty() ? u"mesh"_s
                                          : assetKind);
        connect(box, &QComboBox::activated, this,
                [this, box, component, fieldName](int chosen)
                {
                    const QString picked = box->itemData(chosen).toString();
                    if (component == u"Parent"_s && m_shown)
                    {
                        // Re-parenting goes through its own command: it keeps the hierarchy right and refuses cycles.
                        run(u"entity.setParent"_s,
                            {{u"id"_s, QString::fromStdString(m_shown->uuid().toString())}, {u"parent"_s, picked}});
                        return;
                    }
                    setField(component, fieldName, picked);
                });
        return box;
    }
    if (type == u"assetList"_s && component != u"MeshRenderer"_s)
    {
        return assetList(component, field, value.toArray(), objectName, parent);
    }
    if (type == u"assetList"_s)
    {
        // Material slots (MeshRenderer.materials): a row per slot of the entity's mesh, named after the model's
        // material, each a drop-down of the project's materials; "(mesh's own)" keeps the mesh's material.
        auto* list = new QWidget(parent);
        list->setObjectName(objectName);
        auto* rows = new QFormLayout(list);
        rows->setContentsMargins(0, 0, 0, 0);
        const QJsonArray current = value.toArray();
        std::vector<std::pair<int, QString>> slotList; // slot, name
        if (component == u"MeshRenderer"_s && m_shown)
        {
            if (const std::optional<entt::entity> entity = m_world.scene().find(*m_shown))
            {
                if (const auto* renderer = m_world.scene().registry().try_get<Renderer::MeshRenderer>(*entity))
                {
                    for (const GameWorld::MaterialSlot& slot : m_world.materialSlots(renderer->mesh))
                    {
                        slotList.emplace_back(static_cast<int>(slot.slot), QString::fromStdString(slot.name));
                    }
                }
            }
        }
        for (qsizetype i = 0; i < current.size(); ++i)
        {
            // Entries past the mesh's slots (or for another component) still show, so nothing is hidden.
            if (std::ranges::none_of(slotList, [i](const auto& slot) { return slot.first == static_cast<int>(i); }))
            {
                slotList.emplace_back(static_cast<int>(i), u"Slot %1"_s.arg(i));
            }
        }
        std::ranges::sort(slotList);
        const Result<QJsonValue> materials = m_commands.execute(u"material.list");
        const QJsonArray choices = materials ? materials->toObject().value(u"materials").toArray() : QJsonArray{};
        if (slotList.empty())
        {
            rows->addRow(new QLabel(u"No material slots"_s, list));
        }
        for (const auto& [slot, name] : slotList)
        {
            auto* box = new QComboBox(list);
            box->setObjectName(objectName + u'.' + QString::number(slot));
            box->addItem(u"(mesh's own)"_s, QString{});
            for (const QJsonValue& choice : choices)
            {
                const QJsonObject material = choice.toObject();
                box->addItem(material.value(u"path").toString().section(u'/', -1), material.value(u"id").toString());
                box->setItemData(box->count() - 1, material.value(u"path").toString(), Qt::ToolTipRole);
            }
            const QString chosen = slot < current.size() ? current.at(slot).toString() : QString{};
            int index = box->findData(chosen);
            if (index < 0)
            {
                box->addItem(u"(missing material)"_s, chosen);
                box->setItemData(box->count() - 1, u"ID: "_s + chosen, Qt::ToolTipRole);
                index = box->count() - 1;
            }
            box->setCurrentIndex(index);
            connect(box, &QComboBox::activated, this,
                    [this, box, component, fieldName, current, slot](int picked)
                    {
                        QJsonArray next = current;
                        while (next.size() <= slot)
                        {
                            next.append(QString{});
                        }
                        next[slot] = box->itemData(picked).toString();
                        while (!next.isEmpty() && next.last().toString().isEmpty())
                        {
                            next.removeLast(); // no trailing "keep the mesh's own" entries
                        }
                        setField(component, fieldName, next);
                    });
            rows->addRow(name, box);
        }
        return list;
    }
    if (type == u"stringList"_s)
    {
        if (component == u"Script"_s && fieldName == u"properties"_s)
        {
            return scriptProperties(value.toArray(), objectName, parent);
        }
        if (component == u"ComputeEffect"_s && fieldName == u"values"_s)
        {
            return computeValues(value.toArray(), objectName, parent);
        }
        auto* label = new QLabel(u"%1 entries"_s.arg(value.toArray().size()), parent);
        label->setObjectName(objectName);
        return label;
    }
    if (type == u"intList"_s || type == u"floatList"_s)
    {
        // A short list (a polygon's points) is a line of numbers separated by spaces or commas. A long one (a tilemap's
        // tiles) is too big to type: its size is shown, and it's changed by its own commands (tilemap.*).
        const QJsonArray numbers = value.toArray();
        constexpr qsizetype c_editableCount = 64;
        if (numbers.size() > c_editableCount)
        {
            auto* label = new QLabel(u"%1 numbers"_s.arg(numbers.size()), parent);
            label->setObjectName(objectName);
            return label;
        }
        QStringList parts;
        for (const QJsonValue& number : numbers)
        {
            parts.append(QString::number(number.toDouble(), 'g', 7));
        }
        auto* edit = new QLineEdit(parts.join(u' '), parent);
        edit->setObjectName(objectName);
        edit->setPlaceholderText(component == u"AnimationBlend"_s ? u"One per animation, e.g. 0 1.5 4"_s
                                 : type == u"floatList"_s         ? u"x y x y …"_s
                                                                  : u"1 2 3 …"_s);
        connect(edit, &QLineEdit::editingFinished, this,
                [this, edit, component, fieldName, before = edit->text()]() mutable
                {
                    if (edit->text() == before)
                    {
                        return;
                    }
                    before = edit->text();
                    QJsonArray next;
                    for (const QString& part : edit->text().split(QRegularExpression(u"[\\s,]+"_s), Qt::SkipEmptyParts))
                    {
                        bool ok = false;
                        const double number = part.toDouble(&ok);
                        if (!ok)
                        {
                            return; // not a number: nothing changes (the command would refuse it anyway)
                        }
                        next.append(number);
                    }
                    setField(component, fieldName, next);
                });
        return edit;
    }
    // string: text.
    auto* edit = new QLineEdit(value.toString(), parent);
    edit->setObjectName(objectName);
    connect(edit, &QLineEdit::editingFinished, this,
            [this, edit, component, fieldName, before = value.toString()]() mutable
            {
                if (edit->text() != before)
                {
                    before = edit->text();
                    setField(component, fieldName, edit->text());
                }
            });
    return edit;
}

QWidget* InspectorDock::assetList(const QString& component, const QJsonObject& field, const QJsonArray& current,
                                  const QString& objectName, QWidget* parent)
{
    const QString fieldName = field.value(u"name").toString();
    const QString kind = field.value(u"assetKind").toString();
    auto* list = new QWidget(parent);
    list->setObjectName(objectName);
    auto* rows = new QVBoxLayout(list);
    rows->setContentsMargins(0, 0, 0, 0);
    const Choices names = assetChoices(kind);
    for (qsizetype row = 0; row <= current.size(); ++row) // the last one adds
    {
        const bool adds = row == current.size();
        auto* box = new QComboBox(list);
        box->setObjectName(objectName + u'.' + QString::number(row));
        fillChoices(*box, adds ? u"(add…)"_s : u"(remove)"_s, names, adds ? QString{} : current.at(row).toString(),
                    kind);
        connect(box, &QComboBox::activated, this,
                [this, box, component, fieldName, current, row](int picked)
                {
                    const QString id = box->itemData(picked).toString();
                    QJsonArray next = current;
                    if (row == next.size())
                    {
                        if (id.isEmpty())
                        {
                            return;
                        }
                        next.append(id);
                    }
                    else if (id.isEmpty())
                    {
                        next.removeAt(row);
                    }
                    else
                    {
                        next[row] = id;
                    }
                    setField(component, fieldName, next);
                });
        rows->addWidget(box);
    }
    return list;
}

QWidget* InspectorDock::computeValues(const QJsonArray& entries, const QString& objectName, QWidget* parent)
{
    auto* box = new QWidget(parent);
    box->setObjectName(objectName);
    auto* rows = new QFormLayout(box);
    rows->setContentsMargins(0, 0, 0, 0);
    const auto nameOf = [](const QJsonValue& entry)
    {
        return entry.toString().section(u'=', 0, 0).trimmed();
    };
    const auto note = [box, rows](const QString& text, const char* color)
    {
        auto* label = new QLabel(text, box);
        label->setWordWrap(true);
        label->setStyleSheet(u"color: %1;"_s.arg(QString::fromLatin1(color)));
        rows->addRow(label);
    };
    // Writes one value (nothing: back to the default), keeping the other entries and their order.
    const auto write = [this, entries, nameOf](const QString& name, const std::optional<QString>& value,
                                               const QJsonValue& from = QJsonValue{QJsonValue::Undefined},
                                               bool preview = false)
    {
        QJsonArray next;
        bool placed = !value;
        for (const QJsonValue& entry : entries)
        {
            if (nameOf(entry) != name)
            {
                next.append(entry);
            }
            else if (!placed)
            {
                next.append(name + u'=' + *value);
                placed = true;
            }
        }
        if (!placed)
        {
            next.append(name + u'=' + *value);
        }
        setField(u"ComputeEffect"_s, u"values"_s, next, from, preview);
    };
    const auto addReset = [this, &objectName, write](QWidget* row, const QString& name, const QString& tip)
    {
        auto* reset = new QToolButton(row);
        reset->setObjectName(objectName + u'.' + name + u".Reset"_s);
        reset->setText(u"↺"_s);
        reset->setAutoRaise(true);
        reset->setProperty("slim", true);
        reset->setToolTip(tip);
        connect(reset, &QToolButton::clicked, this, [write, name] { write(name, std::nullopt); });
        row->layout()->addWidget(reset);
    };

    AssetId program;
    if (const std::optional<entt::entity> entity = m_shown ? m_world.scene().find(*m_shown) : std::nullopt)
    {
        if (const auto* effect = m_world.scene().registry().try_get<Effects::ComputeEffect>(*entity))
        {
            program = effect->program;
        }
    }
    if (!program.isValid())
    {
        note(u"No program"_s, "#9A9AA2");
        return box;
    }
    const Result<QJsonValue> described =
        m_commands.execute(u"compute.info", {{u"program"_s, QString::fromStdString(program.uuid().toString())}});
    const QJsonObject info = described ? described->toObject() : QJsonObject{};
    if (const QString error =
            described ? info.value(u"error").toString() : QString::fromStdString(described.error().message);
        !error.isEmpty())
    {
        note(error, "#E05050"); // its values are still listed when only the HLSL is wrong
    }
    std::map<QString, QString> overrides;
    for (const QJsonValue& entry : entries)
    {
        overrides[nameOf(entry)] = entry.toString().section(u'=', 1).trimmed();
    }
    const QJsonArray values = info.value(u"values").toArray();
    for (const QJsonValue& item : values)
    {
        const QJsonObject value = item.toObject();
        const QString name = value.value(u"name").toString();
        const QString type = value.value(u"type").toString();
        const QString fallback = value.value(u"default").toString();
        const auto found = overrides.find(name);
        const bool overridden = found != overrides.end();
        const QString shown = overridden ? found->second : fallback;
        auto* row = new QWidget(box);
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(2);
        auto* label = new QLabel(name, box);
        auto* edit = new QLineEdit(shown, row);
        edit->setObjectName(objectName + u'.' + name);
        edit->setToolTip(u"%1, default %2"_s.arg(type, fallback));
        layout->addWidget(edit, 1);
        auto before = std::make_shared<QString>(shown); // what was last sent, shared with the drag
        connect(edit, &QLineEdit::editingFinished, this,
                [write, edit, name, before]
                {
                    if (edit->text() != *before)
                    {
                        *before = edit->text();
                        write(name, edit->text());
                    }
                });
        bool isNumber = false; // one number: a list of them isn't dragged
        static_cast<void>(shown.toDouble(&isNumber));
        if (isNumber)
        {
            const bool whole = type == u"int"_s;
            auto* scrub = new NumberScrub( // owned by the text field
                *edit, whole ? c_intScrubStep : c_numberScrubStep, whole ? 0 : 3,
                {.value = [edit] { return edit->text().trimmed().toDouble(); },
                 .set = [edit](double number)
                 { edit->setText(QString::number(number, 'f', QLocale::FloatingPointShortest)); },
                 .begin = {},
                 .preview = [write, edit, name] { write(name, edit->text(), QJsonValue{QJsonValue::Undefined}, true); },
                 .commit =
                     [this, write, edit, name, before, entries]
                 {
                     m_scrubbing = false;
                     *before = edit->text();
                     write(name, edit->text(), entries);
                 },
                 .cancel =
                     [this, entries]
                 {
                     m_scrubbing = false;
                     setField(u"ComputeEffect"_s, u"values"_s, entries, QJsonValue{QJsonValue::Undefined}, true);
                 },
                 .press =
                     [this]
                 {
                     m_scrubbing = true;
                 }});
            scrub->addHandle(*label);
        }
        if (overridden)
        {
            label->setStyleSheet(u"font-weight: 600;"_s);
            addReset(row, name, u"Back to the program's default (%1)"_s.arg(fallback));
            overrides.erase(found);
        }
        rows->addRow(label, row);
    }
    // What's left the program doesn't have (a renamed value): shown, so it can be removed. Not while its file can't be
    // read, when every value would look like that.
    for (const auto& [name, text] : info.contains(u"values") ? overrides : std::map<QString, QString>{})
    {
        auto* row = new QWidget(box);
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* label = new QLabel(u"%1 (the program has no such value)"_s.arg(text), row);
        label->setStyleSheet(u"color: #9A9AA2;"_s);
        layout->addWidget(label, 1);
        addReset(row, name, u"Remove"_s);
        rows->addRow(name, row);
    }
    if (rows->rowCount() == 0)
    {
        note(u"The program has no values"_s, "#9A9AA2");
    }
    return box;
}

QWidget* InspectorDock::scriptProperties(const QJsonArray& entries, const QString& objectName, QWidget* parent)
{
    auto* box = new QWidget(parent);
    box->setObjectName(objectName);
    auto* rows = new QFormLayout(box);
    rows->setContentsMargins(0, 0, 0, 0);
    const auto nameOf = [](const QString& entry) -> std::optional<QString>
    {
        const qsizetype equals = entry.indexOf(u'=');
        return equals > 0 ? std::optional<QString>{entry.left(equals).trimmed()} : std::nullopt;
    };
    std::map<QString, QString> overrides;
    for (const QJsonValue& entry : entries)
    {
        const QString text = entry.toString();
        if (const std::optional<QString> name = nameOf(text))
        {
            overrides[*name] = text.mid(text.indexOf(u'=') + 1);
        }
    }
    // Writes one property's override (nothing: back to the default), keeping the other entries and their order.
    const auto write = [this, entries, nameOf](const QString& name, const std::optional<QString>& value,
                                               const QJsonValue& from = QJsonValue{QJsonValue::Undefined},
                                               bool preview = false)
    {
        QJsonArray next;
        bool placed = false;
        for (const QJsonValue& entry : entries)
        {
            if (nameOf(entry.toString()) == name)
            {
                if (value && !placed)
                {
                    next.append(name + u'=' + *value);
                    placed = true;
                }
                continue;
            }
            next.append(entry);
        }
        if (value && !placed)
        {
            next.append(name + u'=' + *value);
        }
        setField(u"Script"_s, u"properties"_s, next, from, preview);
    };
    const auto resetButton = [this, &objectName, write](QWidget* row, const QString& name, const QString& tip)
    {
        auto* reset = new QToolButton(row);
        reset->setObjectName(objectName + u'.' + name + u".Reset"_s);
        reset->setText(u"↺"_s);
        reset->setAutoRaise(true);
        reset->setProperty("slim", true);
        reset->setToolTip(tip);
        connect(reset, &QToolButton::clicked, this, [write, name] { write(name, std::nullopt); });
        return reset;
    };

    std::vector<AssetId> scripts;
    if (m_shown)
    {
        if (const std::optional<entt::entity> entity = m_world.scene().find(*m_shown))
        {
            if (const auto* script = m_world.scene().registry().try_get<Scripting::Script>(*entity))
            {
                scripts = script->scripts;
            }
        }
    }
    std::set<QString> known;
    bool allDescribed = true; // orphans are only listed when every script said what it has
    for (const AssetId id : scripts)
    {
        if (!id.isValid())
        {
            continue;
        }
        const Result<QJsonValue> described =
            m_commands.execute(u"script.describe", {{u"script"_s, QString::fromStdString(id.uuid().toString())}});
        const QJsonObject info = described ? described->toObject() : QJsonObject{};
        const QString error =
            described ? info.value(u"error").toString() : QString::fromStdString(described.error().message);
        auto* title = new QLabel(described ? info.value(u"path").toString().section(u'/', -1) : u"(a script)"_s, box);
        title->setStyleSheet(u"color: #9A9AA2;"_s);
        rows->addRow(title);
        if (!error.isEmpty())
        {
            allDescribed = false;
            auto* label = new QLabel(error, box);
            label->setWordWrap(true);
            label->setStyleSheet(u"color: #E05050;"_s);
            rows->addRow(label);
            continue;
        }
        const QJsonArray properties = info.value(u"properties").toArray();
        if (properties.isEmpty())
        {
            rows->addRow(new QLabel(u"No properties"_s, box));
        }
        for (const QJsonValue& value : properties)
        {
            const QJsonObject property = value.toObject();
            const QString name = property.value(u"name").toString();
            known.insert(name);
            const QString fallback = property.value(u"default").toString();
            const auto found = overrides.find(name);
            const bool overridden = found != overrides.end();
            const QString shown = overridden ? found->second : fallback;
            auto* row = new QWidget(box);
            auto* layout = new QHBoxLayout(row);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(2);
            QWidget* editor = nullptr;
            auto* label = new QLabel(name, box);
            if (property.value(u"kind").toString() == u"bool"_s)
            {
                auto* check = new QCheckBox(row);
                check->setChecked(shown.trimmed() == u"true"_s);
                connect(check, &QCheckBox::toggled, this,
                        [write, name](bool on) { write(name, on ? u"true"_s : u"false"_s); });
                editor = check;
            }
            else if (property.value(u"kind").toString() == u"string"_s && idIn(shown))
            {
                // A reference to an asset or an entity: picked by name, like the engine's own fields.
                auto* pick = new QComboBox(row);
                const QString held = shown.trimmed();
                fillChoices(*pick, u"(none)"_s, choicesLike(held), held,
                            idIn(held)->kind() == IdKind::Entity ? u"entity"_s : u"asset"_s);
                connect(pick, &QComboBox::activated, this,
                        [write, pick, name](int chosen) { write(name, pick->itemData(chosen).toString()); });
                editor = pick;
            }
            else
            {
                // Text for every other kind: numbers, texts and lists read the same way the scene file holds them.
                auto* edit = new QLineEdit(shown, row);
                edit->setPlaceholderText(fallback);
                auto before = std::make_shared<QString>(shown); // what was last sent, shared with the drag
                connect(edit, &QLineEdit::editingFinished, this,
                        [write, edit, name, before]
                        {
                            if (edit->text() != *before)
                            {
                                *before = edit->text();
                                write(name, edit->text());
                            }
                        });
                bool isNumber = false;
                static_cast<void>(shown.trimmed().toDouble(&isNumber));
                const QString kind = property.value(u"kind").toString();
                const bool whole = kind == u"int"_s;
                if ((kind == u"number"_s || whole) && isNumber)
                {
                    // Dragged by its name, as the engine's own numbers are.
                    auto* scrub = new NumberScrub( // owned by the text field
                        *edit, whole ? c_intScrubStep : c_numberScrubStep, whole ? 0 : 3,
                        {.value = [edit] { return edit->text().trimmed().toDouble(); },
                         .set = [edit](double number)
                         { edit->setText(QString::number(number, 'f', QLocale::FloatingPointShortest)); },
                         .begin = {},
                         .preview = [write, edit, name]
                         { write(name, edit->text(), QJsonValue{QJsonValue::Undefined}, true); },
                         .commit =
                             [this, write, edit, name, before, entries]
                         {
                             m_scrubbing = false;
                             *before = edit->text();
                             write(name, edit->text(), entries);
                         },
                         .cancel =
                             [this, entries]
                         {
                             // The override may not have been there: the entries as they were.
                             m_scrubbing = false;
                             setField(u"Script"_s, u"properties"_s, entries, QJsonValue{QJsonValue::Undefined}, true);
                         },
                         .press =
                             [this]
                         {
                             m_scrubbing = true;
                         }});
                    scrub->addHandle(*label);
                }
                editor = edit;
            }
            editor->setObjectName(objectName + u'.' + name);
            if (editor->toolTip().isEmpty())
            {
                editor->setToolTip(u"%1, default %2"_s.arg(property.value(u"kind").toString(), fallback));
            }
            layout->addWidget(editor, 1);
            if (property.value(u"kind").toString() == u"string"_s && shown.trimmed().isEmpty())
            {
                // An empty text may be meant for an asset (`prefab = ""`): one is picked here, not typed by its ID.
                // Entities aren't offered: a text isn't followed when a prefab's copies get IDs of their own.
                auto* pick = new QToolButton(row);
                pick->setObjectName(objectName + u'.' + name + u".Pick"_s);
                pick->setText(u"…"_s);
                pick->setAutoRaise(true);
                pick->setProperty("slim", true);
                pick->setToolTip(u"Pick an asset"_s);
                pick->setPopupMode(QToolButton::InstantPopup);
                auto* menu = new QMenu(pick);
                connect(menu, &QMenu::aboutToShow, this,
                        [this, menu, write, name]
                        {
                            menu->clear();
                            for (const AssetGroup& group : c_assetGroups)
                            {
                                const Choices choices = assetChoices(group.kind);
                                if (choices.empty())
                                {
                                    continue;
                                }
                                QMenu* sub = menu->addMenu(group.title.toString());
                                for (const auto& choice : choices)
                                {
                                    connect(sub->addAction(choice.first), &QAction::triggered, this,
                                            [write, name, picked = choice.second] { write(name, picked); });
                                }
                            }
                            if (menu->isEmpty())
                            {
                                menu->addAction(u"No assets"_s)->setEnabled(false);
                            }
                        });
                pick->setMenu(menu);
                layout->addWidget(pick);
            }
            if (overridden)
            {
                label->setStyleSheet(u"font-weight: 600;"_s); // set on this entity, as a prefab override would be
                layout->addWidget(resetButton(row, name,
                                              idIn(fallback) || fallback.isEmpty()
                                                  ? u"Back to the script's default"_s
                                                  : u"Back to the script's default (%1)"_s.arg(fallback)));
            }
            rows->addRow(label, row);
        }
    }
    // Overrides no listed script has (a renamed property): shown, so they can be removed.
    for (const auto& [name, text] : overrides)
    {
        if (!allDescribed || known.contains(name))
        {
            continue;
        }
        auto* row = new QWidget(box);
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* label = new QLabel(u"%1 (no script has it)"_s.arg(text), row);
        label->setStyleSheet(u"color: #9A9AA2;"_s);
        layout->addWidget(label, 1);
        layout->addWidget(resetButton(row, name, u"Remove"_s));
        rows->addRow(name, row);
    }
    if (rows->rowCount() == 0)
    {
        rows->addRow(new QLabel(u"No scripts"_s, box));
    }
    return box;
}
} // namespace Meow2::Editor
