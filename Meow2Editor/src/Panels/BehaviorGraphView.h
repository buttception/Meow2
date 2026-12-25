#pragma once

/// @file
/// @brief BehaviorGraphView: a behaviour tree as a graph, edited with the mouse, its branches lit while a character
///        runs them.

#include <Meow2/Ai/BehaviorRunner.h>

#include <functional>
#include <map>
#include <optional>
#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QWidget>
#include <set>
#include <utility>
#include <vector>

namespace Meow2::Editor
{
/// @brief A link of the graph: the parent's node ID, then the child's.
using BehaviorLink = std::pair<int, int>;

/// @brief One node as the graph shows it. Plain data.
struct BehaviorGraphNode
{
    int id = 0;                                 ///< Its ID in the file.
    Ai::NodeKind kind = Ai::NodeKind::Selector; ///< What it does; colours its marker.
    QString title{};                            ///< What it's called: "Selector", or the function of an action.
    QString detail{};                           ///< The line under it: arguments, seconds, ...
    QString comment{};                          ///< Shown above it.
    QPointF position{};                         ///< Its top left corner in the graph.
    std::vector<int> children{};                ///< By ID, most important first.
    QString problem{};                          ///< What keeps it from running, or "".
    bool root = false;                          ///< The tree starts here.
    bool runs = true;                           ///< The root reaches it; the others are drawn faintly.
};

/// @brief How a node or link stands, or last ended, for one character. Plain data.
struct BehaviorBranchState
{
    Ai::NodeStatus status = Ai::NodeStatus::Inactive; ///< Running, or how it ended.
    double time = 0.0;                                ///< When it last ran, in the tree's seconds.
};

/// @brief What one character's tree does. Plain data.
struct BehaviorGraphState
{
    double now = 0.0;                                    ///< The tree's seconds.
    std::map<int, BehaviorBranchState> nodes{};          ///< By node ID; those missing never ran.
    std::map<BehaviorLink, BehaviorBranchState> links{}; ///< The way each child was reached.
};

/// @brief What the graph asks for; its window does it with commands. Unset ones are ignored. Plain data.
struct BehaviorGraphActions
{
    std::function<void(const std::map<int, QPointF>&)> move{}; ///< Nodes were dropped at these places.
    std::function<void(int parent, int child)> connect{};      ///< A line was drawn between two nodes.
    std::function<void(int parent, int child)> disconnect{};   ///< Delete was pressed on a link.
    std::function<void(const std::vector<int>&)> remove{};     ///< Delete was pressed on these nodes.
    std::function<void(QPoint at, QPointF place, BehaviorLink from)>
        menu{};                           ///< Right-click, or a line dropped on
                                          ///< nothing: at a point of the screen and a place in
                                          ///< the graph. `from`: the line's parent (first) or
                                          ///< child (second); 0: none.
    std::function<void(int node)> open{}; ///< A node was double-clicked.
    std::function<void()> select{};       ///< selection() changed.
};

/// @brief The colour a status is shown in, as in the tool shown for *The Division*: running blue, success green,
/// failure
///        red, interrupted orange, inactive grey.
/// @param status The status.
/// @return The colour.
[[nodiscard]] QColor behaviorStatusColor(Ai::NodeStatus status);

/// @brief The colour of a kind's marker: composites, decorators, conditions, actions, and sub-trees differ.
/// @param kind The kind.
/// @return The colour.
[[nodiscard]] QColor behaviorKindColor(Ai::NodeKind kind);

/// @brief Draws a behaviour tree from right to left: the root at the right, children to the left of their parent, the
///        most important on top, their links numbered.
///
/// - Drag nodes to move them (Ctrl adds to the selection, dragging over nothing selects a box); only the drop is
///   reported, so it's one step to undo.
/// - Drag from the pin at a node's left to a child, or from the one at its right to a parent, to connect them.
/// - Delete removes the selected nodes, or the selected link.
/// - Middle or right button: pan. Wheel: zoom around the mouse. F: show the selection, or everything.
///
/// With a character's state (setState()) running nodes and the links to them are lit, and ended ones show their result,
/// brightest right after.
/// @par Thread safety
/// Not thread-safe; the GUI thread.
class BehaviorGraphView final : public QWidget
{
public:
    /// @brief A node's width in the graph.
    static constexpr double c_nodeWidth = 190.0;
    /// @brief A node's height in the graph.
    static constexpr double c_nodeHeight = 42.0;
    /// @brief How long an ended node takes to fade to its resting colour, in seconds.
    static constexpr double c_fadeSeconds = 1.5;

    /// @brief An empty graph.
    /// @param actions What to do with the mouse and keys.
    /// @param parent  Its parent widget.
    explicit BehaviorGraphView(BehaviorGraphActions actions, QWidget* parent = nullptr);

    /// @brief Shows a tree. The selection keeps the nodes that are still there; the first tree is framed.
    /// @param nodes Its nodes.
    void setNodes(std::vector<BehaviorGraphNode> nodes);

    /// @brief Shows what a character's tree does.
    /// @param state Its state; empty: none, every node in its plain colours.
    void setState(std::optional<BehaviorGraphState> state);

    /// @brief Selects nodes.
    /// @param nodes Their IDs; those that don't exist are left out.
    void select(const std::set<int>& nodes);

    /// @brief The selected nodes.
    /// @return By ID.
    [[nodiscard]] const std::set<int>& selection() const
    {
        return m_selection;
    }

    /// @brief The nodes shown.
    /// @return As given to setNodes().
    [[nodiscard]] const std::vector<BehaviorGraphNode>& nodes() const
    {
        return m_nodes;
    }

    /// @brief Pans and zooms so the selected nodes, or all without a selection, are in view; never past 100 %.
    void frame();

    /// @brief Where a place of the graph is drawn.
    /// @param place The place.
    /// @return Pixels from the widget's top left.
    [[nodiscard]] QPointF toWidget(QPointF place) const;

    /// @brief The place of the graph at a point of the widget.
    /// @param point Pixels from the widget's top left.
    /// @return The place.
    [[nodiscard]] QPointF toGraph(QPointF point) const;

    /// @brief The colour a node's frame is drawn in: its status, or grey.
    /// @param node Its ID.
    /// @return The colour.
    [[nodiscard]] QColor nodeColor(int node) const;

    /// @brief The colour a link is drawn in: the status of its child as reached from its parent, or grey.
    /// @param link The link.
    /// @return The colour.
    [[nodiscard]] QColor linkColor(BehaviorLink link) const;

protected:
    /// @brief Draws the links, then the nodes, then what the mouse is doing.
    void paintEvent(QPaintEvent* event) override;
    /// @brief Starts a drag, a line, a box or a pan, and selects.
    void mousePressEvent(QMouseEvent* event) override;
    /// @brief Moves what was started.
    void mouseMoveEvent(QMouseEvent* event) override;
    /// @brief Ends it, reporting what changed.
    void mouseReleaseEvent(QMouseEvent* event) override;
    /// @brief Reports a double-clicked node.
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    /// @brief Zooms around the mouse.
    void wheelEvent(QWheelEvent* event) override;
    /// @brief Delete, F and Ctrl+A.
    void keyPressEvent(QKeyEvent* event) override;
    /// @brief Keeps those keys from the main window's shortcuts (its Delete would delete entities).
    bool event(QEvent* event) override;
    /// @brief Keeps the whole graph in view until the user pans or zooms.
    void resizeEvent(QResizeEvent* event) override;

private:
    /// @brief What the left (or, for Pan, another) button is doing.
    enum class Drag
    {
        None,
        Nodes, ///< Moving the selected nodes.
        Line,  ///< Drawing a link from m_lineNode.
        Box,   ///< Selecting a box.
        Pan
    };

    /// @brief The node at a place of the graph (the topmost), or null.
    [[nodiscard]] const BehaviorGraphNode* nodeAt(QPointF place) const;
    /// @brief The node shown for an ID, or null.
    [[nodiscard]] const BehaviorGraphNode* find(int id) const;
    /// @brief A node's box in the graph, where the drag has it.
    [[nodiscard]] QRectF boxOf(const BehaviorGraphNode& node) const;
    /// @brief Where a node's children leave it (its left side).
    [[nodiscard]] QPointF childPin(const BehaviorGraphNode& node) const;
    /// @brief Where a node hangs on its parents (its right side).
    [[nodiscard]] QPointF parentPin(const BehaviorGraphNode& node) const;
    /// @brief The link within a few pixels of a place, if any.
    [[nodiscard]] std::optional<BehaviorLink> linkAt(QPointF place) const;
    /// @brief A state's colour: full while running, fading after.
    [[nodiscard]] QColor glow(const BehaviorBranchState* state) const;
    /// @brief The state of a node, or null.
    [[nodiscard]] const BehaviorBranchState* stateOf(int node) const;
    /// @brief The state of a link, or null.
    [[nodiscard]] const BehaviorBranchState* stateOf(BehaviorLink link) const;
    /// @brief Tells the window the selection changed.
    void selectionChanged();
    /// @brief Draws one node.
    void paintNode(QPainter& painter, const BehaviorGraphNode& node) const;

    BehaviorGraphActions m_actions;
    std::vector<BehaviorGraphNode> m_nodes;
    std::optional<BehaviorGraphState> m_state;
    std::set<int> m_selection;
    std::optional<BehaviorLink> m_selectedLink;
    QPointF m_pan;           ///< Where the graph's (0, 0) is, in pixels.
    double m_zoom = 1.0;     ///< Pixels per unit of the graph.
    bool m_autoFrame = true; ///< Until the user pans or zooms.
    Drag m_drag = Drag::None;
    Qt::MouseButton m_button = Qt::NoButton; ///< The one that started m_drag.
    bool m_moved = false;                    ///< The mouse went far enough to be a drag.
    QPointF m_from;                          ///< Where it was pressed, in pixels.
    QPointF m_at;                            ///< Where the mouse is, in pixels.
    QPointF m_panStart;                      ///< m_pan when it was pressed.
    int m_lineNode = 0;                      ///< Drag::Line: the node it starts at,
    bool m_lineToChild = true;               ///< and which end the mouse looks for.
};
} // namespace Meow2::Editor
