/// @file
/// @brief Tests for the behaviour tree window and its graph (#327, T6-T9): offscreen, no GPU.

#include "Editing/AssetCommands.h"
#include "Editing/PlayMode.h"
#include "EditorTestRig.h"
#include "Panels/BehaviorGraphView.h"
#include "Panels/BehaviorTreeDock.h"

#include <Meow2/Physics/PhysicsLibrary.h>

#include <filesystem>
#include <fstream>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QTableWidget>
#include <QWheelEvent>

namespace
{
using namespace Qt::StringLiterals;
using namespace Meow2::Editor;
using Meow2::Ai::NodeKind;
using Meow2::Ai::NodeStatus;

/// @brief Sends a mouse event, in the widget's pixels.
void mouse(QWidget& widget, QEvent::Type type, QPointF at, Qt::MouseButton button = Qt::LeftButton,
           Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    const Qt::MouseButtons held = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MouseButtons(button);
    QMouseEvent event(type, at, widget.mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : button, held,
                      modifiers);
    QApplication::sendEvent(&widget, &event);
}

/// @brief Presses, moves and releases.
void drag(QWidget& widget, QPointF from, QPointF to, Qt::MouseButton button = Qt::LeftButton)
{
    mouse(widget, QEvent::MouseButtonPress, from, button);
    mouse(widget, QEvent::MouseMove, (from + to) * 0.5, button);
    mouse(widget, QEvent::MouseMove, to, button);
    mouse(widget, QEvent::MouseButtonRelease, to, button);
}

/// @brief Presses and releases at one place.
void click(QWidget& widget, QPointF at, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    mouse(widget, QEvent::MouseButtonPress, at, Qt::LeftButton, modifiers);
    mouse(widget, QEvent::MouseButtonRelease, at, Qt::LeftButton, modifiers);
}

/// @brief Presses a key.
void press(QWidget& widget, Qt::Key key)
{
    QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier);
    QApplication::sendEvent(&widget, &event);
}

/// @brief A selector (1) with a condition (2), a sequence (3) and, under it, a wait (4).
std::vector<BehaviorGraphNode> fourNodes()
{
    return {{.id = 1, .title = u"Selector"_s, .position = {0, 0}, .children = {2, 3}, .root = true},
            {.id = 2, .kind = NodeKind::Condition, .title = u"tired is set"_s, .position = {-260, -60}},
            {.id = 3, .kind = NodeKind::Sequence, .title = u"Sequence"_s, .position = {-260, 60}, .children = {4}},
            {.id = 4, .kind = NodeKind::Wait, .title = u"Wait"_s, .position = {-520, 60}}};
}

/// @brief What a graph asked for.
class BehaviorGraphViewTest : public Meow2::Tests::QtTest
{
protected:
    BehaviorGraphViewTest()
    {
        m_view.resize(1000, 500);
        m_view.setNodes(fourNodes());
        m_view.show();
    }

    /// @brief The middle of a node, in the widget.
    QPointF middle(QPointF position)
    {
        return m_view.toWidget(position +
                               QPointF(BehaviorGraphView::c_nodeWidth, BehaviorGraphView::c_nodeHeight) * 0.5);
    }

    /// @brief A node's pin: at its left (children) or right (parents).
    QPointF pin(QPointF position, bool left)
    {
        return m_view.toWidget(
            position + QPointF(left ? 0.0 : BehaviorGraphView::c_nodeWidth, BehaviorGraphView::c_nodeHeight * 0.5));
    }

    std::map<int, QPointF> m_moved;
    std::vector<BehaviorLink> m_connected;
    std::vector<BehaviorLink> m_disconnected;
    std::vector<int> m_removed;
    std::vector<BehaviorLink> m_menus;
    int m_opened = 0;
    int m_selects = 0;
    BehaviorGraphView m_view{{.move = [this](const std::map<int, QPointF>& places) { m_moved = places; },
                              .connect = [this](int a, int b) { m_connected.emplace_back(a, b); },
                              .disconnect = [this](int a, int b) { m_disconnected.emplace_back(a, b); },
                              .remove = [this](const std::vector<int>& nodes) { m_removed = nodes; },
                              .menu = [this](QPoint, QPointF, BehaviorLink from) { m_menus.push_back(from); },
                              .open = [this](int node) { m_opened = node; },
                              .select =
                                  [this]
                              {
                                  ++m_selects;
                              }}};
};

/// @brief The window on a tree in the project: a selector (1) over a condition (2) and a wait (3).
class BehaviorTreeDockTest : public Meow2::Tests::EditorTest
{
protected:
    BehaviorTreeDockTest()
    {
        std::filesystem::create_directories(m_project / "Assets");
        m_id = ok(u"behaviorTree.create", {{u"path"_s, m_path}}).value(u"id").toString();
        ok(u"behaviorTree.set",
           {{u"behaviorTree"_s, m_path},
            {u"keys"_s, QJsonArray{QJsonObject{{u"name"_s, u"tired"_s}, {u"type"_s, u"bool"_s}}}},
            {u"nodes"_s,
             QJsonArray{QJsonObject{{u"id"_s, 1}, {u"kind"_s, u"selector"_s}, {u"children"_s, QJsonArray{2, 3}}},
                        QJsonObject{{u"id"_s, 2}, {u"kind"_s, u"condition"_s}, {u"key"_s, u"tired"_s}},
                        QJsonObject{{u"id"_s, 3}, {u"kind"_s, u"wait"_s}, {u"seconds"_s, 100}}}}});
    }

    /// @brief Runs a command that must succeed.
    QJsonObject ok(QStringView name, const QJsonObject& parameters = {})
    {
        const Meow2::Result<QJsonValue> ran = m_commands.execute(name, parameters);
        EXPECT_TRUE(ran) << name.toString().toStdString() << ": " << (ran ? "" : ran.error().message);
        return ran ? ran->toObject() : QJsonObject{};
    }

    /// @brief The tree's node as its file says, or an empty object.
    QJsonObject node(int id)
    {
        for (const QJsonValue& one : ok(u"behaviorTree.info", {{u"behaviorTree"_s, m_path}}).value(u"nodes").toArray())
        {
            if (one[u"id"].toInt() == id)
            {
                return one.toObject();
            }
        }
        return {};
    }

    /// @brief The tree's blackboard keys.
    QJsonArray keys()
    {
        return ok(u"behaviorTree.info", {{u"behaviorTree"_s, m_path}}).value(u"keys").toArray();
    }

    /// @brief A widget of the window.
    template <typename Widget>
    static Widget& child(BehaviorTreeDock& dock, const QString& name)
    {
        return *dock.findChild<Widget*>(name);
    }

    /// @brief Types into a field and leaves it.
    static void type(QLineEdit& edit, const QString& text)
    {
        edit.setText(text);
        emit edit.editingFinished();
    }

    /// @brief Picks an entry of a list, as a user does.
    static void pick(QComboBox& box, int index)
    {
        box.setCurrentIndex(index);
        emit box.activated(index);
    }

    /// @brief The window, shown.
    std::unique_ptr<BehaviorTreeDock> open()
    {
        auto dock = std::make_unique<BehaviorTreeDock>(
            m_commands, m_path, [this] { return m_assetCommands.revision(); }, m_log);
        dock->setAttribute(Qt::WA_DeleteOnClose, false); // the test owns it
        dock->resize(1100, 700);
        dock->show();
        return dock;
    }

    QString m_path = u"Assets/Idle.m2tree"_s;
    QString m_id;
    AssetCommands m_assetCommands{{.commands = m_commands,
                                   .document = *m_document,
                                   .assets = m_assets,
                                   .world = m_world,
                                   .jobs = m_jobs,
                                   .log = m_log}};
};
} // namespace

// #327 T6: the mouse and keys edit the graph: only drops and finished lines are reported.
TEST_F(BehaviorGraphViewTest, MouseEdits)
{
    const QPointF wait{-520, 60};
    const QPointF condition{-260, -60};
    // A drag: nothing until the drop, then where it is in the graph.
    const QPointF from = middle(wait);
    const double zoom = m_view.toWidget({1, 0}).x() - m_view.toWidget({0, 0}).x();
    mouse(m_view, QEvent::MouseButtonPress, from);
    EXPECT_EQ(m_view.selection(), (std::set<int>{4}));
    mouse(m_view, QEvent::MouseMove, from + QPointF(0, 50) * zoom);
    EXPECT_TRUE(m_moved.empty());
    mouse(m_view, QEvent::MouseButtonRelease, from + QPointF(0, 50) * zoom);
    ASSERT_TRUE(m_moved.contains(4));
    EXPECT_NEAR(m_moved.at(4).y(), 110, 1.0);
    m_moved.clear();
    click(m_view, from);
    EXPECT_TRUE(m_moved.empty()) << "a click moves nothing";

    // Lines: from a parent's left pin to a child, from a child's right pin to a parent, and onto nothing.
    drag(m_view, pin({-260, 60}, true), middle(condition));
    drag(m_view, pin(wait, false), middle({0, 0}));
    ASSERT_EQ(m_connected.size(), 2U);
    EXPECT_EQ(m_connected[0], (BehaviorLink{3, 2}));
    EXPECT_EQ(m_connected[1], (BehaviorLink{1, 4}));
    drag(m_view, pin({0, 0}, true), m_view.toWidget({-60, 160}));
    drag(m_view, pin(wait, false), m_view.toWidget({-300, 160}));
    ASSERT_EQ(m_menus.size(), 2U);
    EXPECT_EQ(m_menus[0], (BehaviorLink{1, 0}));
    EXPECT_EQ(m_menus[1], (BehaviorLink{0, 4}));

    // A link, clicked halfway, and Delete; then nodes and Delete.
    click(m_view, (pin(wait, false) + pin({-260, 60}, true)) * 0.5);
    press(m_view, Qt::Key_Delete);
    ASSERT_EQ(m_disconnected.size(), 1U);
    EXPECT_EQ(m_disconnected[0], (BehaviorLink{3, 4}));
    EXPECT_TRUE(m_removed.empty());
    click(m_view, middle(condition));
    click(m_view, middle(wait), Qt::ControlModifier);
    press(m_view, Qt::Key_Delete);
    EXPECT_EQ(m_removed, (std::vector<int>{2, 4}));

    // A box around the two at the left; the main window's Delete shortcut doesn't get the key.
    drag(m_view, m_view.toWidget({-540, 140}), m_view.toWidget({-200, 40}));
    EXPECT_EQ(m_view.selection(), (std::set<int>{3, 4}));
    QKeyEvent shortcut(QEvent::ShortcutOverride, Qt::Key_Delete, Qt::NoModifier);
    shortcut.ignore();
    QApplication::sendEvent(&m_view, &shortcut);
    EXPECT_TRUE(shortcut.isAccepted());

    // The view: the right button pans or, without moving, asks for the menu; the wheel keeps what's under it.
    m_menus.clear();
    const QPointF before = m_view.toWidget({0, 0});
    drag(m_view, {500, 400}, {540, 380}, Qt::RightButton);
    EXPECT_EQ(m_view.toWidget({0, 0}), before + QPointF(40, -20));
    EXPECT_TRUE(m_menus.empty());
    mouse(m_view, QEvent::MouseButtonPress, middle(wait), Qt::RightButton);
    mouse(m_view, QEvent::MouseButtonRelease, middle(wait), Qt::RightButton);
    EXPECT_EQ(m_menus.size(), 1U);
    const QPointF under = m_view.toGraph({300, 200});
    QWheelEvent wheel({300, 200}, m_view.mapToGlobal(QPointF(300, 200)), {}, {0, 240}, Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    QApplication::sendEvent(&m_view, &wheel);
    EXPECT_NEAR(m_view.toWidget(under).x(), 300, 0.01);
    EXPECT_NEAR(m_view.toWidget(under).y(), 200, 0.01);
    mouse(m_view, QEvent::MouseButtonDblClick, middle(wait));
    mouse(m_view, QEvent::MouseButtonRelease, middle(wait));
    EXPECT_EQ(m_opened, 4);

    // The tree changing under a drag lets go of it.
    mouse(m_view, QEvent::MouseButtonPress, middle(wait));
    m_view.setNodes({fourNodes().front()});
    mouse(m_view, QEvent::MouseMove, {10, 10});
    mouse(m_view, QEvent::MouseButtonRelease, {10, 10});
    EXPECT_TRUE(m_view.selection().empty());
    EXPECT_TRUE(m_moved.empty());
}

// #327 T7: running branches are lit, ended ones show their result and fade, those that never ran are grey.
TEST_F(BehaviorGraphViewTest, LightsUpBranches)
{
    const QColor grey = behaviorStatusColor(NodeStatus::Inactive);
    EXPECT_EQ(m_view.nodeColor(1), grey);
    BehaviorGraphState state{.now = 10.0,
                             .nodes = {{1, {NodeStatus::Running, 10.0}},
                                       {2, {NodeStatus::Failure, 10.0}},
                                       {3, {NodeStatus::Running, 10.0}},
                                       {4, {NodeStatus::Success, 10.0}}},
                             .links = {{{1, 2}, {NodeStatus::Failure, 10.0}}, {{1, 3}, {NodeStatus::Running, 10.0}}}};
    m_view.setState(state);
    EXPECT_EQ(m_view.nodeColor(1), behaviorStatusColor(NodeStatus::Running));
    EXPECT_EQ(m_view.nodeColor(2), behaviorStatusColor(NodeStatus::Failure));
    EXPECT_EQ(m_view.nodeColor(4), behaviorStatusColor(NodeStatus::Success));
    EXPECT_EQ(m_view.linkColor({1, 3}), behaviorStatusColor(NodeStatus::Running));
    EXPECT_EQ(m_view.linkColor({3, 4}), grey);

    // Drawn: the running link's middle is blue, on both sides of it the background.
    const QPointF middleOfLink = (pin({0, 0}, true) + pin({-260, 60}, false)) * 0.5;
    const QImage picture = m_view.grab().toImage();
    const double scale = picture.devicePixelRatio();
    const auto at = [&](QPointF place)
    {
        return picture.pixelColor((place * scale).toPoint());
    };
    EXPECT_GT(at(middleOfLink).blue(), 200);
    EXPECT_LT(at(middleOfLink).red(), 120);
    EXPECT_LT(at(middleOfLink + QPointF(0, 60)).blue(), 40);

    state.now = 10.5;
    m_view.setState(state);
    const QColor fading = m_view.nodeColor(2);
    EXPECT_LT(fading.red(), behaviorStatusColor(NodeStatus::Failure).red());
    state.now = 60.0;
    m_view.setState(state);
    const QColor rest = m_view.nodeColor(2);
    EXPECT_LT(rest.red(), fading.red());
    EXPECT_GT(rest.red(), grey.red()) << "its last result can still be told";
    EXPECT_EQ(m_view.nodeColor(1), behaviorStatusColor(NodeStatus::Running)) << "running never fades";
    m_view.setState(std::nullopt);
    EXPECT_EQ(m_view.nodeColor(1), grey);
}

// #327 T8: the window changes nodes and keys through commands, each an undo step, and follows changes from elsewhere.
TEST_F(BehaviorTreeDockTest, EditsNodesAndKeys)
{
    for (const auto& [text, value] :
         {std::pair{u"true"_s, QJsonValue{true}}, std::pair{u"2.5"_s, QJsonValue{2.5}},
          std::pair{u"1, 2, 3"_s, QJsonValue{QJsonArray{1, 2, 3}}}, std::pair{u"$home"_s, QJsonValue{u"$home"_s}},
          std::pair{u"Hello, you"_s, QJsonValue{u"Hello, you"_s}}, std::pair{u"\"5\""_s, QJsonValue{u"5"_s}},
          std::pair{QString{}, QJsonValue{QJsonValue::Null}}})
    {
        EXPECT_EQ(behaviorValueOf(text), value) << text.toStdString();
        EXPECT_EQ(behaviorValueText(value), text) << text.toStdString();
    }

    const std::unique_ptr<BehaviorTreeDock> dock = open();
    BehaviorGraphView& graph = dock->graph();
    ASSERT_EQ(graph.nodes().size(), 3U);
    EXPECT_EQ(graph.nodes()[1].title, u"tired is set"_s);
    EXPECT_LT(graph.nodes()[1].position.x(), graph.nodes()[0].position.x()) << "without places it's arranged";
    EXPECT_FALSE(node(2).contains(u"position")) << "showing it changes nothing";

    // Fields.
    graph.select({3});
    EXPECT_FALSE(child<QLineEdit>(*dock, u"Function"_s).isVisible());
    type(child<QLineEdit>(*dock, u"Comment"_s), u"Rest a bit"_s);
    EXPECT_EQ(node(3).value(u"comment").toString(), u"Rest a bit"_s);
    EXPECT_EQ(graph.nodes()[2].comment, u"Rest a bit"_s);
    QComboBox& kind = child<QComboBox>(*dock, u"Kind"_s);
    pick(kind, kind.findData(u"action"_s));
    EXPECT_FALSE(node(3).contains(u"seconds"));
    QLineEdit& function = child<QLineEdit>(*dock, u"Function"_s);
    EXPECT_TRUE(function.isVisible());
    type(function, u"walk"_s);
    QTableWidget& arguments = child<QTableWidget>(*dock, u"Arguments"_s);
    ASSERT_EQ(arguments.rowCount(), 1);
    arguments.item(0, 0)->setText(u"speed"_s);
    QApplication::processEvents();
    arguments.item(0, 1)->setText(u"2.5"_s);
    QApplication::processEvents();
    EXPECT_EQ(node(3).value(u"arguments").toObject(), (QJsonObject{{u"speed"_s, 2.5}}));
    EXPECT_EQ(arguments.rowCount(), 2) << "a row for the next";
    arguments.item(0, 1)->setText(u"4"_s);
    graph.select({2}); // before the event loop runs again, as a click in the graph does
    QApplication::processEvents();
    EXPECT_EQ(node(3).value(u"arguments").toObject(), (QJsonObject{{u"speed"_s, 4}})) << "typed values aren't lost";
    EXPECT_FALSE(node(2).contains(u"arguments"));

    // A condition compares a key, or asks a script.
    graph.select({2});
    QComboBox& compare = child<QComboBox>(*dock, u"Compare"_s);
    EXPECT_FALSE(child<QLineEdit>(*dock, u"Value"_s).isVisible());
    pick(compare, compare.findData(u"=="_s));
    type(child<QLineEdit>(*dock, u"Value"_s), u"true"_s);
    EXPECT_EQ(node(2).value(u"value"), QJsonValue{true});
    child<QCheckBox>(*dock, u"Once"_s).click();
    EXPECT_TRUE(node(2).value(u"once").toBool());
    type(child<QLineEdit>(*dock, u"Function"_s), u"isTired"_s);
    EXPECT_FALSE(compare.isVisible());
    ok(u"edit.undo");
    dock->refresh();
    EXPECT_TRUE(compare.isVisible()) << "an undo shows at once";

    // Keys: added, renamed (in nodes too), typed, given a start, removed.
    child<QPushButton>(*dock, u"AddKey"_s).click();
    QTableWidget& table = child<QTableWidget>(*dock, u"Keys"_s);
    ASSERT_EQ(table.rowCount(), 2);
    pick(*qobject_cast<QComboBox*>(table.cellWidget(1, 1)), 1);
    table.item(1, 2)->setText(u"4"_s);
    QApplication::processEvents();
    EXPECT_EQ(keys().at(1)[u"type"].toString(), u"number"_s);
    EXPECT_EQ(keys().at(1)[u"value"].toDouble(), 4.0);
    table.item(0, 0)->setText(u"sleepy"_s);
    QApplication::processEvents();
    EXPECT_EQ(node(2).value(u"key").toString(), u"sleepy"_s);
    table.item(0, 0)->setText(u"not a name"_s);
    QApplication::processEvents();
    EXPECT_EQ(table.item(0, 0)->text(), u"sleepy"_s) << "refused: back to what it is";
    EXPECT_TRUE(child<QLabel>(*dock, u"Message"_s).isVisible());
    table.setCurrentCell(1, 0);
    child<QPushButton>(*dock, u"RemoveKey"_s).click();
    EXPECT_EQ(keys().size(), 1);

    // The Add menu puts a node under the selected one and selects it; Delete in the graph removes it.
    graph.select({1});
    child<QPushButton>(*dock, u"AddNode"_s).click();
    QMenu* menu = dock->findChild<QMenu*>(u"GraphMenu"_s);
    ASSERT_NE(menu, nullptr);
    for (QAction* action : menu->actions())
    {
        if (action->text() == u"Time limit"_s)
        {
            action->trigger();
        }
    }
    menu->close();
    EXPECT_EQ(node(1).value(u"children").toArray(), (QJsonArray{2, 3, 4}));
    EXPECT_EQ(graph.selection(), (std::set<int>{4}));
    EXPECT_FALSE(graph.nodes()[3].problem.isEmpty()) << "a time limit without a child";
    EXPECT_EQ(child<QListWidget>(*dock, u"Problems"_s).count(), 1);
    press(graph, Qt::Key_Delete);
    EXPECT_EQ(node(1).value(u"children").toArray(), (QJsonArray{2, 3}));
    ok(u"edit.undo");
    dock->refresh();
    EXPECT_EQ(graph.nodes().size(), 4U);
}

// #327 T9: while playing, the window shows the selected character's branches and blackboard, lists who runs the tree,
//          and choosing one selects it; Stop turns the lights off.
TEST_F(BehaviorTreeDockTest, FollowsAPlayingCharacter)
{
    Meow2::Physics::PhysicsLibrary physics{m_log};
    PlayMode play{{.commands = m_commands,
                   .history = m_history,
                   .world = m_world,
                   .jobs = m_jobs,
                   .physics = &physics,
                   .log = m_log}};
    QStringList guards;
    for (const QString& name : {u"Anna"_s, u"Ben"_s})
    {
        const QString id = ok(u"entity.create", {{u"name"_s, name}}).value(u"id").toString();
        ok(u"component.add", {{u"id"_s, id}, {u"component"_s, u"BehaviorTree"_s}});
        ok(u"component.setField",
           {{u"id"_s, id}, {u"component"_s, u"BehaviorTree"_s}, {u"field"_s, u"tree"_s}, {u"value"_s, m_id}});
        guards.append(id);
    }
    const std::unique_ptr<BehaviorTreeDock> dock = open();
    QComboBox& character = child<QComboBox>(*dock, u"Character"_s);
    EXPECT_FALSE(character.isEnabled()) << "nobody plays";
    EXPECT_EQ(dock->graph().nodeColor(1), behaviorStatusColor(NodeStatus::Inactive));

    const Meow2::Result<void> started = play.start();
    if (!started && started.error().code == Meow2::ErrorCode::Unsupported)
    {
        GTEST_SKIP() << "built without physics (MEOW2_PHYSICS_BACKEND=None)";
    }
    ASSERT_TRUE(started) << started.error().message;
    play.fixedUpdate(0.5F);
    ok(u"selection.set", {{u"ids"_s, QJsonArray{guards[1]}}});
    dock->refresh(true);
    ASSERT_EQ(character.count(), 2);
    EXPECT_EQ(character.currentText(), u"Ben"_s) << "the selected entity";
    const QColor running = behaviorStatusColor(NodeStatus::Running);
    EXPECT_EQ(dock->graph().nodeColor(1), running);
    EXPECT_EQ(dock->graph().nodeColor(3), running);
    EXPECT_EQ(dock->graph().linkColor({1, 3}), running);
    EXPECT_NE(dock->graph().linkColor({1, 2}), running);
    EXPECT_EQ(child<QTableWidget>(*dock, u"Keys"_s).item(0, 3)->text(), u"false"_s) << "its value now";
    EXPECT_TRUE(child<QLabel>(*dock, u"History"_s).text().contains(u"tired is set"_s));

    pick(character, character.findText(u"Anna"_s));
    EXPECT_EQ(ok(u"selection.get").value(u"ids").toArray(), (QJsonArray{guards[0]}));
    ok(u"selection.set", {{u"ids"_s, QJsonArray{}}});
    dock->refresh(true);
    EXPECT_EQ(character.currentText(), u"Anna"_s) << "stays with whoever was shown";

    ok(u"play.stop");
    dock->refresh(true);
    EXPECT_FALSE(character.isEnabled());
    EXPECT_EQ(dock->graph().nodeColor(1), behaviorStatusColor(NodeStatus::Inactive));
}
