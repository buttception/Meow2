/// @file
/// @brief Tests for the Hierarchy and Inspector docks: they show the scene and run commands for what the user does
///        (offscreen, no GPU).

#include "Editing/AssetCommands.h"
#include "EditorTestRig.h"
#include "EditorTheme.h"
#include "Panels/AnchorPresetButton.h"
#include "Panels/ColorPicker.h"
#include "Panels/HierarchyDock.h"
#include "Panels/InspectorDock.h"
#include "Panels/NumberScrub.h"
#include "Viewports/ViewportController.h"

#include <Meow2/Effects/EffectComponents.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Scene/TransformHierarchy.h>
#include <Meow2/Scripting/ScriptComponents.h>
#include <Meow2/Scripting/ScriptScene.h>

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QCompleter>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>

namespace
{
using namespace Qt::StringLiterals;
using HierarchyDockTest = Meow2::Tests::EditorTest;
using InspectorDockTest = Meow2::Tests::EditorTest;

QString create(Meow2::Editor::EditorCommandRegistry& commands, const QString& name, const QString& parent = {})
{
    return commands.execute(u"entity.create", {{u"name"_s, name}, {u"parent"_s, parent}})
        .value()
        .toObject()
        .value(u"id")
        .toString();
}

/// @brief Runs a command that must succeed and returns its result.
QJsonObject ok(Meow2::Editor::EditorCommandRegistry& commands, QStringView name, const QJsonObject& parameters = {})
{
    const Meow2::Result<QJsonValue> ran = commands.execute(name, parameters);
    EXPECT_TRUE(ran) << name.toString().toStdString() << ": " << (ran ? "" : ran.error().message);
    return ran ? ran->toObject() : QJsonObject{};
}

/// @brief The entity with an ID.
entt::entity entityOf(Meow2::Editor::GameWorld& world, const QString& id)
{
    const Meow2::Result<Meow2::Uuid> uuid = Meow2::Uuid::parse(id.toStdString());
    if (!uuid)
    {
        return entt::null;
    }
    return world.scene().find(Meow2::EntityId{*uuid}).value_or(entt::entity{entt::null});
}

QTreeWidgetItem* itemNamed(QTreeWidget& tree, const QString& name)
{
    for (QTreeWidgetItemIterator it{&tree}; *it != nullptr; ++it)
    {
        if ((*it)->text(0) == name)
        {
            return *it;
        }
    }
    return nullptr;
}
} // namespace

TEST_F(HierarchyDockTest, FollowsTheScene)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QString parent = create(m_commands, u"Parent"_s);
    const QString child = create(m_commands, u"Child"_s, parent);
    window.tick();
    QTreeWidget& tree = window.hierarchyDock().tree();
    QTreeWidgetItem* parentItem = itemNamed(tree, u"Parent"_s);
    ASSERT_NE(parentItem, nullptr);
    ASSERT_EQ(parentItem->childCount(), 1);
    EXPECT_EQ(parentItem->child(0)->text(0), u"Child"_s) << "children nest under their parent";
    EXPECT_NE(itemNamed(tree, u"Main camera"_s), nullptr) << "the new scene's own entities too";

    // Selecting an item selects the entity.
    parentItem->setSelected(true);
    EXPECT_EQ(m_commands.execute(u"selection.get").value().toObject().value(u"ids").toArray(), (QJsonArray{parent}));

    // Renaming an item renames the entity.
    itemNamed(tree, u"Child"_s)->setText(0, u"Renamed"_s);
    EXPECT_EQ(m_commands.execute(u"entity.get", {{u"id"_s, child}}).value().toObject().value(u"name").toString(),
              u"Renamed"_s);

    // A drop on empty space moves the entity to the root; the tree follows at the next tick.
    window.hierarchyDock().reparent({child}, {});
    window.tick();
    EXPECT_EQ(itemNamed(window.hierarchyDock().tree(), u"Parent"_s)->childCount(), 0);
    EXPECT_NE(itemNamed(window.hierarchyDock().tree(), u"Renamed"_s), nullptr);
    EXPECT_EQ(m_history.undoLabels().front(), u"Move Renamed"_s);

    // A selection made elsewhere (the viewport, an agent) shows in the tree.
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{child}}}));
    window.tick();
    EXPECT_TRUE(itemNamed(window.hierarchyDock().tree(), u"Renamed"_s)->isSelected());
    EXPECT_FALSE(itemNamed(window.hierarchyDock().tree(), u"Parent"_s)->isSelected());
}

TEST_F(HierarchyDockTest, FoldArrowsAndFoldsKept)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QString parent = create(m_commands, u"Parent"_s);
    create(m_commands, u"Child"_s, parent);
    window.tick();
    QTreeWidget& tree = window.hierarchyDock().tree();
    tree.resize(320, 240);

    // A row with children has an arrow in its branch area (left of its text); a row without has none.
    const auto arrowPixels = [&tree](const QString& name)
    {
        QTreeWidgetItem* item = itemNamed(tree, name);
        const QRect row = tree.visualItemRect(item);
        const QImage image = tree.viewport()->grab().toImage();
        int count = 0;
        for (int y = row.top(); y <= row.bottom(); ++y)
        {
            for (int x = 0; x < row.left(); ++x)
            {
                const QColor pixel = image.pixelColor(x, y);
                // The arrow's own grey (TreeBranches.h), not the background or the text.
                count += std::abs(pixel.red() - 0xB4) <= 6 && std::abs(pixel.green() - 0xB4) <= 6 &&
                                 std::abs(pixel.blue() - 0xBA) <= 6
                             ? 1
                             : 0;
            }
        }
        return count;
    };
    EXPECT_GT(arrowPixels(u"Parent"_s), 4) << "an arrow shows the row has children";
    EXPECT_EQ(arrowPixels(u"Main camera"_s), 0) << "no arrow without children";

    // A row the user folds stays folded when the tree is rebuilt for another change; new rows start open.
    itemNamed(tree, u"Parent"_s)->setExpanded(false);
    const QString other = create(m_commands, u"Other"_s);
    create(m_commands, u"Leaf"_s, other);
    window.tick();
    EXPECT_FALSE(itemNamed(window.hierarchyDock().tree(), u"Parent"_s)->isExpanded());
    EXPECT_TRUE(itemNamed(window.hierarchyDock().tree(), u"Other"_s)->isExpanded());
    EXPECT_GT(arrowPixels(u"Parent"_s), 4) << "folded rows have their arrow too";
}

TEST_F(InspectorDockTest, EditsIssueCommands)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QString id = create(m_commands, u"Box"_s);
    window.tick();
    EXPECT_FALSE(window.inspectorDock().shown()) << "nothing selected";
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{id}}}));
    window.tick();
    ASSERT_TRUE(window.inspectorDock().shown());

    // A position edit runs component.setField when it's finished.
    auto* y = window.inspectorDock().findChild<QDoubleSpinBox*>(u"LocalTransform.position.1"_s);
    ASSERT_NE(y, nullptr);
    y->setValue(4.0);
    emit y->editingFinished();
    const Meow2::Result<Meow2::Uuid> uuid = Meow2::Uuid::parse(id.toStdString());
    const entt::entity box = *m_world.scene().find(Meow2::EntityId{*uuid});
    EXPECT_FLOAT_EQ(m_world.scene().registry().get<Meow2::Scene::LocalTransform>(box).value.position.y, 4.0F);
    EXPECT_EQ(m_history.undoLabels().front(), u"Set LocalTransform.position"_s);
    emit y->editingFinished(); // focus leaving again without a change records nothing
    EXPECT_EQ(m_history.undoLabels().size(), 2);

    // Rotations are typed as Euler angles in degrees, and stay as typed.
    window.tick();
    auto* yaw = window.inspectorDock().findChild<QDoubleSpinBox*>(u"LocalTransform.rotation.1"_s);
    ASSERT_NE(yaw, nullptr);
    yaw->setValue(90.0);
    emit yaw->editingFinished();
    const Meow2::Math::Quat rotation = m_world.scene().registry().get<Meow2::Scene::LocalTransform>(box).value.rotation;
    const Meow2::Math::Vec3 forward = Meow2::Math::rotate(rotation, Meow2::Math::Vec3{0.0F, 0.0F, 1.0F});
    EXPECT_NEAR(forward.x, 1.0F, 1e-4F) << "90° of yaw turns +Z to +X";
    window.tick();
    yaw = window.inspectorDock().findChild<QDoubleSpinBox*>(u"LocalTransform.rotation.1"_s);
    ASSERT_NE(yaw, nullptr);
    EXPECT_DOUBLE_EQ(yaw->value(), 90.0) << "shown as typed after the rebuild";

    // The name field renames.
    auto* name = window.inspectorDock().findChild<QLineEdit*>(u"Name"_s);
    ASSERT_NE(name, nullptr);
    name->setText(u"Crate"_s);
    emit name->editingFinished();
    EXPECT_EQ(m_commands.execute(u"entity.get", {{u"id"_s, id}}).value().toObject().value(u"name").toString(),
              u"Crate"_s);
}

// Owner report: setting a field made the Inspector flicker, because every edit made all its widgets again.
// given a selected entity, when a field changes, then only that field's widget is new and the focus stays; another
// entity's change or an undo touches no more than it must, and a component coming rebuilds the panel
TEST_F(InspectorDockTest, SettingAFieldKeepsTheOthers)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QString id = create(m_commands, u"Box"_s);
    const QString other = create(m_commands, u"Other"_s);
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{id}}}));
    window.tick();
    auto& dock = window.inspectorDock();
    const auto box = [&dock](const QString& name)
    {
        return dock.findChild<QDoubleSpinBox*>(name);
    };
    const QPointer<QDoubleSpinBox> x = box(u"LocalTransform.position.0"_s);
    const QPointer<QDoubleSpinBox> scale = box(u"LocalTransform.scale.0"_s);
    const QPointer<QLineEdit> name = dock.findChild<QLineEdit*>(u"Name"_s);
    ASSERT_TRUE(x && scale && name);
    scale->findChild<QLineEdit*>()->setText(u"3"_s); // half typed, not entered yet

    const auto setX = [this](const QString& entity, double value)
    {
        return m_commands.execute(u"component.setField", {{u"id"_s, entity},
                                                          {u"component"_s, u"LocalTransform"_s},
                                                          {u"field"_s, u"position"_s},
                                                          {u"value"_s, QJsonArray{value, 0.0, 0.0}}});
    };
    ASSERT_TRUE(setX(id, 5.0));
    window.tick();
    ASSERT_NE(box(u"LocalTransform.position.0"_s), nullptr);
    EXPECT_DOUBLE_EQ(box(u"LocalTransform.position.0"_s)->value(), 5.0);
    ASSERT_TRUE(scale) << "the other fields' widgets stay";
    EXPECT_TRUE(name);
    EXPECT_EQ(scale->findChild<QLineEdit*>()->text(), u"3"_s) << "with what's being typed in them";

    // Another entity's change replaces nothing.
    const QPointer<QDoubleSpinBox> shown = box(u"LocalTransform.position.0"_s);
    ASSERT_TRUE(setX(other, 7.0));
    window.tick();
    EXPECT_TRUE(shown);

    // Undo is shown, and the replaced field comes right before the next one for Tab.
    m_history.undo();
    m_history.undo();
    window.tick();
    auto* back = box(u"LocalTransform.position.0"_s);
    ASSERT_NE(back, nullptr);
    EXPECT_DOUBLE_EQ(back->value(), 0.0);
    EXPECT_TRUE(scale);
    QWidget* next = back;
    QStringList stops;
    do
    {
        next = next->nextInFocusChain();
        if (next->focusProxy() == nullptr && next->objectName().startsWith(u"LocalTransform."_s))
        {
            stops << next->objectName();
        }
    } while (next != back && stops.size() < 3);
    ASSERT_EQ(stops.size(), 3);
    EXPECT_EQ(stops.at(0), u"LocalTransform.position.1"_s);
    EXPECT_EQ(stops.at(1), u"LocalTransform.position.2"_s);
    EXPECT_EQ(stops.at(2), u"LocalTransform.rotation.0"_s);

    // Other components: the whole panel again.
    ASSERT_TRUE(m_commands.execute(u"component.add", {{u"id"_s, id}, {u"component"_s, u"Camera"_s}}));
    window.tick();
    EXPECT_FALSE(scale);
    EXPECT_NE(dock.findChild<QWidget*>(u"Remove.Camera"_s), nullptr);
}

// Owner request: mesh and entity fields show names to pick from, not IDs.
TEST_F(InspectorDockTest, MeshAndEntityFieldsShowNames)
{
    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    m_world.update(nullptr);
    Meow2::Editor::EditorMainWindow window{windowDeps()};

    // A cube of the test scene, under a new parent.
    QString cube;
    QString otherMesh;
    for (const auto [entity, renderer] : m_world.scene().registry().view<Meow2::Renderer::MeshRenderer>().each())
    {
        const QString id = QString::fromStdString(m_world.scene().idOf(entity).uuid().toString());
        const QString mesh = QString::fromStdString(renderer.mesh.uuid().toString());
        if (m_world.meshName(renderer.mesh) == "Test scene: cube 1")
        {
            cube = id;
        }
        else if (m_world.meshName(renderer.mesh) == "Test scene: ground")
        {
            otherMesh = mesh;
        }
    }
    ASSERT_FALSE(cube.isEmpty());
    ASSERT_FALSE(otherMesh.isEmpty());
    const QString holder = create(m_commands, u"Holder"_s);
    ASSERT_TRUE(m_commands.execute(u"entity.setParent", {{u"id"_s, cube}, {u"parent"_s, holder}}));
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{cube}}}));
    window.tick();

    auto* mesh = window.inspectorDock().findChild<QComboBox*>(u"MeshRenderer.mesh"_s);
    ASSERT_NE(mesh, nullptr) << "a drop-down, not a text box";
    EXPECT_EQ(mesh->currentText(), u"Test scene: cube 1"_s);
    EXPECT_GE(mesh->findText(u"Test scene: ground"_s), 0) << "every loaded mesh, by name";
    EXPECT_GE(mesh->findText(u"(none)"_s), 0);
    auto* parent = window.inspectorDock().findChild<QComboBox*>(u"Parent.entity"_s);
    ASSERT_NE(parent, nullptr);
    EXPECT_EQ(parent->currentText(), u"Holder"_s);
    // Two entities share that name here (the new scene's camera and the test scene's): both are told apart by ID.
    EXPECT_GE(parent->findText(u"Main camera ("_s, Qt::MatchStartsWith), 0) << "every entity, by name";
    EXPECT_EQ(parent->findText(u"Main camera"_s), -1) << "a repeated name gets the start of its ID";

    // Picking a name sets the field to that one's ID.
    const int ground = mesh->findText(u"Test scene: ground"_s);
    mesh->setCurrentIndex(ground);
    emit mesh->activated(ground);
    const Meow2::Result<Meow2::Uuid> uuid = Meow2::Uuid::parse(cube.toStdString());
    ASSERT_TRUE(uuid);
    const entt::entity entity = m_world.scene().find(Meow2::EntityId{*uuid}).value_or(entt::entity{entt::null});
    ASSERT_TRUE(entity != entt::null);
    EXPECT_EQ(QString::fromStdString(
                  m_world.scene().registry().get<Meow2::Renderer::MeshRenderer>(entity).mesh.uuid().toString()),
              otherMesh);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_EQ(m_world.meshName(m_world.scene().registry().get<Meow2::Renderer::MeshRenderer>(entity).mesh),
              "Test scene: cube 1");
}

// Owner requests (#229): the ID in grey under the name, components as cards that fold, Add component as a search.
TEST_F(InspectorDockTest, CardsIdAndComponentSearch)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QString id = create(m_commands, u"Box"_s);
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{id}}}));
    window.tick();
    Meow2::Editor::InspectorDock& inspector = window.inspectorDock();

    auto* idLabel = inspector.findChild<QLabel*>(u"EntityId"_s);
    ASSERT_NE(idLabel, nullptr);
    EXPECT_EQ(idLabel->text(), id);

    auto* card = inspector.findChild<QFrame*>(u"LocalTransform"_s);
    ASSERT_NE(card, nullptr);
    EXPECT_TRUE(card->property("componentCard").toBool());
    auto* fold = inspector.findChild<QToolButton*>(u"Fold.LocalTransform"_s);
    ASSERT_NE(fold, nullptr);
    auto* position = inspector.findChild<QDoubleSpinBox*>(u"LocalTransform.position.0"_s);
    ASSERT_NE(position, nullptr);
    EXPECT_EQ(position->buttonSymbols(), QAbstractSpinBox::NoButtons) << "compact: no arrows";
    fold->click();
    EXPECT_FALSE(position->isVisibleTo(&inspector)) << "folded shut";
    // Kept across rebuilds (another edit rebuilds the panel).
    ASSERT_TRUE(m_commands.execute(u"entity.rename", {{u"id"_s, id}, {u"name"_s, u"Crate"_s}}));
    window.tick();
    position = inspector.findChild<QDoubleSpinBox*>(u"LocalTransform.position.0"_s);
    ASSERT_NE(position, nullptr);
    EXPECT_FALSE(position->isVisibleTo(&inspector));
    inspector.findChild<QToolButton*>(u"Fold.LocalTransform"_s)->click();

    // Add component: a search field; a typed name adds it, a partial one doesn't.
    auto* add = inspector.findChild<QLineEdit*>(u"AddComponent"_s);
    ASSERT_NE(add, nullptr);
    ASSERT_NE(add->completer(), nullptr);
    EXPECT_EQ(add->completer()->filterMode(), Qt::MatchContains);
    add->setText(u"Cam"_s);
    emit add->returnPressed();
    window.tick();
    EXPECT_EQ(inspector.findChild<QFrame*>(u"Camera"_s), nullptr) << "not a whole name";
    add = inspector.findChild<QLineEdit*>(u"AddComponent"_s);
    add->setText(u"camera"_s);
    emit add->returnPressed();
    window.tick();
    EXPECT_NE(inspector.findChild<QFrame*>(u"Camera"_s), nullptr) << "any case";
    EXPECT_EQ(inspector.findChild<QLineEdit*>(u"AddComponent"_s)->completer()->model()->rowCount() > 0, true);
}

// Owner reports (#229): typing in the Hierarchy jumped to an entity named with that letter; double-click frames it.
TEST_F(HierarchyDockTest, KeysDontSearchAndDoubleClickFrames)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QString wall = create(m_commands, u"Wall"_s);
    create(m_commands, u"Door"_s);
    window.tick();
    QTreeWidget& tree = window.hierarchyDock().tree();
    QTreeWidgetItem* door = itemNamed(tree, u"Door"_s);
    ASSERT_NE(door, nullptr);
    tree.setCurrentItem(door);
    tree.keyboardSearch(u"W"_s);
    EXPECT_EQ(tree.currentItem(), door) << "W is a shortcut, not a search for 'Wall'";
    EXPECT_EQ(tree.editTriggers(), QAbstractItemView::EditKeyPressed) << "F2 renames; a double-click doesn't";

    // A double-click frames the entity: the camera turns to it (its 1 m sphere, as it draws nothing).
    ASSERT_TRUE(
        m_commands.execute(u"entity.setTransform", {{u"id"_s, wall}, {u"position"_s, QJsonArray{40.0, 0.0, 0.0}}}));
    m_world.update(nullptr);
    window.tick();
    QTreeWidgetItem* wallItem = itemNamed(tree, u"Wall"_s);
    ASSERT_NE(wallItem, nullptr);
    emit tree.itemDoubleClicked(wallItem, 0);
    const Meow2::Math::Transform camera = window.viewports().camera().transform();
    const Meow2::Math::Vec3 forward = Meow2::Math::rotate(camera.rotation, Meow2::Math::c_forward);
    // The point it looks at, at the framing distance ahead, is the wall.
    const float distance = std::hypot(camera.position.x - 40.0F, camera.position.y, camera.position.z);
    EXPECT_NEAR(camera.position.x + forward.x * distance, 40.0F, 0.05F);
    EXPECT_LT(distance, 5.0F) << "close, for a 1 m sphere";
    EXPECT_FALSE(m_commands.execute(u"viewport.focus", {{u"id"_s, u"nope"_s}}));
}

// Owner reports (#229): with the theme, the number boxes showed no value (Qt's style sheet left their text box 1 px
// wide), and the panel could be squeezed past its fields.
TEST_F(InspectorDockTest, NumberBoxesShowTheirValuesAndFit)
{
    qApp->setStyleSheet(Meow2::Editor::editorStyleSheet());
    {
        Meow2::Editor::EditorMainWindow window{windowDeps()};
        const QString id = create(m_commands, u"Box"_s);
        ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{id}}}));
        window.resize(1600, 900);
        window.show();
        window.tick();
        QCoreApplication::processEvents();
        QCoreApplication::processEvents(); // the dock asks for its new minimum after the fields are shown
        Meow2::Editor::InspectorDock& inspector = window.inspectorDock();
        for (int axis = 0; axis < 3; ++axis)
        {
            auto* box = inspector.findChild<QDoubleSpinBox*>(u"LocalTransform.position.%1"_s.arg(axis));
            ASSERT_NE(box, nullptr);
            const QLineEdit* edit = box->findChild<QLineEdit*>();
            ASSERT_NE(edit, nullptr);
            EXPECT_GE(edit->width(), edit->fontMetrics().horizontalAdvance(edit->text())) << "axis " << axis;
            EXPECT_GE(edit->height(), edit->fontMetrics().height());
            // Inside the dock: it's kept at least as wide as its fields.
            const QPoint right = box->mapTo(&inspector, QPoint{box->width(), 0});
            EXPECT_LE(right.x(), inspector.width()) << "axis " << axis << " is cut off";
        }
        EXPECT_GE(window.hierarchyDock().minimumWidth(), 180) << "docks have minimum sizes";
    }
    qApp->setStyleSheet({});
}

// Owner request: colour fields have a picker. Given a glowing beam, when a colour is tried, then the scene shows it at
// once without an undo step, even while the docks refresh; Cancel puts it back; OK is one undo step; what isn't
// touched (the exact channels, the brightness) stays as it was.
TEST_F(InspectorDockTest, ColorsArePicked)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QString id = create(m_commands, u"Laser"_s);
    ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"Beam"_s}});
    ok(m_commands, u"component.setField",
       {{u"id"_s, id},
        {u"component"_s, u"Beam"_s},
        {u"field"_s, u"colorStart"_s},
        {u"value"_s, QJsonArray{4.0, 1.0, 0.0, 0.5}}});
    ok(m_commands, u"selection.set", {{u"ids"_s, QJsonArray{id}}});
    window.tick();
    const auto color = [&]() -> Meow2::Math::Color
    {
        return m_world.scene().registry().get<Meow2::Effects::Beam>(entityOf(m_world, id)).colorStart;
    };
    const auto swatch = [&]
    {
        auto* button = window.inspectorDock().findChild<QPushButton*>(u"Beam.colorStart.pick"_s);
        return dynamic_cast<Meow2::Editor::ColorSwatch*>(button);
    };
    ASSERT_NE(swatch(), nullptr);
    EXPECT_EQ(swatch()->color().red(), 255) << "brighter than white: shown as bright as a screen can";
    EXPECT_EQ(swatch()->color().green(), 137) << "a quarter of the red, in sRGB";
    EXPECT_EQ(swatch()->color().alpha(), 128);
    const qsizetype steps = m_history.undoLabels().size();

    // Opens the picker, and does something in it once it's up.
    const auto pick = [&](const std::function<void(QColorDialog&)>& act)
    {
        bool opened = false;
        QTimer::singleShot(0, &window,
                           [&]
                           {
                               auto* dialog = qobject_cast<QColorDialog*>(QApplication::activeModalWidget());
                               ASSERT_NE(dialog, nullptr);
                               opened = true;
                               act(*dialog);
                           });
        swatch()->click();
        EXPECT_TRUE(opened);
        window.tick();
    };

    pick(
        [&](QColorDialog& dialog)
        {
            dialog.setCurrentColor(QColor(0, 0, 255, 128));
            EXPECT_FLOAT_EQ(color().r, 0.0F) << "shown while choosing";
            EXPECT_FLOAT_EQ(color().b, 4.0F) << "as bright as before";
            EXPECT_EQ(m_history.undoLabels().size(), steps);
            const auto* before = swatch();
            ok(m_commands, u"entity.create", {{u"name"_s, u"Meanwhile"_s}});
            window.tick();
            EXPECT_EQ(swatch(), before) << "nothing is made again under the dialog";
            ok(m_commands, u"edit.undo");
            dialog.reject();
        });
    EXPECT_FLOAT_EQ(color().r, 4.0F) << "Cancel puts it back";
    EXPECT_FLOAT_EQ(color().g, 1.0F);
    EXPECT_EQ(m_history.undoLabels().size(), steps);

    pick([](QColorDialog& dialog) { dialog.accept(); });
    EXPECT_EQ(m_history.undoLabels().size(), steps) << "nothing chosen, nothing recorded";

    pick(
        [](QColorDialog& dialog)
        {
            dialog.setCurrentColor(QColor(0, 255, 0, 255));
            dialog.accept();
        });
    EXPECT_FLOAT_EQ(color().g, 4.0F);
    EXPECT_FLOAT_EQ(color().a, 1.0F);
    EXPECT_EQ(swatch()->color(), QColor(0, 255, 0)) << "the swatch follows";
    EXPECT_EQ(m_history.undoLabels().size(), steps + 1) << "one step, however many were tried";
    ok(m_commands, u"edit.undo");
    window.tick();
    EXPECT_FLOAT_EQ(color().r, 4.0F);
    EXPECT_FLOAT_EQ(color().a, 0.5F);

    // Only the brightness: the channels keep their exact ratio.
    pick(
        [](QColorDialog& dialog)
        {
            auto* brightness = dialog.findChild<QDoubleSpinBox*>(u"ColorBrightness"_s);
            ASSERT_NE(brightness, nullptr);
            EXPECT_DOUBLE_EQ(brightness->value(), 4.0);
            brightness->setValue(8.0);
            dialog.accept();
        });
    EXPECT_FLOAT_EQ(color().r, 8.0F);
    EXPECT_FLOAT_EQ(color().g, 2.0F);
    EXPECT_FLOAT_EQ(color().a, 0.5F);
}

namespace
{
using NumberScrubTest = Meow2::Tests::EditorTest;

/// @brief Sends a left-button mouse event to a widget at (x, 5).
void sendMouse(QWidget& widget, QEvent::Type type, int x, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    const QPointF at{static_cast<double>(x), 5.0};
    QMouseEvent event{type,
                      at,
                      widget.mapToGlobal(at),
                      Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                      modifiers};
    QCoreApplication::sendEvent(&widget, &event);
}
} // namespace

// #262 T1: a press that moves sideways drags the value: start + pixels × step, previewed at each move and committed
// once; Shift × 10, Alt × 0.1; Escape puts the start back; a click without moving changes nothing.
TEST_F(NumberScrubTest, DragChangesTheValue)
{
    QDoubleSpinBox box;
    box.setRange(-100.0, 100.0);
    box.setDecimals(3);
    box.setValue(1.0);
    int begins = 0;
    int previews = 0;
    int commits = 0;
    int cancels = 0;
    auto* scrub = new Meow2::Editor::NumberScrub(box, 0.02,
                                                 {.value = [&box] { return box.value(); },
                                                  .set = [&box](double value) { box.setValue(value); },
                                                  .begin = [&begins] { ++begins; },
                                                  .preview = [&previews] { ++previews; },
                                                  .commit = [&commits] { ++commits; },
                                                  .cancel =
                                                      [&cancels]
                                                  {
                                                      ++cancels;
                                                  }});
    auto* edit = box.findChild<QLineEdit*>();
    ASSERT_NE(edit, nullptr);

    sendMouse(*edit, QEvent::MouseButtonPress, 10);
    sendMouse(*edit, QEvent::MouseMove, 12);
    EXPECT_FALSE(scrub->dragging()) << "2 pixels: still a click";
    EXPECT_EQ(begins, 0);
    sendMouse(*edit, QEvent::MouseMove, 35);
    EXPECT_TRUE(scrub->dragging());
    EXPECT_EQ(begins, 1);
    EXPECT_NEAR(box.value(), 1.5, 1e-9) << "25 pixels × 0.02";
    sendMouse(*edit, QEvent::MouseMove, 60);
    EXPECT_NEAR(box.value(), 2.0, 1e-9);
    EXPECT_EQ(previews, 2);
    EXPECT_EQ(commits, 0) << "not before the release";
    sendMouse(*edit, QEvent::MouseButtonRelease, 60);
    EXPECT_EQ(commits, 1);
    EXPECT_FALSE(scrub->dragging());

    // Shift: ten times as fast; Alt: a tenth.
    sendMouse(*edit, QEvent::MouseButtonPress, 10);
    sendMouse(*edit, QEvent::MouseMove, 20, Qt::ShiftModifier);
    sendMouse(*edit, QEvent::MouseButtonRelease, 20);
    EXPECT_NEAR(box.value(), 4.0, 1e-9) << "10 pixels × 0.2";
    sendMouse(*edit, QEvent::MouseButtonPress, 10);
    sendMouse(*edit, QEvent::MouseMove, 30, Qt::AltModifier);
    sendMouse(*edit, QEvent::MouseButtonRelease, 30);
    EXPECT_NEAR(box.value(), 4.04, 1e-9) << "20 pixels × 0.002";
    EXPECT_EQ(commits, 3);

    // Escape cancels: the start back, nothing committed, and the release after it does nothing.
    sendMouse(*edit, QEvent::MouseButtonPress, 10);
    sendMouse(*edit, QEvent::MouseMove, 60);
    EXPECT_NEAR(box.value(), 5.04, 1e-9);
    QKeyEvent escape{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
    QCoreApplication::sendEvent(edit, &escape);
    EXPECT_NEAR(box.value(), 4.04, 1e-9);
    EXPECT_EQ(cancels, 1);
    sendMouse(*edit, QEvent::MouseButtonRelease, 60);
    EXPECT_EQ(commits, 3);

    // To the left, clamped to the box's range.
    sendMouse(*edit, QEvent::MouseButtonPress, 500);
    sendMouse(*edit, QEvent::MouseMove, 0, Qt::ShiftModifier);
    sendMouse(*edit, QEvent::MouseButtonRelease, 0);
    EXPECT_NEAR(box.value(), -95.96, 1e-9) << "4.04 − 500 × 0.2";

    // Focus going elsewhere mid-drag (Alt+Tab) ends it, keeping the value: its release may never come.
    sendMouse(*edit, QEvent::MouseButtonPress, 10);
    sendMouse(*edit, QEvent::MouseMove, 60);
    ASSERT_TRUE(scrub->dragging());
    QFocusEvent focusOut{QEvent::FocusOut, Qt::ActiveWindowFocusReason};
    QCoreApplication::sendEvent(edit, &focusOut);
    EXPECT_FALSE(scrub->dragging());
    EXPECT_EQ(commits, 5) << "the drag to the left, then this one";
    EXPECT_NEAR(box.value(), -94.96, 1e-9);

    // A click without moving is a click: no change, nothing committed.
    const int before = commits;
    sendMouse(*edit, QEvent::MouseButtonPress, 40);
    sendMouse(*edit, QEvent::MouseButtonRelease, 40);
    EXPECT_EQ(commits, before);
    EXPECT_NEAR(box.value(), -94.96, 1e-9);
}

// #262 T3: dragging the Inspector's position X moves the entity live (the dock isn't rebuilt under the mouse) and
// makes one undo step that goes back to where the drag began.
TEST_F(InspectorDockTest, InspectorScrubsPosition)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QString id = create(m_commands, u"Crate"_s);
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{id}}}));
    window.tick();
    const entt::entity crate = *m_world.scene().find(Meow2::EntityId{*Meow2::Uuid::parse(id.toStdString())});
    const auto x = [this, crate]
    {
        return m_world.scene().registry().get<Meow2::Scene::LocalTransform>(crate).value.position.x;
    };
    const qsizetype steps = m_history.undoLabels().size();
    auto* box = window.inspectorDock().findChild<QDoubleSpinBox*>(u"LocalTransform.position.0"_s);
    ASSERT_NE(box, nullptr);
    auto* edit = box->findChild<QLineEdit*>();
    ASSERT_NE(edit, nullptr);

    sendMouse(*edit, QEvent::MouseButtonPress, 10);
    sendMouse(*edit, QEvent::MouseMove, 60);
    EXPECT_FLOAT_EQ(x(), 1.0F) << "50 pixels × 0.02 m, live";
    window.tick();
    EXPECT_EQ(window.inspectorDock().findChild<QDoubleSpinBox*>(u"LocalTransform.position.0"_s), box)
        << "not rebuilt under the mouse";
    sendMouse(*edit, QEvent::MouseMove, 110);
    EXPECT_FLOAT_EQ(x(), 2.0F);
    EXPECT_EQ(m_history.undoLabels().size(), steps) << "no steps while dragging";
    sendMouse(*edit, QEvent::MouseButtonRelease, 110);
    ASSERT_EQ(m_history.undoLabels().size(), steps + 1) << "one step for the drag";
    EXPECT_EQ(m_history.undoLabels().front(), u"Set LocalTransform.position"_s);
    emit box->editingFinished(); // focus leaving afterwards records nothing more
    EXPECT_EQ(m_history.undoLabels().size(), steps + 1);

    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_FLOAT_EQ(x(), 0.0F) << "back to where the drag began";
    ASSERT_TRUE(m_commands.execute(u"edit.redo"));
    EXPECT_FLOAT_EQ(x(), 2.0F);
}

// Owner request: a field's name drags its number too (a vector's name all of them, an axis letter its own), showing the
// left-right cursor; a click goes to the number; Escape works wherever the focus is.
TEST_F(InspectorDockTest, NamesDragTheirNumbers)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QString id = create(m_commands, u"Crate"_s);
    ASSERT_TRUE(m_commands.execute(u"component.add", {{u"id"_s, id}, {u"component"_s, u"Light"_s}}));
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{id}}}));
    window.tick();
    const entt::entity crate = *m_world.scene().find(Meow2::EntityId{*Meow2::Uuid::parse(id.toStdString())});
    const auto transform = [this, crate]
    {
        return m_world.scene().registry().get<Meow2::Scene::LocalTransform>(crate).value;
    };
    const auto labelNamed = [&window](const QString& text) -> QLabel*
    {
        for (QLabel* label : window.inspectorDock().findChildren<QLabel*>())
        {
            if (label->text() == text)
            {
                return label;
            }
        }
        return nullptr;
    };
    const auto drag = [](QWidget& handle, int pixels)
    {
        sendMouse(handle, QEvent::MouseButtonPress, 10);
        sendMouse(handle, QEvent::MouseMove, 10 + pixels);
        sendMouse(handle, QEvent::MouseButtonRelease, 10 + pixels);
    };

    // A single number.
    QLabel* range = labelNamed(u"range"_s);
    ASSERT_NE(range, nullptr);
    EXPECT_EQ(range->cursor().shape(), Qt::SizeHorCursor);
    const float before = m_world.scene().registry().get<Meow2::Scene::Light>(crate).range;
    const qsizetype steps = m_history.undoLabels().size();
    drag(*range, 50);
    EXPECT_NEAR(m_world.scene().registry().get<Meow2::Scene::Light>(crate).range, before + 1.0F, 1e-4F);
    EXPECT_EQ(m_history.undoLabels().size(), steps + 1) << "one step";
    window.tick(); // the field is made anew under the same name...
    ASSERT_EQ(labelNamed(u"range"_s), range);
    drag(*range, 50); // ...which drags the new one
    EXPECT_NEAR(m_world.scene().registry().get<Meow2::Scene::Light>(crate).range, before + 2.0F, 1e-4F);

    // A vector's name moves every number by the same amount; the first letter only X.
    QLabel* scale = labelNamed(u"scale"_s);
    ASSERT_NE(scale, nullptr);
    drag(*scale, 50);
    EXPECT_FLOAT_EQ(transform().scale.x, 2.0F);
    EXPECT_FLOAT_EQ(transform().scale.y, 2.0F);
    EXPECT_FLOAT_EQ(transform().scale.z, 2.0F);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_FLOAT_EQ(transform().scale.y, 1.0F);
    window.tick();
    QLabel* letter = labelNamed(u"X"_s);
    ASSERT_NE(letter, nullptr);
    const Meow2::Math::Vec3 start = transform().position;
    drag(*letter, 100);
    EXPECT_FLOAT_EQ(transform().position.x, start.x + 2.0F);
    EXPECT_FLOAT_EQ(transform().position.y, start.y);

    // Escape, sent to something else that has the focus: back to the start, nothing recorded.
    window.tick();
    const qsizetype recorded = m_history.undoLabels().size();
    sendMouse(*scale, QEvent::MouseButtonPress, 10);
    sendMouse(*scale, QEvent::MouseMove, 60);
    EXPECT_FLOAT_EQ(transform().scale.z, 2.0F);
    QKeyEvent escape{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
    QCoreApplication::sendEvent(&window, &escape);
    EXPECT_FLOAT_EQ(transform().scale.z, 1.0F);
    sendMouse(*scale, QEvent::MouseButtonRelease, 60);
    EXPECT_EQ(m_history.undoLabels().size(), recorded);
    EXPECT_EQ(QApplication::overrideCursor(), nullptr) << "the cursor is back";

    // A click changes nothing.
    drag(*scale, 0);
    EXPECT_FLOAT_EQ(transform().scale.x, 1.0F);
    EXPECT_EQ(m_history.undoLabels().size(), recorded);

    // Names of other fields aren't handles.
    QLabel* type = labelNamed(u"type"_s);
    ASSERT_NE(type, nullptr);
    EXPECT_NE(type->cursor().shape(), Qt::SizeHorCursor);
}

// #278 T14: the Script component's properties show each script's properties with their defaults; an edit becomes a
//           "name=value" entry (shown bold, with a reset button), the reset removes it, and flags are check boxes.
TEST_F(InspectorDockTest, ScriptProperties)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without Lua (MEOW2_SCRIPTING_LUA)";
    }
    Meow2::Editor::AssetCommands assets{{.commands = m_commands,
                                         .document = *m_document,
                                         .assets = m_assets,
                                         .world = m_world,
                                         .jobs = m_jobs,
                                         .log = m_log}};
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    ASSERT_TRUE(m_commands.execute(u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}}));
    const QString script = m_commands.execute(u"script.create", {{u"path"_s, u"Assets/Walker.lua"_s}})
                               .value()
                               .toObject()
                               .value(u"id")
                               .toString();
    {
        std::ofstream file(m_project / "Assets" / "Walker.lua", std::ios::binary | std::ios::trunc);
        file << "return { speed = 2, running = false }";
    }
    const QString id = create(m_commands, u"Walker"_s);
    ASSERT_TRUE(m_commands.execute(u"component.add", {{u"id"_s, id}, {u"component"_s, u"Script"_s}}));
    ASSERT_TRUE(m_commands.execute(
        u"component.setField",
        {{u"id"_s, id}, {u"component"_s, u"Script"_s}, {u"field"_s, u"scripts"_s}, {u"value"_s, QJsonArray{script}}}));
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{id}}}));
    window.tick();
    const entt::entity walker = *m_world.scene().find(Meow2::EntityId{*Meow2::Uuid::parse(id.toStdString())});
    const auto properties = [&]
    {
        return m_world.scene().registry().get<Meow2::Scripting::Script>(walker).properties;
    };

    auto* speed = window.inspectorDock().findChild<QLineEdit*>(u"Script.properties.speed"_s);
    ASSERT_NE(speed, nullptr);
    EXPECT_EQ(speed->text(), u"2"_s) << "the default";
    EXPECT_EQ(window.inspectorDock().findChild<QToolButton*>(u"Script.properties.speed.Reset"_s), nullptr);
    // Dragged by its name: whole numbers for a whole default, one step, and Escape leaves no override behind.
    QLabel* name = nullptr;
    for (QLabel* label : window.inspectorDock().findChildren<QLabel*>())
    {
        name = label->text() == u"speed"_s ? label : name;
    }
    ASSERT_NE(name, nullptr);
    sendMouse(*name, QEvent::MouseButtonPress, 10);
    sendMouse(*name, QEvent::MouseMove, 40);
    EXPECT_EQ(properties(), std::vector<std::string>{"speed=5"}) << "live: 30 pixels, one per 10";
    QKeyEvent escape{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
    QCoreApplication::sendEvent(name, &escape);
    EXPECT_TRUE(properties().empty());
    sendMouse(*name, QEvent::MouseButtonPress, 10);
    sendMouse(*name, QEvent::MouseMove, 40);
    sendMouse(*name, QEvent::MouseButtonRelease, 40);
    EXPECT_EQ(properties(), std::vector<std::string>{"speed=5"});
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_TRUE(properties().empty());

    speed->setText(u"5.5"_s);
    emit speed->editingFinished();
    EXPECT_EQ(properties(), std::vector<std::string>{"speed=5.5"});

    window.tick();
    auto* running = window.inspectorDock().findChild<QCheckBox*>(u"Script.properties.running"_s);
    ASSERT_NE(running, nullptr);
    EXPECT_FALSE(running->isChecked());
    running->setChecked(true);
    EXPECT_EQ(properties(), (std::vector<std::string>{"speed=5.5", "running=true"}));

    window.tick();
    speed = window.inspectorDock().findChild<QLineEdit*>(u"Script.properties.speed"_s);
    ASSERT_NE(speed, nullptr);
    EXPECT_EQ(speed->text(), u"5.5"_s) << "the override";
    auto* reset = window.inspectorDock().findChild<QToolButton*>(u"Script.properties.speed.Reset"_s);
    ASSERT_NE(reset, nullptr);
    reset->click();
    EXPECT_EQ(properties(), std::vector<std::string>{"running=true"});
    EXPECT_TRUE(m_history.undo());
    EXPECT_EQ(properties(), (std::vector<std::string>{"speed=5.5", "running=true"})) << "edits are undoable";
}

// #343: a script's property that holds an ID shows the asset's name, an empty one offers assets by name, and what's
// gone
//       says so instead of showing its ID.
TEST_F(InspectorDockTest, ScriptPropertiesNameAssets)
{
    if (!Meow2::Scripting::scriptLanguageAvailable(Meow2::Scripting::ScriptLanguage::Lua))
    {
        GTEST_SKIP() << "built without Lua (MEOW2_SCRIPTING_LUA)";
    }
    Meow2::Editor::AssetCommands assets{{.commands = m_commands,
                                         .document = *m_document,
                                         .assets = m_assets,
                                         .world = m_world,
                                         .jobs = m_jobs,
                                         .log = m_log}};
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    ASSERT_TRUE(m_commands.execute(u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}}));
    const auto text = [this](const QString& command, const QJsonObject& parameters, const QString& key)
    {
        const Meow2::Result<QJsonValue> ran = m_commands.execute(command, parameters);
        EXPECT_TRUE(ran) << command.toStdString() << ": " << (ran ? std::string{} : ran.error().message);
        return ran ? ran->toObject().value(key).toString() : QString{};
    };
    const QString script = text(u"script.create"_s, {{u"path"_s, u"Assets/Launcher.lua"_s}}, u"id"_s);
    {
        std::ofstream file(m_project / "Assets" / "Launcher.lua", std::ios::binary | std::ios::trunc);
        file << "return { prefab = '' }";
    }
    std::filesystem::create_directories(m_project / "Assets" / "Prefabs");
    std::array<QString, 2> prefabs;
    for (std::size_t i = 0; i < prefabs.size(); ++i)
    {
        const QString name = i == 0 ? u"Missile"_s : u"Rocket"_s;
        std::ofstream(m_project / "Assets" / "Prefabs" / (name.toStdString() + ".m2prefab")) << "x";
        const auto path = m_document->virtualPath(u"Assets/Prefabs/"_s + name + u".m2prefab"_s, {".m2prefab"});
        ASSERT_TRUE(path) << path.error().message;
        const auto id = m_assets.importSource(*path);
        ASSERT_TRUE(id) << id.error().message;
        prefabs[i] = QString::fromStdString(id->uuid().toString());
    }
    const QString id = create(m_commands, u"Turret"_s);
    ASSERT_TRUE(m_commands.execute(u"component.add", {{u"id"_s, id}, {u"component"_s, u"Script"_s}}));
    const auto setField = [&](const QString& field, const QString& value)
    {
        return m_commands
            .execute(
                u"component.setField",
                {{u"id"_s, id}, {u"component"_s, u"Script"_s}, {u"field"_s, field}, {u"value"_s, QJsonArray{value}}})
            .has_value();
    };
    ASSERT_TRUE(setField(u"scripts"_s, script));
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{id}}}));
    window.tick();
    auto& dock = window.inspectorDock();
    const auto properties = [&]
    {
        const entt::entity turret = *m_world.scene().find(Meow2::EntityId{*Meow2::Uuid::parse(id.toStdString())});
        return m_world.scene().registry().get<Meow2::Scripting::Script>(turret).properties;
    };

    // The list of scripts: the script by name and a row to add another, with scripts to pick from, not materials.
    auto* listed = dock.findChild<QComboBox*>(u"Script.scripts.0"_s);
    ASSERT_NE(listed, nullptr);
    EXPECT_TRUE(listed->currentText().endsWith(u"Launcher.lua"_s)) << listed->currentText().toStdString();
    auto* adds = dock.findChild<QComboBox*>(u"Script.scripts.1"_s);
    ASSERT_NE(adds, nullptr);
    EXPECT_EQ(adds->currentText(), u"(add…)"_s);
    EXPECT_EQ(adds->count(), 2) << "the one script";

    // Empty: text, with a menu of the project's assets.
    ASSERT_NE(dock.findChild<QLineEdit*>(u"Script.properties.prefab"_s), nullptr);
    auto* pick = dock.findChild<QToolButton*>(u"Script.properties.prefab.Pick"_s);
    ASSERT_NE(pick, nullptr);
    emit pick->menu()->aboutToShow();
    QAction* missile = nullptr;
    for (QAction* group : pick->menu()->actions())
    {
        for (QAction* asset : group->menu() != nullptr ? group->menu()->actions() : QList<QAction*>{})
        {
            missile = asset->text().endsWith(u"Missile.m2prefab"_s) ? asset : missile;
        }
    }
    ASSERT_NE(missile, nullptr);
    missile->trigger();
    EXPECT_EQ(properties(), std::vector<std::string>{"prefab=" + prefabs[0].toStdString()}) << "the file keeps the ID";

    // Set: a drop-down of prefabs by name.
    window.tick();
    auto* box = dock.findChild<QComboBox*>(u"Script.properties.prefab"_s);
    ASSERT_NE(box, nullptr);
    EXPECT_TRUE(box->currentText().endsWith(u"Missile.m2prefab"_s)) << box->currentText().toStdString();
    const int rocket = box->findData(prefabs[1]);
    ASSERT_GE(rocket, 0);
    EXPECT_EQ(box->count(), 3) << "(none) and the two prefabs, not the script";
    box->setCurrentIndex(rocket);
    emit box->activated(rocket);
    EXPECT_EQ(properties(), std::vector<std::string>{"prefab=" + prefabs[1].toStdString()});

    // Gone: no ID on screen, only in the tooltip.
    const QString gone = QString::fromStdString(m_ids.next<Meow2::IdKind::Asset>().uuid().toString());
    ASSERT_TRUE(setField(u"properties"_s, u"prefab="_s + gone));
    window.tick();
    box = dock.findChild<QComboBox*>(u"Script.properties.prefab"_s);
    ASSERT_NE(box, nullptr);
    EXPECT_EQ(box->currentText(), u"(missing asset)"_s);
    EXPECT_TRUE(box->toolTip().contains(gone));
}

// #343: entities that share a name are told apart by their parent, or by a number: never by a piece of an ID.
TEST_F(InspectorDockTest, RepeatedNamesStayReadable)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QString left = create(m_commands, u"Left"_s);
    const QString right = create(m_commands, u"Right"_s);
    for (const QString& parent : {left, right})
    {
        const QString muzzle = create(m_commands, u"Muzzle"_s);
        ASSERT_TRUE(m_commands.execute(u"entity.setParent", {{u"id"_s, muzzle}, {u"parent"_s, parent}}));
    }
    create(m_commands, u"Crate"_s);
    create(m_commands, u"Crate"_s);
    const QString child = create(m_commands, u"Child"_s);
    ASSERT_TRUE(m_commands.execute(u"entity.setParent", {{u"id"_s, child}, {u"parent"_s, left}}));
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{child}}}));
    window.tick();
    auto* box = window.inspectorDock().findChild<QComboBox*>(u"Parent.entity"_s);
    ASSERT_NE(box, nullptr);
    EXPECT_EQ(box->currentText(), u"Left"_s);
    for (const QString& name : {u"Left / Muzzle"_s, u"Right / Muzzle"_s, u"Crate (1)"_s, u"Crate (2)"_s})
    {
        EXPECT_GE(box->findText(name), 0) << name.toStdString();
    }
}

// #282 T16: an asset field lists the project's assets of its kind by path: an AudioSource's sound offers the sounds,
//           not the meshes or the scripts, and picking one sets the field to its ID.
TEST_F(InspectorDockTest, AssetPickersByKind)
{
    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    m_world.update(nullptr);
    Meow2::Editor::AssetCommands assets{{.commands = m_commands,
                                         .document = *m_document,
                                         .assets = m_assets,
                                         .world = m_world,
                                         .jobs = m_jobs,
                                         .log = m_log,
                                         .audio = m_audio.get(),
                                         .sounds = m_sounds.get()}};
    std::filesystem::create_directories(m_project / "Assets" / "Sounds");
    Meow2::Tests::writeTestWav(m_project / "Assets" / "Sounds" / "Step.wav", 4800);
    Meow2::Tests::writeTestWav(m_project / "Assets" / "Sounds" / "Hum.wav", 4800);
    const auto idOf = [this](const QString& path)
    {
        return m_commands.execute(u"sound.info", {{u"sound"_s, path}}).value().toObject().value(u"id").toString();
    };
    const QString step = idOf(u"Assets/Sounds/Step.wav"_s);
    ASSERT_FALSE(step.isEmpty());
    ASSERT_FALSE(idOf(u"Assets/Sounds/Hum.wav"_s).isEmpty());
    ASSERT_TRUE(m_commands.execute(u"project.setScriptLanguage", {{u"language"_s, u"lua"_s}}));
    ASSERT_TRUE(m_commands.execute(u"script.create", {{u"path"_s, u"Assets/Noise.lua"_s}}));

    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QString speaker = create(m_commands, u"Speaker"_s);
    ASSERT_TRUE(m_commands.execute(u"component.add", {{u"id"_s, speaker}, {u"component"_s, u"AudioSource"_s}}));
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{speaker}}}));
    window.tick();

    auto* sound = window.inspectorDock().findChild<QComboBox*>(u"AudioSource.sound"_s);
    ASSERT_NE(sound, nullptr) << "a drop-down, not a text box";
    EXPECT_EQ(sound->currentText(), u"(none)"_s);
    ASSERT_EQ(sound->count(), 3) << "(none) and the two sounds";
    EXPECT_EQ(sound->itemText(1), u"Assets/Sounds/Hum.wav"_s) << "sorted by path";
    EXPECT_EQ(sound->itemText(2), u"Assets/Sounds/Step.wav"_s);
    EXPECT_EQ(sound->findText(u"Test scene: ground"_s), -1) << "not the meshes";
    EXPECT_EQ(sound->findText(u"Assets/Noise.lua"_s), -1) << "not the scripts";

    sound->setCurrentIndex(2);
    emit sound->activated(2);
    const Meow2::Result<Meow2::Uuid> uuid = Meow2::Uuid::parse(speaker.toStdString());
    ASSERT_TRUE(uuid);
    const entt::entity entity = m_world.scene().find(Meow2::EntityId{*uuid}).value_or(entt::entity{entt::null});
    ASSERT_TRUE(entity != entt::null);
    EXPECT_EQ(QString::fromStdString(
                  m_world.scene().registry().get<Meow2::Audio::AudioSource>(entity).sound.uuid().toString()),
              step);
}

// #288 T9: a UI element's UiRect card has the anchor presets (a canvas's doesn't); choosing one in the grid runs
//          ui.anchorPreset; the toolbar's UI button and viewport.focus on an element turn on the UI view.
TEST_F(InspectorDockTest, AnchorPresetsAndUiView)
{
    Meow2::Editor::EditorMainWindow window{windowDeps()};
    const QJsonObject made = ok(m_commands, u"ui.create", {{u"kind"_s, u"image"_s}});
    const QString id = made.value(u"id").toString();
    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{id}}}));
    window.tick();
    auto* presets = dynamic_cast<Meow2::Editor::AnchorPresetButton*>(
        window.inspectorDock().findChild<QToolButton*>(u"AnchorPresets"_s));
    ASSERT_NE(presets, nullptr);
    EXPECT_TRUE(presets->toolTip().contains(u"center middle"_s)) << presets->toolTip().toStdString();
    EXPECT_EQ(Meow2::Editor::AnchorPresetButton::columnOf(0.0F, 1.0F), u"stretch"_s);
    EXPECT_EQ(Meow2::Editor::AnchorPresetButton::rowOf(1.0F, 1.0F), u"top"_s);
    EXPECT_TRUE(Meow2::Editor::AnchorPresetButton::columnOf(0.2F, 0.2F).isEmpty()) << "custom";

    presets->click();
    ASSERT_NE(presets->popup(), nullptr);
    auto* leftTop = presets->popup()->findChild<QToolButton*>(u"Anchor.left.top"_s);
    ASSERT_NE(leftTop, nullptr);
    leftTop->click();
    const entt::entity image = entityOf(m_world, id);
    EXPECT_FLOAT_EQ(m_world.scene().registry().get<Meow2::GameUi::UiRect>(image).anchorMinX, 0.0F);
    EXPECT_FLOAT_EQ(m_world.scene().registry().get<Meow2::GameUi::UiRect>(image).anchorMinY, 1.0F);
    window.tick();
    presets = dynamic_cast<Meow2::Editor::AnchorPresetButton*>(
        window.inspectorDock().findChild<QToolButton*>(u"AnchorPresets"_s));
    ASSERT_NE(presets, nullptr);
    EXPECT_TRUE(presets->toolTip().contains(u"left top"_s));

    ASSERT_TRUE(m_commands.execute(u"selection.set", {{u"ids"_s, QJsonArray{made.value(u"canvas").toString()}}}));
    window.tick();
    EXPECT_EQ(dynamic_cast<Meow2::Editor::AnchorPresetButton*>(
                  window.inspectorDock().findChild<QToolButton*>(u"AnchorPresets"_s)),
              nullptr)
        << "a canvas is the screen: no anchors";

    auto* uiView = window.findChild<QAction*>(u"UiViewAction"_s);
    ASSERT_NE(uiView, nullptr);
    EXPECT_FALSE(ok(m_commands, u"viewport.info").value(u"uiView").toBool());
    uiView->trigger();
    EXPECT_TRUE(ok(m_commands, u"viewport.info").value(u"uiView").toBool());
    const QString box = create(m_commands, u"Box"_s);
    ok(m_commands, u"viewport.focus", {{u"id"_s, box}});
    EXPECT_FALSE(ok(m_commands, u"viewport.info").value(u"uiView").toBool()) << "framing a 3D entity leaves it";
    ok(m_commands, u"viewport.focus", {{u"id"_s, id}});
    EXPECT_TRUE(ok(m_commands, u"viewport.info").value(u"uiView").toBool()) << "framing an element enters it";
    window.tick();
    EXPECT_TRUE(uiView->isChecked());
}
