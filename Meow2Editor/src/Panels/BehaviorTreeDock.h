#pragma once

/// @file
/// @brief BehaviorTreeDock: one behaviour tree's window: its graph, the selected node, the blackboard, and what a
///        playing character does with it.

#include "Commands/EditorCommandRegistry.h"
#include "Panels/BehaviorGraphView.h"

#include <Meow2/Core/Log/Logger.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QSpinBox;
class QTableWidget;

namespace Meow2::Editor
{
/// @brief A value as the window's fields show it: `true`, `2.5`, `1, 2, 3` (a list), `$enemy` (a key's value), or
///        text, in quotes when it would read as one of the others.
/// @param value The JSON value; null shows as nothing.
/// @return The text.
[[nodiscard]] QString behaviorValueText(const QJsonValue& value);

/// @brief The value a field's text stands for, the opposite of behaviorValueText().
/// @param text The text.
/// @return The JSON value; null for nothing.
[[nodiscard]] QJsonValue behaviorValueOf(const QString& text);

/// @brief A dock editing one `.m2tree` as a graph (BehaviorGraphView), through the `behaviorTree.*` commands: it
///        changes nothing itself, so all it does can be undone and done by an agent.
///
/// - **Graph:** move, connect and delete nodes; right-click, or drag a line onto nothing, to add one.
/// - **Node:** the selected node's fields, only those its kind has.
/// - **Blackboard:** what characters remember: name, type, what it starts with, and its value now while playing.
/// - **Character:** while the scene plays, who runs this tree. The window follows the selected entity, and choosing a
///   character here selects it. Its branches light up in the graph, with each node's result.
/// - **Problems:** what keeps the tree from running; a click selects the node.
///
/// It reads the tree again when `revision` changes (an undo, an agent's edit).
/// @par Thread safety
/// Not thread-safe; GUI thread only, like every widget.
class BehaviorTreeDock final : public QDockWidget
{
public:
    /// @brief A window for one tree.
    /// @param commands Runs the behaviour tree commands.
    /// @param tree     Its path, relative to the project folder.
    /// @param revision Counts edits to assets (AssetCommands::revision()); a change shows the tree again.
    /// @param log      Receives commands that fail.
    /// @param parent   Qt owner, usually the main window.
    BehaviorTreeDock(EditorCommandRegistry& commands, QString tree, std::function<std::uint64_t()> revision,
                     Log::Logger& log, QWidget* parent = nullptr);

    BehaviorTreeDock(const BehaviorTreeDock&) = delete;            ///< A widget.
    BehaviorTreeDock& operator=(const BehaviorTreeDock&) = delete; ///< A widget.

    /// @brief Shows the tree again if an asset changed, and what the character does (called every frame while visible;
    ///        the character is asked 20 times a second).
    /// @param force Ask about the character now.
    void refresh(bool force = false);

    /// @brief The graph.
    /// @return The view, owned by this window.
    [[nodiscard]] BehaviorGraphView& graph()
    {
        return *m_graph;
    }

private:
    /// @brief Makes the panel at the right.
    [[nodiscard]] QWidget* makePanel();
    /// @brief Reads `behaviorTree.info` into the graph and the panel.
    void load();
    /// @brief Shows the selected node's fields.
    void showNode();
    /// @brief Shows the keys in the blackboard table.
    void showKeys();
    /// @brief Shows who plays the tree, and lights up what they do.
    void showCharacter();
    /// @brief Runs a command on this tree and shows what became of it. A failure is shown in the window and logged.
    /// @return Its result; an empty object when it failed.
    QJsonObject run(const QString& command, QJsonObject parameters);
    /// @brief Changes one field of the shown node, unless it has that value already.
    void setField(const QString& field, const QJsonValue& value);
    /// @brief Adds a node, under or over another one if given, and selects it.
    void addNode(const QString& kind, QJsonObject parameters);
    /// @brief Opens the menu of the graph (BehaviorGraphActions::menu); without a place, new nodes go under the
    /// selected one.
    void showMenu(QPoint at, std::optional<QPointF> place, BehaviorLink from);
    /// @brief Sends what was typed in the arguments table.
    void applyArguments();
    /// @brief Sends what was typed in the blackboard table.
    void applyKeys();
    /// @brief A node's JSON, as `behaviorTree.info` gave it; empty without one.
    [[nodiscard]] QJsonObject nodeJson(int id) const;

    EditorCommandRegistry& m_commands;
    QString m_tree;
    std::function<std::uint64_t()> m_revision;
    Log::Logger& m_log;
    std::uint64_t m_shownRevision = UINT64_MAX; ///< The revision last shown; none at first.
    QJsonObject m_info;                         ///< behaviorTree.info's last answer.
    int m_node = 0;                             ///< The node the fields show; 0: none.
    bool m_loading = false;                     ///< Set while the fields are filled, so they issue no commands.
    QString m_character;                        ///< The entity shown; "" when none plays the tree.
    QJsonArray m_characters;                    ///< behaviorTree.characters' last answer.
    QElapsedTimer m_sinceState;                 ///< Since the character was last asked.
    BehaviorGraphView* m_graph = nullptr;
    QComboBox* m_characterBox = nullptr;
    QLabel* m_message = nullptr; ///< The last error, or what playing means for edits.
    QWidget* m_nodePanel = nullptr;
    QLabel* m_nodeHint = nullptr;
    QFormLayout* m_form = nullptr;
    QComboBox* m_kind = nullptr;
    QLineEdit* m_comment = nullptr;
    QLineEdit* m_function = nullptr;
    QTableWidget* m_arguments = nullptr;
    bool m_argumentsTyped = false; ///< A cell was edited and applyArguments() hasn't run yet.
    QComboBox* m_key = nullptr;
    QComboBox* m_compare = nullptr;
    QLineEdit* m_value = nullptr;
    QCheckBox* m_once = nullptr;
    QCheckBox* m_untilFirst = nullptr;
    QDoubleSpinBox* m_seconds = nullptr;
    QDoubleSpinBox* m_variation = nullptr;
    QSpinBox* m_count = nullptr;
    QComboBox* m_subtree = nullptr;
    QTableWidget* m_keys = nullptr;
    QListWidget* m_problems = nullptr;
    QLabel* m_history = nullptr;
};
} // namespace Meow2::Editor
