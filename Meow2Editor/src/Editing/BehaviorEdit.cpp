/// @file
/// @brief Edits of a behaviour tree (BehaviorEdit.h).

#include "Editing/BehaviorEdit.h"

#include <algorithm>
#include <format>
#include <limits>
#include <set>
#include <unordered_map>
#include <vector>

namespace Meow2::Editor
{
namespace
{
using Ai::BehaviorNode;
using Ai::BehaviorTree;

/// @brief The place of a node that has none.
constexpr std::array<float, 2> c_noPlace{0.0F, 0.0F};

/// @brief A place for a node that isn't the root: (0, 0) would read as none, so it's a unit lower.
constexpr std::array<float, 2> realPlace(std::array<float, 2> place)
{
    return place == c_noPlace ? std::array<float, 2>{0.0F, 1.0F} : place;
}

/// @brief A tree's node by ID, to change; null without one.
BehaviorNode* nodeOf(BehaviorTree& tree, std::int32_t id)
{
    const auto found = std::ranges::find(tree.nodes, id, &BehaviorNode::id);
    return found != tree.nodes.end() ? &*found : nullptr;
}

/// @brief "No node 7 in the tree".
Unexpected<Error> noNode(std::int32_t id)
{
    return fail(ErrorCode::NotFound, std::format("there's no node {} in the tree", id));
}

/// @brief Whether `target` is `from` or somewhere under it. Keeps its own list: files may nest deeper than the
///        program's stack allows, and may hold loops.
bool reaches(const BehaviorTree& tree, std::int32_t from, std::int32_t target)
{
    std::vector<std::int32_t> open{from};
    std::set<std::int32_t> seen;
    while (!open.empty())
    {
        const std::int32_t id = open.back();
        open.pop_back();
        if (id == target)
        {
            return true;
        }
        if (const BehaviorNode* node = seen.insert(id).second ? Ai::findNode(tree, id) : nullptr)
        {
            open.insert(open.end(), node->children.begin(), node->children.end());
        }
    }
    return false;
}

/// @brief Works out where arrangeBehaviorNodes() puts every node.
class Arranger
{
public:
    /// @brief For one tree.
    explicit Arranger(BehaviorTree& tree)
        : m_tree(tree)
    {
        for (std::size_t i = 0; i < tree.nodes.size(); ++i)
        {
            m_index.emplace(tree.nodes[i].id, i);
        }
        m_places.resize(tree.nodes.size());
    }

    /// @brief Arranges it: the root first, then the nodes under no parent, then what only loops hold.
    void run()
    {
        std::set<std::int32_t> children;
        for (const BehaviorNode& node : m_tree.nodes)
        {
            children.insert(node.children.begin(), node.children.end());
        }
        walk(m_tree.root);
        for (const bool withParents : {false, true})
        {
            for (const BehaviorNode& node : m_tree.nodes)
            {
                if (children.contains(node.id) == withParents)
                {
                    walk(node.id);
                }
            }
        }
        // Parents come before their children in the reversed finishing order (loops aside, whose closing links were
        // left out), so one pass puts every node left of all its parents.
        for (auto id = m_finished.rbegin(); id != m_finished.rend(); ++id)
        {
            for (const auto& [parent, child] : m_links[*id])
            {
                m_places[child].column = std::max(m_places[child].column, m_places[parent].column + 1);
            }
        }
        const float top =
            m_places.empty() || !m_index.contains(m_tree.root) ? 0.0F : m_places[m_index[m_tree.root]].row;
        for (std::size_t i = 0; i < m_tree.nodes.size(); ++i)
        {
            m_tree.nodes[i].position = {0.0F - c_behaviorColumn * static_cast<float>(m_places[i].column),
                                        c_behaviorRow * (m_places[i].row - top)};
        }
    }

private:
    /// @brief Where one node goes: columns count to the left.
    struct Place
    {
        int column = 0;
        float row = 0.0F;
        bool seen = false;
        bool open = false; ///< On the way from the walk's start: a link back to it closes a loop.
    };

    /// @brief One node of the walk.
    struct Step
    {
        std::size_t node;
        std::size_t next = 0;
        std::vector<std::size_t> own{}; ///< The children reached first from here: the node sits in their middle.
    };

    /// @brief Gives a node and what's under it their rows: a node without children of its own takes the next row, any
    ///        other sits in the middle of its first and last. What's under one node so keeps a band of rows to itself.
    void walk(std::int32_t start)
    {
        const auto found = m_index.find(start);
        if (found == m_index.end() || m_places[found->second].seen)
        {
            return;
        }
        std::vector<Step> path{{.node = found->second}};
        m_places[found->second].seen = m_places[found->second].open = true;
        while (!path.empty())
        {
            Step& step = path.back();
            const std::vector<std::int32_t>& children = m_tree.nodes[step.node].children;
            if (step.next == children.size())
            {
                Place& place = m_places[step.node];
                place.row = step.own.empty() ? m_nextRow++
                                             : (m_places[step.own.front()].row + m_places[step.own.back()].row) * 0.5F;
                place.open = false;
                m_finished.push_back(step.node);
                path.pop_back();
                continue;
            }
            const auto child = m_index.find(children[step.next++]);
            if (child == m_index.end() || m_places[child->second].open)
            {
                continue;
            }
            m_links[step.node].emplace_back(step.node, child->second);
            if (!m_places[child->second].seen)
            {
                step.own.push_back(child->second);
                m_places[child->second].seen = m_places[child->second].open = true;
                path.push_back({.node = child->second}); // `step` is gone now
            }
        }
    }

    BehaviorTree& m_tree;
    std::unordered_map<std::int32_t, std::size_t> m_index; ///< Node IDs to places in the list.
    std::vector<Place> m_places;                           ///< By place in the list.
    std::vector<std::size_t> m_finished;                   ///< In the order the walk left them.
    std::unordered_map<std::size_t, std::vector<std::pair<std::size_t, std::size_t>>> m_links; ///< By parent.
    float m_nextRow = 0.0F;
};

/// @brief `"$from"` becomes `"$to"`.
void renameReference(Ai::Value& value, std::string_view from, std::string_view to)
{
    if (Ai::referencedKey(value) == from)
    {
        value = std::format("${}", to);
    }
}
} // namespace

std::size_t behaviorChildLimit(Ai::NodeKind kind) noexcept
{
    using Ai::NodeKind;
    switch (kind)
    {
        case NodeKind::Selector:
        case NodeKind::Sequence:
        case NodeKind::Parallel:
            return std::numeric_limits<std::size_t>::max();
        case NodeKind::Invert:
        case NodeKind::Succeed:
        case NodeKind::Repeat:
        case NodeKind::Cooldown:
        case NodeKind::TimeLimit:
            return 1;
        case NodeKind::Condition:
        case NodeKind::Action:
        case NodeKind::Wait:
        case NodeKind::SetValue:
        case NodeKind::Subtree:
            break;
    }
    return 0;
}

void arrangeBehaviorNodes(BehaviorTree& tree)
{
    Arranger{tree}.run();
}

void placeBehaviorNodes(BehaviorTree& tree)
{
    std::set<std::int32_t> missing;
    std::size_t placed = 0;
    float bottom = std::numeric_limits<float>::lowest();
    for (const BehaviorNode& node : tree.nodes)
    {
        if (node.position == c_noPlace && node.id != tree.root)
        {
            missing.insert(node.id);
            continue;
        }
        placed += node.id != tree.root ? 1 : 0;
        bottom = std::max(bottom, node.position[1]);
    }
    if (missing.empty())
    {
        return;
    }
    if (placed == 0)
    {
        arrangeBehaviorNodes(tree);
        return;
    }
    // From placed parents outwards, until no more is found; then one of the rest, under no placed parent, goes below.
    const auto put = [&](BehaviorNode& node, std::array<float, 2> at)
    {
        for (bool moved = true; moved;)
        {
            moved = false;
            for (const BehaviorNode& other : tree.nodes)
            {
                if (!missing.contains(other.id) && other.position[0] > at[0] - c_behaviorColumn &&
                    other.position[0] < at[0] + c_behaviorColumn && other.position[1] > at[1] - c_behaviorRow &&
                    other.position[1] < at[1] + c_behaviorRow)
                {
                    at[1] = other.position[1] + c_behaviorRow;
                    moved = true;
                }
            }
        }
        node.position = realPlace(at);
        bottom = std::max(bottom, at[1]);
        missing.erase(node.id);
    };
    while (!missing.empty())
    {
        bool found = false;
        for (std::size_t i = 0; i < tree.nodes.size(); ++i)
        {
            if (missing.contains(tree.nodes[i].id))
            {
                continue;
            }
            const std::array<float, 2> parent = tree.nodes[i].position;
            float row = parent[1];
            for (const std::int32_t id : tree.nodes[i].children)
            {
                BehaviorNode* child = nodeOf(tree, id);
                if (child != nullptr && missing.contains(id))
                {
                    put(*child, {parent[0] - c_behaviorColumn, row});
                    found = true;
                }
                row = child != nullptr ? child->position[1] + c_behaviorRow : row; // the next goes under it
            }
        }
        if (!found)
        {
            put(*nodeOf(tree, *missing.begin()), {0.0F, bottom + c_behaviorRow});
        }
    }
}

Result<void> moveBehaviorNodes(BehaviorTree& tree, const BehaviorPositions& positions)
{
    std::unordered_map<std::int32_t, float> before;
    for (const BehaviorNode& node : tree.nodes)
    {
        before.emplace(node.id, node.position[1]);
    }
    for (const auto& [id, position] : positions)
    {
        if (!before.contains(id))
        {
            return noNode(id);
        }
    }
    for (const auto& [id, position] : positions)
    {
        nodeOf(tree, id)->position = id == tree.root ? position : realPlace(position);
    }
    std::unordered_map<std::int32_t, float> after;
    for (const BehaviorNode& node : tree.nodes)
    {
        after.emplace(node.id, node.position[1]);
    }
    for (BehaviorNode& parent : tree.nodes)
    {
        std::vector<std::int32_t> moved;
        std::vector<std::int32_t> order;
        for (const std::int32_t child : parent.children)
        {
            (positions.contains(child) ? moved : order).push_back(child);
        }
        // Only a move past a sibling changes their order: in a file whose order and picture disagree, dragging a node
        // aside mustn't change what the tree does.
        const bool passed = std::ranges::any_of(
            moved,
            [&](std::int32_t node)
            {
                return std::ranges::any_of(parent.children,
                                           [&](std::int32_t sibling)
                                           {
                                               return after.contains(sibling) && (before[node] < before[sibling]) !=
                                                                                     (after[node] < after[sibling]);
                                           });
            });
        if (!passed)
        {
            continue;
        }
        std::ranges::stable_sort(moved, {}, [&](std::int32_t id) { return after[id]; });
        for (const std::int32_t child : moved)
        {
            const auto below = std::ranges::find_if(
                order, [&](std::int32_t sibling) { return after.contains(sibling) && after[sibling] > after[child]; });
            order.insert(below, child);
        }
        parent.children = std::move(order);
    }
    return {};
}

std::int32_t addBehaviorNode(BehaviorTree& tree, BehaviorNode node)
{
    // The first gap, not the largest ID plus one: that could be past what an ID can hold.
    std::set<std::int32_t> used;
    for (const BehaviorNode& other : tree.nodes)
    {
        used.insert(other.id);
    }
    const std::int32_t largest = used.empty() ? 0 : *used.rbegin();
    node.id = largest < std::numeric_limits<std::int32_t>::max() ? largest + 1 : 1;
    while (used.contains(node.id))
    {
        ++node.id;
    }
    if (tree.root == 0)
    {
        tree.root = node.id;
    }
    tree.nodes.push_back(std::move(node));
    return tree.nodes.back().id;
}

Result<void> connectBehaviorNodes(BehaviorTree& tree, std::int32_t parent, std::int32_t child,
                                  std::optional<std::size_t> index)
{
    BehaviorNode* above = nodeOf(tree, parent);
    const BehaviorNode* below = Ai::findNode(tree, child);
    if (above == nullptr || below == nullptr)
    {
        return noNode(above == nullptr ? parent : child);
    }
    const std::size_t limit = behaviorChildLimit(above->kind);
    const std::string_view kind = Ai::nodeKindName(above->kind);
    std::vector<std::int32_t> children = above->children;
    std::erase(children, child);
    if (limit == 0)
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} can't have children", kind));
    }
    if (children.size() >= limit)
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} takes one child, and has one", kind));
    }
    if (reaches(tree, child, parent))
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("node {} would be under itself: node {} is below it", child, parent));
    }
    auto place = children.begin();
    if (index)
    {
        place += static_cast<std::ptrdiff_t>(std::min(*index, children.size()));
    }
    else
    {
        place = std::ranges::find_if(children,
                                     [&](std::int32_t id)
                                     {
                                         const BehaviorNode* sibling = Ai::findNode(tree, id);
                                         return sibling != nullptr && sibling->position[1] > below->position[1];
                                     });
    }
    children.insert(place, child);
    above->children = std::move(children);
    return {};
}

Result<void> disconnectBehaviorNodes(BehaviorTree& tree, std::int32_t parent, std::int32_t child)
{
    BehaviorNode* above = nodeOf(tree, parent);
    if (above == nullptr)
    {
        return noNode(parent);
    }
    if (std::erase(above->children, child) == 0)
    {
        return fail(ErrorCode::NotFound, std::format("node {} isn't a child of node {}", child, parent));
    }
    return {};
}

Result<void> removeBehaviorNodes(BehaviorTree& tree, std::span<const std::int32_t> nodes)
{
    for (const std::int32_t id : nodes)
    {
        if (Ai::findNode(tree, id) == nullptr)
        {
            return noNode(id);
        }
    }
    const std::set<std::int32_t> gone(nodes.begin(), nodes.end());
    std::erase_if(tree.nodes, [&](const BehaviorNode& node) { return gone.contains(node.id); });
    for (BehaviorNode& node : tree.nodes)
    {
        std::erase_if(node.children, [&](std::int32_t child) { return gone.contains(child); });
    }
    if (gone.contains(tree.root))
    {
        tree.root = 0;
    }
    return {};
}

Result<void> setBehaviorRoot(BehaviorTree& tree, std::int32_t node)
{
    if (Ai::findNode(tree, node) == nullptr)
    {
        return noNode(node);
    }
    placeBehaviorNodes(tree); // while the old root is still the one that may be at (0, 0)
    if (BehaviorNode* old = nodeOf(tree, tree.root); old != nullptr && tree.root != node)
    {
        old->position = realPlace(old->position);
    }
    tree.root = node;
    return {};
}

Result<void> renameBehaviorKey(BehaviorTree& tree, std::string_view from, std::string_view to)
{
    const auto key = std::ranges::find(tree.keys, from, &Ai::BlackboardKey::name);
    if (key == tree.keys.end())
    {
        return fail(ErrorCode::NotFound, std::format("there's no key \"{}\"", from));
    }
    if (from == to)
    {
        return {};
    }
    if (Ai::findKey(tree, to) != nullptr)
    {
        return fail(ErrorCode::AlreadyExists, std::format("there's a key \"{}\" already", to));
    }
    const std::string old{from}; // `from` may be the key's own name, about to change
    key->name = to;
    for (BehaviorNode& node : tree.nodes)
    {
        if (node.key == old)
        {
            node.key = to;
        }
        renameReference(node.value, old, to);
        for (Scripting::ScriptField& argument : node.arguments.fields)
        {
            renameReference(argument.value, old, to);
        }
    }
    return {};
}
} // namespace Meow2::Editor
