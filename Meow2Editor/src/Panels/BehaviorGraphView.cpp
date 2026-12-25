/// @file
/// @brief BehaviorGraphView (BehaviorGraphView.h).

#include "Panels/BehaviorGraphView.h"

#include "Editing/BehaviorEdit.h"
#include "EditorTheme.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
constexpr double c_pinRadius = 4.5; ///< In the graph.
constexpr double c_pinReach = 9.0;  ///< How close a click must be, in the graph.
constexpr double c_minZoom = 0.15;
constexpr double c_maxZoom = 2.0;
constexpr double c_restingGlow = 0.4; ///< How much of its colour an ended node keeps once it has faded.

/// @brief `amount` of `to` over `from`.
QColor mix(const QColor& from, const QColor& to, double amount)
{
    const auto channel = [amount](int a, int b)
    {
        return static_cast<int>(std::lround(a + (b - a) * amount));
    };
    return {channel(from.red(), to.red()), channel(from.green(), to.green()), channel(from.blue(), to.blue())};
}

/// @brief The curve of a link, from the parent's left side to the child's right side.
QPainterPath curve(QPointF parent, QPointF child)
{
    const double bend = std::max(30.0, std::abs(parent.x() - child.x()) * 0.5);
    QPainterPath path(parent);
    path.cubicTo(parent - QPointF(bend, 0.0), child + QPointF(bend, 0.0), child);
    return path;
}

/// @brief Whether a key is one the graph uses.
bool isGraphKey(const QKeyEvent& event)
{
    return event.key() == Qt::Key_Delete || event.key() == Qt::Key_Backspace ||
           (event.key() == Qt::Key_F && event.modifiers() == Qt::NoModifier) || event.matches(QKeySequence::SelectAll);
}
} // namespace

QColor behaviorStatusColor(Ai::NodeStatus status)
{
    switch (status)
    {
        case Ai::NodeStatus::Running:
            return {0x3D, 0x9B, 0xFF};
        case Ai::NodeStatus::Success:
            return {0x3F, 0xC4, 0x6B};
        case Ai::NodeStatus::Failure:
            return {0xE8, 0x4A, 0x45};
        case Ai::NodeStatus::Interrupted:
            return {0xF5, 0x9B, 0x2C};
        case Ai::NodeStatus::Inactive:
            break;
    }
    return {0x4A, 0x4A, 0x52};
}

QColor behaviorKindColor(Ai::NodeKind kind)
{
    switch (kind)
    {
        case Ai::NodeKind::Condition:
            return {0xD8, 0xB4, 0x4A}; // yellow
        case Ai::NodeKind::Action:
        case Ai::NodeKind::Wait:
        case Ai::NodeKind::SetValue:
            return {0x4F, 0xB8, 0xB0}; // teal
        case Ai::NodeKind::Subtree:
            return {0xD0, 0x7A, 0xB8}; // pink
        default:
            return behaviorChildLimit(kind) == 1 ? QColor{0x9A, 0x7F, 0xE0}  // decorators: violet
                                                 : QColor{0xC8, 0xC8, 0xD0}; // composites: light grey
    }
}

BehaviorGraphView::BehaviorGraphView(BehaviorGraphActions actions, QWidget* parent)
    : QWidget(parent)
    , m_actions(std::move(actions))
{
    setObjectName(u"BehaviorGraph"_s);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(false);
    setContextMenuPolicy(Qt::PreventContextMenu); // the right button also pans; its release asks for the menu
    setMinimumSize(240, 160);
}

void BehaviorGraphView::setNodes(std::vector<BehaviorGraphNode> nodes)
{
    m_nodes = std::move(nodes);
    if (m_drag == Drag::Nodes || m_drag == Drag::Line)
    {
        m_drag = Drag::None; // the tree changed under the mouse (an undo, an agent): what it held may be gone
    }
    const std::size_t before = m_selection.size();
    std::erase_if(m_selection, [this](int id) { return find(id) == nullptr; });
    if (m_selectedLink)
    {
        const BehaviorGraphNode* parent = find(m_selectedLink->first);
        if (parent == nullptr || std::ranges::find(parent->children, m_selectedLink->second) == parent->children.end())
        {
            m_selectedLink.reset();
        }
    }
    if (m_autoFrame)
    {
        frame();
        m_autoFrame = true;
    }
    update();
    if (m_selection.size() != before)
    {
        selectionChanged();
    }
}

void BehaviorGraphView::setState(std::optional<BehaviorGraphState> state)
{
    if (!state && !m_state)
    {
        return;
    }
    m_state = std::move(state);
    update();
}

void BehaviorGraphView::select(const std::set<int>& nodes)
{
    std::set<int> known;
    std::ranges::copy_if(nodes, std::inserter(known, known.end()), [this](int id) { return find(id) != nullptr; });
    m_selectedLink.reset();
    update();
    if (known != m_selection)
    {
        m_selection = std::move(known);
        selectionChanged();
    }
}

void BehaviorGraphView::selectionChanged()
{
    if (m_actions.select)
    {
        m_actions.select();
    }
}

void BehaviorGraphView::frame()
{
    QRectF all;
    for (const BehaviorGraphNode& node : m_nodes)
    {
        if (m_selection.empty() || m_autoFrame || m_selection.contains(node.id))
        {
            all |= boxOf(node);
        }
    }
    if (all.isEmpty())
    {
        return;
    }
    all.adjust(-30.0, -36.0, 30.0, 30.0); // room for the comments above
    m_zoom = std::clamp(std::min(width() / all.width(), height() / all.height()), c_minZoom, 1.0);
    m_pan = QPointF(width(), height()) * 0.5 - all.center() * m_zoom;
    update();
}

QPointF BehaviorGraphView::toWidget(QPointF place) const
{
    return place * m_zoom + m_pan;
}

QPointF BehaviorGraphView::toGraph(QPointF point) const
{
    return (point - m_pan) / m_zoom;
}

const BehaviorGraphNode* BehaviorGraphView::find(int id) const
{
    const auto found = std::ranges::find(m_nodes, id, &BehaviorGraphNode::id);
    return found != m_nodes.end() ? &*found : nullptr;
}

QRectF BehaviorGraphView::boxOf(const BehaviorGraphNode& node) const
{
    const bool dragged = m_drag == Drag::Nodes && m_moved && m_selection.contains(node.id);
    const QPointF offset = dragged ? (m_at - m_from) / m_zoom : QPointF{};
    return {node.position + offset, QSizeF(c_nodeWidth, c_nodeHeight)};
}

QPointF BehaviorGraphView::childPin(const BehaviorGraphNode& node) const
{
    const QRectF box = boxOf(node);
    return {box.left(), box.center().y()};
}

QPointF BehaviorGraphView::parentPin(const BehaviorGraphNode& node) const
{
    const QRectF box = boxOf(node);
    return {box.right(), box.center().y()};
}

const BehaviorGraphNode* BehaviorGraphView::nodeAt(QPointF place) const
{
    for (auto node = m_nodes.rbegin(); node != m_nodes.rend(); ++node) // the last is drawn on top
    {
        if (boxOf(*node).contains(place))
        {
            return &*node;
        }
    }
    return nullptr;
}

std::optional<BehaviorLink> BehaviorGraphView::linkAt(QPointF place) const
{
    QPainterPathStroker reach;
    reach.setWidth(10.0 / m_zoom);
    for (const BehaviorGraphNode& parent : m_nodes)
    {
        for (const int id : parent.children)
        {
            const BehaviorGraphNode* child = find(id);
            if (child != nullptr && reach.createStroke(curve(childPin(parent), parentPin(*child))).contains(place))
            {
                return BehaviorLink{parent.id, id};
            }
        }
    }
    return std::nullopt;
}

const BehaviorBranchState* BehaviorGraphView::stateOf(int node) const
{
    if (!m_state)
    {
        return nullptr;
    }
    const auto found = m_state->nodes.find(node);
    return found != m_state->nodes.end() ? &found->second : nullptr;
}

const BehaviorBranchState* BehaviorGraphView::stateOf(BehaviorLink link) const
{
    if (!m_state)
    {
        return nullptr;
    }
    const auto found = m_state->links.find(link);
    return found != m_state->links.end() ? &found->second : nullptr;
}

QColor BehaviorGraphView::glow(const BehaviorBranchState* state) const
{
    const QColor grey = behaviorStatusColor(Ai::NodeStatus::Inactive);
    if (state == nullptr || state->status == Ai::NodeStatus::Inactive)
    {
        return grey;
    }
    const double age = m_state ? m_state->now - state->time : 0.0;
    const double strength = state->status == Ai::NodeStatus::Running
                                ? 1.0
                                : std::clamp(1.0 - (1.0 - c_restingGlow) * age / c_fadeSeconds, c_restingGlow, 1.0);
    return mix(grey, behaviorStatusColor(state->status), strength);
}

QColor BehaviorGraphView::nodeColor(int node) const
{
    return glow(stateOf(node));
}

QColor BehaviorGraphView::linkColor(BehaviorLink link) const
{
    return glow(stateOf(link));
}

void BehaviorGraphView::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(rect(), QColor::fromRgb(EditorColors::c_panel));
    painter.translate(m_pan);
    painter.scale(m_zoom, m_zoom);

    const auto isLit = [](const BehaviorBranchState* state)
    {
        return state != nullptr && state->status == Ai::NodeStatus::Running;
    };
    // The running branch last, over the others.
    for (const bool lit : {false, true})
    {
        for (const BehaviorGraphNode& parent : m_nodes)
        {
            for (std::size_t i = 0; i < parent.children.size(); ++i)
            {
                const BehaviorLink link{parent.id, parent.children[i]};
                const BehaviorGraphNode* child = find(link.second);
                const BehaviorBranchState* state = stateOf(link);
                if (child == nullptr || isLit(state) != lit)
                {
                    continue;
                }
                const QPainterPath path = curve(childPin(parent), parentPin(*child));
                QColor color = linkColor(link);
                painter.setOpacity(parent.runs ? 1.0 : 0.45);
                painter.setBrush(Qt::NoBrush);
                if (m_selectedLink == link)
                {
                    painter.setPen(QPen(QColor::fromRgb(EditorColors::c_text), 5.0));
                    painter.drawPath(path);
                }
                if (lit)
                {
                    QColor halo = color;
                    halo.setAlpha(70);
                    painter.setPen(QPen(halo, 9.0));
                    painter.drawPath(path);
                }
                const bool ended = state != nullptr && state->status != Ai::NodeStatus::Inactive;
                painter.setPen(QPen(color, lit ? 3.0 : ended ? 2.0 : 1.4));
                painter.drawPath(path);
                if (parent.children.size() > 1)
                {
                    // The order children are tried in, beside each one.
                    painter.setPen(lit ? color : QColor::fromRgb(EditorColors::c_textDim));
                    const QPointF end = parentPin(*child);
                    painter.drawText(QRectF(end.x() + 8.0, end.y() - 17.0, 24.0, 15.0), Qt::AlignLeft | Qt::AlignBottom,
                                     QString::number(i + 1));
                }
            }
        }
    }
    for (const BehaviorGraphNode& node : m_nodes)
    {
        painter.setOpacity(node.runs ? 1.0 : 0.45);
        paintNode(painter, node);
    }
    painter.setOpacity(1.0);
    if (m_drag == Drag::Line)
    {
        const BehaviorGraphNode* from = find(m_lineNode);
        const QPointF mouse = toGraph(m_at);
        painter.setPen(QPen(QColor::fromRgb(EditorColors::c_accentBright), 2.0, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        if (from != nullptr)
        {
            painter.drawPath(m_lineToChild ? curve(childPin(*from), mouse) : curve(mouse, parentPin(*from)));
        }
    }
    if (m_drag == Drag::Box && m_moved)
    {
        QColor fill = QColor::fromRgb(EditorColors::c_text);
        fill.setAlpha(24);
        painter.setPen(QPen(QColor::fromRgb(EditorColors::c_textDim), 1.0 / m_zoom));
        painter.setBrush(fill);
        painter.drawRect(QRectF(toGraph(m_from), toGraph(m_at)).normalized());
    }
}

void BehaviorGraphView::paintNode(QPainter& painter, const BehaviorGraphNode& node) const
{
    const QRectF box = boxOf(node);
    const BehaviorBranchState* state = stateOf(node.id);
    const bool ran = state != nullptr && state->status != Ai::NodeStatus::Inactive;
    const QColor color = glow(state);
    const QColor background = QColor::fromRgb(EditorColors::c_frame);
    if (ran && state->status == Ai::NodeStatus::Running)
    {
        QColor halo = color;
        halo.setAlpha(60);
        painter.setPen(Qt::NoPen);
        painter.setBrush(halo);
        painter.drawRoundedRect(box.adjusted(-5.0, -5.0, 5.0, 5.0), 7.0, 7.0);
    }
    if (m_selection.contains(node.id))
    {
        painter.setPen(QPen(QColor::fromRgb(EditorColors::c_text), 1.6));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(box.adjusted(-3.0, -3.0, 3.0, 3.0), 5.0, 5.0);
    }
    painter.setPen(QPen(color, ran ? 2.0 : 1.0));
    painter.setBrush(ran ? mix(background, color, 0.28) : background);
    painter.drawRoundedRect(box, 3.0, 3.0);
    painter.fillRect(QRectF(box.left() + 7.0, box.top() + 7.0, 4.0, 11.0), behaviorKindColor(node.kind));

    const QFont plain = painter.font();
    QFont bold = plain;
    bold.setBold(true);
    const QColor dim = QColor::fromRgb(EditorColors::c_textDim);
    const QRectF top(box.left() + 17.0, box.top() + 3.0, box.width() - 25.0, 19.0);
    // What isn't clear from the title: the kind of a leaf, and the root.
    const QString note = node.root ? u"root"_s : QString{};
    painter.setPen(dim);
    painter.drawText(top, Qt::AlignRight | Qt::AlignVCenter, note);
    const double noteWidth = note.isEmpty() ? 0.0 : painter.fontMetrics().horizontalAdvance(note) + 6.0;
    painter.setFont(bold);
    painter.setPen(QColor::fromRgb(EditorColors::c_text));
    painter.drawText(
        top.adjusted(0.0, 0.0, -noteWidth, 0.0), Qt::AlignLeft | Qt::AlignVCenter,
        painter.fontMetrics().elidedText(node.title, Qt::ElideRight, static_cast<int>(top.width() - noteWidth)));
    painter.setFont(plain);
    const bool broken = !node.problem.isEmpty();
    painter.setPen(broken ? QColor::fromRgb(EditorColors::c_accentBright) : dim);
    const QRectF bottom(top.left(), box.top() + 21.0, top.width(), 17.0);
    painter.drawText(bottom, Qt::AlignLeft | Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(broken ? node.problem : node.detail, Qt::ElideRight,
                                                      static_cast<int>(bottom.width())));

    // Above it: the comment at the left, how it stands in words at the right (colours alone aren't for everyone).
    const QRectF above(box.left(), box.top() - 17.0, box.width(), 15.0);
    QString words;
    if (ran)
    {
        const std::string_view name = Ai::nodeStatusName(state->status);
        words = QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
        painter.setPen(color);
        painter.drawText(above, Qt::AlignRight | Qt::AlignBottom, words);
    }
    const int left =
        static_cast<int>(above.width()) - (words.isEmpty() ? 0 : painter.fontMetrics().horizontalAdvance(words) + 8);
    painter.setPen(dim);
    painter.drawText(above, Qt::AlignLeft | Qt::AlignBottom,
                     painter.fontMetrics().elidedText(node.comment.section(u'\n', 0, 0), Qt::ElideRight, left));

    painter.setPen(QPen(color, 1.0));
    painter.setBrush(QColor::fromRgb(EditorColors::c_line));
    if (behaviorChildLimit(node.kind) > 0)
    {
        painter.drawEllipse(childPin(node), c_pinRadius, c_pinRadius);
    }
    if (!node.root)
    {
        painter.drawEllipse(parentPin(node), c_pinRadius, c_pinRadius);
    }
}

void BehaviorGraphView::mousePressEvent(QMouseEvent* event)
{
    if (m_drag != Drag::None)
    {
        return; // another button while one is held
    }
    m_from = m_at = event->position();
    m_moved = false;
    m_button = event->button();
    if (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton)
    {
        m_drag = Drag::Pan;
        m_panStart = m_pan;
        return;
    }
    if (event->button() != Qt::LeftButton)
    {
        return;
    }
    const QPointF place = toGraph(m_from);
    const auto near = [&](QPointF pin)
    {
        return std::hypot(pin.x() - place.x(), pin.y() - place.y()) <= c_pinReach;
    };
    for (auto node = m_nodes.rbegin(); node != m_nodes.rend(); ++node)
    {
        const bool toChild = behaviorChildLimit(node->kind) > 0 && near(childPin(*node));
        if (toChild || (!node->root && near(parentPin(*node))))
        {
            m_drag = Drag::Line;
            m_lineNode = node->id;
            m_lineToChild = toChild;
            update();
            return;
        }
    }
    const bool adds = (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) != 0;
    if (const BehaviorGraphNode* node = nodeAt(place))
    {
        std::set<int> chosen = m_selection;
        if (adds)
        {
            if (chosen.erase(node->id) == 0)
            {
                chosen.insert(node->id);
            }
        }
        else if (!chosen.contains(node->id))
        {
            chosen = {node->id};
        }
        const bool drags = chosen.contains(node->id);
        select(chosen);
        m_drag = drags ? Drag::Nodes : Drag::None;
        return;
    }
    if (const std::optional<BehaviorLink> link = linkAt(place))
    {
        select({});
        m_selectedLink = link;
        update();
        return;
    }
    if (!adds)
    {
        select({});
    }
    m_drag = Drag::Box;
}

void BehaviorGraphView::mouseMoveEvent(QMouseEvent* event)
{
    if (m_drag == Drag::None)
    {
        return;
    }
    m_at = event->position();
    m_moved = m_moved || (m_at - m_from).manhattanLength() >= QApplication::startDragDistance();
    if (m_drag == Drag::Pan && m_moved)
    {
        m_pan = m_panStart + m_at - m_from;
        m_autoFrame = false;
    }
    update();
}

void BehaviorGraphView::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != m_button)
    {
        return;
    }
    m_at = event->position();
    const Drag drag = std::exchange(m_drag, Drag::None);
    const QPointF place = toGraph(m_at);
    const QPoint onScreen = event->globalPosition().toPoint();
    update();
    switch (drag)
    {
        case Drag::Nodes:
            if (m_moved && m_actions.move)
            {
                std::map<int, QPointF> places;
                for (const int id : m_selection)
                {
                    const QPointF to = find(id)->position + (m_at - m_from) / m_zoom;
                    places.emplace(id, QPointF(std::round(to.x()), std::round(to.y()))); // whole numbers in the file
                }
                m_autoFrame = false; // the picture stays while its nodes are moved about
                m_actions.move(places);
            }
            break;
        case Drag::Line:
        {
            const BehaviorGraphNode* other = nodeAt(place);
            const int from = m_lineNode;
            if (other != nullptr && other->id != from && m_actions.connect)
            {
                m_lineToChild ? m_actions.connect(from, other->id) : m_actions.connect(other->id, from);
            }
            else if (other == nullptr && m_moved && m_actions.menu)
            {
                m_actions.menu(onScreen, place, m_lineToChild ? BehaviorLink{from, 0} : BehaviorLink{0, from});
            }
            break;
        }
        case Drag::Box:
            if (m_moved)
            {
                const QRectF box = QRectF(toGraph(m_from), place).normalized();
                std::set<int> chosen = m_selection;
                for (const BehaviorGraphNode& node : m_nodes)
                {
                    if (box.intersects(boxOf(node)))
                    {
                        chosen.insert(node.id);
                    }
                }
                select(chosen);
            }
            break;
        case Drag::Pan:
            if (!m_moved && m_button == Qt::RightButton)
            {
                if (const BehaviorGraphNode* node = nodeAt(place); node != nullptr && !m_selection.contains(node->id))
                {
                    select({node->id});
                }
                else if (node == nullptr)
                {
                    select({});
                }
                if (m_actions.menu)
                {
                    m_actions.menu(onScreen, place, {0, 0});
                }
            }
            break;
        case Drag::None:
            break;
    }
}

void BehaviorGraphView::mouseDoubleClickEvent(QMouseEvent* event)
{
    const BehaviorGraphNode* node = nodeAt(toGraph(event->position()));
    if (node != nullptr && event->button() == Qt::LeftButton && m_actions.open)
    {
        m_actions.open(node->id);
    }
}

void BehaviorGraphView::wheelEvent(QWheelEvent* event)
{
    const QPointF mouse = event->position();
    const QPointF place = toGraph(mouse);
    m_zoom = std::clamp(m_zoom * std::pow(1.0015, event->angleDelta().y()), c_minZoom, c_maxZoom);
    m_pan = mouse - place * m_zoom; // what's under the mouse stays there
    m_autoFrame = false;
    update();
    event->accept();
}

bool BehaviorGraphView::event(QEvent* event)
{
    if (event->type() == QEvent::ShortcutOverride && isGraphKey(*static_cast<QKeyEvent*>(event)))
    {
        event->accept();
        return true;
    }
    return QWidget::event(event);
}

void BehaviorGraphView::keyPressEvent(QKeyEvent* event)
{
    if (!isGraphKey(*event))
    {
        QWidget::keyPressEvent(event);
        return;
    }
    if (event->key() == Qt::Key_F)
    {
        m_autoFrame = false;
        frame();
    }
    else if (event->matches(QKeySequence::SelectAll))
    {
        std::set<int> all;
        for (const BehaviorGraphNode& node : m_nodes)
        {
            all.insert(node.id);
        }
        select(all);
    }
    else if (m_drag == Drag::None) // not while the nodes are in the hand
    {
        if (m_selectedLink && m_actions.disconnect)
        {
            const BehaviorLink link = *m_selectedLink;
            m_actions.disconnect(link.first, link.second);
        }
        else if (!m_selection.empty() && m_actions.remove)
        {
            m_actions.remove({m_selection.begin(), m_selection.end()});
        }
    }
}

void BehaviorGraphView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (m_autoFrame)
    {
        frame();
    }
}
} // namespace Meow2::Editor
