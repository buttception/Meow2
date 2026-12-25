/// @file
/// @brief Compiling behaviour trees and running them (BehaviorRunner.h).

#include <Meow2/Ai/BehaviorRunner.h>
#include <Meow2/Core/Assert.h>

#include <algorithm>
#include <format>
#include <limits>
#include <utility>

namespace Meow2::Ai
{
namespace
{
/// @brief Copies a tree and its sub-trees into a CompiledTree (compileBehaviorTree()).
class TreeCompiler
{
public:
    /// @brief Compiles with trees read by `load`.
    explicit TreeCompiler(const LoadTree& load)
        : m_load(load)
    {
    }

    /// @brief Adds a whole file at `depth`.
    /// @return Its root's index.
    Result<std::uint32_t> addTree(AssetId id, std::size_t depth)
    {
        if (std::ranges::find(m_open, id) != m_open.end())
        {
            return fail(ErrorCode::InvalidArgument, "the sub-tree contains itself");
        }
        Result<std::shared_ptr<const BehaviorTree>> tree = m_load(id);
        if (!tree)
        {
            return Unexpected<Error>{tree.error()};
        }
        const std::vector<TreeProblem> problems = checkBehaviorTree(**tree);
        if (!problems.empty())
        {
            const TreeProblem& first = problems.front();
            return fail(ErrorCode::InvalidArgument,
                        first.node == 0 ? first.message : std::format("node {}: {}", first.node, first.message));
        }
        if (Result<void> keys = addKeys((*tree)->keys); !keys)
        {
            return Unexpected<Error>{keys.error()};
        }
        const auto file = std::ranges::find(m_out.trees, id);
        const auto fileIndex = static_cast<std::uint32_t>(file - m_out.trees.begin());
        if (file == m_out.trees.end())
        {
            m_out.trees.push_back(id);
        }
        m_open.push_back(id);
        Result<std::uint32_t> root = addNode(**tree, (*tree)->root, fileIndex, depth);
        m_open.pop_back();
        return root;
    }

    /// @brief The result.
    CompiledTree take()
    {
        return std::move(m_out);
    }

private:
    /// @brief Adds a file's keys; ones an outer file has too are shared.
    Result<void> addKeys(const std::vector<BlackboardKey>& keys)
    {
        for (const BlackboardKey& key : keys)
        {
            const auto found = std::ranges::find(m_out.keys, key.name, &BlackboardKey::name);
            if (found == m_out.keys.end())
            {
                m_out.keys.push_back(key);
            }
            else if (found->type != key.type)
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("key \"{}\" is a {} here and a {} in the tree that uses it", key.name,
                                        c_keyTypeNames[static_cast<std::size_t>(key.type)],
                                        c_keyTypeNames[static_cast<std::size_t>(found->type)]));
            }
        }
        return {};
    }

    /// @brief Adds a node and everything under it (checked before: they exist, and none is under itself).
    Result<std::uint32_t> addNode(const BehaviorTree& tree, std::int32_t id, std::uint32_t file, std::size_t depth)
    {
        if (m_out.nodes.size() >= c_maxCompiledNodes || depth >= c_maxTreeDepth)
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("node {}: the tree is too large (at most {} nodes with its sub-trees, {} deep)", id,
                                    c_maxCompiledNodes, c_maxTreeDepth));
        }
        const auto index = static_cast<std::uint32_t>(m_out.nodes.size());
        m_out.nodes.push_back({.node = *findNode(tree, id), .tree = file});
        std::vector<std::uint32_t> children;
        if (m_out.nodes[index].node.kind == NodeKind::Subtree)
        {
            Result<std::uint32_t> root = addTree(m_out.nodes[index].node.tree, depth + 1);
            if (!root)
            {
                return fail(root.error().code, std::format("node {}: sub-tree: {}", id, root.error().message));
            }
            children.push_back(*root);
        }
        // By value: adding children moves the nodes.
        for (const std::int32_t childId : std::vector<std::int32_t>{m_out.nodes[index].node.children})
        {
            Result<std::uint32_t> child = addNode(tree, childId, file, depth + 1);
            if (!child)
            {
                return child;
            }
            children.push_back(*child);
        }
        CompiledNode& added = m_out.nodes[index];
        added.end = static_cast<std::uint32_t>(m_out.nodes.size());
        added.firstChild = static_cast<std::uint32_t>(m_out.children.size());
        added.childCount = static_cast<std::uint32_t>(children.size());
        added.test = isTest(added.node, children);
        m_out.children.insert(m_out.children.end(), children.begin(), children.end());
        return index;
    }

    /// @brief CompiledNode::test, from the node and its children's.
    [[nodiscard]] bool isTest(const BehaviorNode& node, const std::vector<std::uint32_t>& children) const
    {
        switch (node.kind)
        {
            case NodeKind::Condition:
                return !node.once;
            case NodeKind::Selector:
            case NodeKind::Sequence:
            case NodeKind::Parallel:
            case NodeKind::Invert:
            case NodeKind::Succeed:
            case NodeKind::Subtree:
                return std::ranges::all_of(children, [this](std::uint32_t child) { return m_out.nodes[child].test; });
            default:
                return false;
        }
    }

    const LoadTree& m_load;
    CompiledTree m_out;
    std::vector<AssetId> m_open; ///< The files being added, outermost first: one inside itself never ends.
};

/// @brief Whether a value counts as set (Comparison::IsSet).
bool isSet(const Value& value)
{
    if (const auto* flag = std::get_if<bool>(&value))
    {
        return *flag;
    }
    if (const auto* number = std::get_if<double>(&value))
    {
        return *number != 0.0;
    }
    if (const auto* text = std::get_if<std::string>(&value))
    {
        return !text->empty();
    }
    if (const auto* list = std::get_if<std::vector<double>>(&value))
    {
        return !list->empty();
    }
    const auto* entity = std::get_if<Scripting::ScriptEntity>(&value);
    return entity != nullptr && entity->entity != entt::null;
}
} // namespace

std::string_view nodeStatusName(NodeStatus status) noexcept
{
    switch (status)
    {
        case NodeStatus::Inactive:
            return "inactive";
        case NodeStatus::Running:
            return "running";
        case NodeStatus::Success:
            return "success";
        case NodeStatus::Failure:
            return "failure";
        case NodeStatus::Interrupted:
            return "interrupted";
    }
    return "?";
}

Result<std::shared_ptr<const CompiledTree>> compileBehaviorTree(AssetId tree, const LoadTree& load)
{
    TreeCompiler compiler{load};
    if (Result<std::uint32_t> root = compiler.addTree(tree, 0); !root)
    {
        return Unexpected<Error>{root.error()};
    }
    return std::make_shared<const CompiledTree>(compiler.take());
}

BehaviorRunner::BehaviorRunner(std::shared_ptr<const CompiledTree> tree, std::uint64_t seed)
    : m_tree(std::move(tree))
    , m_blackboard(m_tree->keys)
    , m_states(m_tree->nodes.size())
    , m_trace(m_tree->nodes.size())
    , m_random(seed)
{
}

NodeStatus BehaviorRunner::step(float seconds, const CallBehavior& call)
{
    MEOW2_ASSERT(m_call == nullptr, "step() from inside a step");
    if (std::exchange(m_restart, false))
    {
        stop(call);
    }
    m_call = &call;
    m_delta = seconds;
    m_time += static_cast<double>(seconds);
    const NodeStatus status = stepNode(0);
    m_call = nullptr;
    return status;
}

void BehaviorRunner::stop(const CallBehavior& call)
{
    MEOW2_ASSERT(m_call == nullptr, "stop() from inside a step");
    m_call = &call;
    abort(0);
    m_call = nullptr;
}

std::uint32_t BehaviorRunner::childOf(std::uint32_t node, std::uint32_t index) const
{
    return m_tree->children[m_tree->nodes[node].firstChild + index];
}

NodeStatus BehaviorRunner::stepNode(std::uint32_t node)
{
    State& state = m_states[node];
    const bool entering = !state.active;
    if (entering)
    {
        state.active = true;
        state.child = 0;
        state.count = 0;
        state.elapsed = 0.0F;
        ++m_trace[node].runs;
    }
    const NodeStatus status = runNode(node, entering);
    state.active = status == NodeStatus::Running;
    record(node, status, entering);
    return status;
}

NodeStatus BehaviorRunner::runNode(std::uint32_t node, bool entering)
{
    const BehaviorNode& source = m_tree->nodes[node].node;
    State& state = m_states[node];
    switch (source.kind)
    {
        case NodeKind::Selector:
            return runSelector(node, entering);
        case NodeKind::Sequence:
            return runSequence(node, entering);
        case NodeKind::Parallel:
            return runParallel(node, entering);
        case NodeKind::Invert:
        case NodeKind::Succeed:
        case NodeKind::Repeat:
        case NodeKind::Cooldown:
        case NodeKind::TimeLimit:
        case NodeKind::Subtree:
            return runDecorator(node, entering);
        case NodeKind::Condition:
            return conditionHolds(node) ? NodeStatus::Success : NodeStatus::Failure;
        case NodeKind::Action:
            return runAction(node, entering);
        case NodeKind::Wait:
            if (entering)
            {
                state.duration = source.seconds + m_random.range(-source.variation, source.variation);
            }
            else
            {
                state.elapsed += m_delta;
            }
            return state.elapsed >= state.duration ? NodeStatus::Success : NodeStatus::Running;
        case NodeKind::SetValue:
            // Can't fail: compiling checked the key and the value's type.
            static_cast<void>(m_blackboard.set(source.key, resolved(source.value)));
            return NodeStatus::Success;
    }
    return NodeStatus::Failure;
}

NodeStatus BehaviorRunner::runSelector(std::uint32_t node, bool entering)
{
    State& state = m_states[node];
    const std::uint32_t count = m_tree->nodes[node].childCount;
    if (!entering)
    {
        // Has something more important than the running child become possible?
        for (std::uint32_t i = 0; i < state.child; ++i)
        {
            const std::uint32_t child = childOf(node, i);
            const Guard held = guard(child);
            if (held != Guard::Pass)
            {
                m_states[child].blocked = false;
            }
            else if (!m_states[child].blocked)
            {
                abort(childOf(node, state.child));
                state.child = i;
                break;
            }
        }
    }
    for (; state.child < count; ++state.child)
    {
        const std::uint32_t child = childOf(node, state.child);
        const NodeStatus status = stepNode(child);
        if (status != NodeStatus::Failure)
        {
            return status;
        }
        // It failed though its conditions hold: it would take over again next step, only to fail again.
        m_states[child].blocked = guard(child) == Guard::Pass;
    }
    return NodeStatus::Failure;
}

NodeStatus BehaviorRunner::runSequence(std::uint32_t node, bool entering)
{
    State& state = m_states[node];
    const std::uint32_t count = m_tree->nodes[node].childCount;
    if (!entering)
    {
        // Does what led to the running child still hold?
        for (std::uint32_t i = 0; i < state.child; ++i)
        {
            const std::uint32_t child = childOf(node, i);
            if (m_tree->nodes[child].test && guard(child) == Guard::Fail)
            {
                abort(childOf(node, state.child));
                return NodeStatus::Failure;
            }
        }
    }
    for (; state.child < count; ++state.child)
    {
        const NodeStatus status = stepNode(childOf(node, state.child));
        if (status != NodeStatus::Success)
        {
            return status;
        }
    }
    return NodeStatus::Success;
}

NodeStatus BehaviorRunner::runParallel(std::uint32_t node, bool entering)
{
    const CompiledNode& compiled = m_tree->nodes[node];
    if (entering)
    {
        for (std::uint32_t i = 0; i < compiled.childCount; ++i)
        {
            m_states[childOf(node, i)].done = NodeStatus::Inactive;
        }
    }
    const auto stopOthers = [&]
    {
        for (std::uint32_t i = 0; i < compiled.childCount; ++i)
        {
            abort(childOf(node, i));
        }
    };
    bool allDone = true;
    for (std::uint32_t i = 0; i < compiled.childCount; ++i)
    {
        const std::uint32_t child = childOf(node, i);
        if (m_states[child].done == NodeStatus::Success)
        {
            continue;
        }
        const NodeStatus status = stepNode(child);
        if (status == NodeStatus::Running)
        {
            allDone = false;
            continue;
        }
        m_states[child].done = status;
        if (status == NodeStatus::Failure || (compiled.node.untilFirst && i == 0))
        {
            stopOthers();
            return status;
        }
    }
    return allDone ? NodeStatus::Success : NodeStatus::Running;
}

NodeStatus BehaviorRunner::runDecorator(std::uint32_t node, bool entering)
{
    const BehaviorNode& source = m_tree->nodes[node].node;
    State& state = m_states[node];
    const std::uint32_t child = childOf(node, 0);
    if (source.kind == NodeKind::Cooldown && entering && m_time < state.readyAt)
    {
        return NodeStatus::Failure;
    }
    if (source.kind == NodeKind::TimeLimit && !entering)
    {
        state.elapsed += m_delta;
        if (state.elapsed > source.seconds)
        {
            abort(child);
            return NodeStatus::Failure;
        }
    }
    const NodeStatus status = stepNode(child);
    if (status == NodeStatus::Running)
    {
        return status;
    }
    switch (source.kind)
    {
        case NodeKind::Invert:
            return status == NodeStatus::Success ? NodeStatus::Failure : NodeStatus::Success;
        case NodeKind::Succeed:
            return NodeStatus::Success;
        case NodeKind::Repeat:
            if (status == NodeStatus::Failure)
            {
                return status;
            }
            // Once per step: a child that's done at once would otherwise never let the step end.
            if (state.count < std::numeric_limits<std::int32_t>::max())
            {
                ++state.count;
            }
            return source.count > 0 && state.count >= source.count ? NodeStatus::Success : NodeStatus::Running;
        case NodeKind::Cooldown:
            state.readyAt = m_time + static_cast<double>(source.seconds);
            return status;
        default:
            return status;
    }
}

NodeStatus BehaviorRunner::runAction(std::uint32_t node, bool entering)
{
    if (entering)
    {
        callAction(node, BehaviorCall::Stage::Start, NodeStatus::Inactive);
    }
    const BehaviorNode& source = m_tree->nodes[node].node;
    const Scripting::ScriptRecord arguments = argumentsOf(source);
    const NodeStatus status = (*m_call)({.stage = BehaviorCall::Stage::Step, .node = source, .arguments = arguments});
    if (status != NodeStatus::Running)
    {
        callAction(node, BehaviorCall::Stage::Stop, status);
    }
    return status;
}

BehaviorRunner::Guard BehaviorRunner::guard(std::uint32_t node)
{
    const CompiledNode& compiled = m_tree->nodes[node];
    switch (compiled.node.kind)
    {
        case NodeKind::Condition:
            if (!compiled.test)
            {
                return Guard::None;
            }
            {
                const bool holds = conditionHolds(node);
                // Shown as checked, but not an event: nothing was started.
                m_trace[node].status = holds ? NodeStatus::Success : NodeStatus::Failure;
                m_trace[node].time = m_time;
                return holds ? Guard::Pass : Guard::Fail;
            }
        case NodeKind::Selector:
        {
            // Possible when any child is; an unguarded child says nothing.
            Guard result = Guard::Fail;
            for (std::uint32_t i = 0; i < compiled.childCount; ++i)
            {
                const Guard child = guard(childOf(node, i));
                if (child == Guard::Pass)
                {
                    return child;
                }
                result = child == Guard::None ? child : result;
            }
            return result;
        }
        case NodeKind::Sequence:
        {
            // The conditions up to the first child that does something, and that child's own.
            Guard result = Guard::None;
            for (std::uint32_t i = 0; i < compiled.childCount; ++i)
            {
                const std::uint32_t child = childOf(node, i);
                const Guard held = guard(child);
                if (held == Guard::Fail)
                {
                    return held;
                }
                result = held == Guard::Pass ? held : result;
                if (!m_tree->nodes[child].test)
                {
                    break;
                }
            }
            return result;
        }
        case NodeKind::Parallel:
        {
            Guard result = Guard::None;
            for (std::uint32_t i = 0; i < compiled.childCount; ++i)
            {
                const Guard child = guard(childOf(node, i));
                if (child == Guard::Fail)
                {
                    return child;
                }
                result = child == Guard::Pass ? child : result;
            }
            return result;
        }
        case NodeKind::Invert:
        {
            // Only a test can be turned around: what an action will return isn't known.
            if (!compiled.test)
            {
                return Guard::None;
            }
            return guard(childOf(node, 0)) == Guard::Pass ? Guard::Fail : Guard::Pass;
        }
        case NodeKind::Succeed:
            return compiled.test ? Guard::Pass : guard(childOf(node, 0));
        case NodeKind::Cooldown:
        {
            // Being ready again is a condition too: "attack every 3 seconds" interrupts circling around.
            if (m_time < m_states[node].readyAt)
            {
                return Guard::Fail;
            }
            const Guard child = guard(childOf(node, 0));
            return child == Guard::None ? Guard::Pass : child;
        }
        case NodeKind::Repeat:
        case NodeKind::TimeLimit:
        case NodeKind::Subtree:
            return guard(childOf(node, 0));
        case NodeKind::Action:
        case NodeKind::Wait:
        case NodeKind::SetValue:
            break;
    }
    return Guard::None;
}

bool BehaviorRunner::conditionHolds(std::uint32_t node)
{
    const BehaviorNode& source = m_tree->nodes[node].node;
    if (!source.function.empty())
    {
        const Scripting::ScriptRecord arguments = argumentsOf(source);
        return (*m_call)({.stage = BehaviorCall::Stage::Test, .node = source, .arguments = arguments}) ==
               NodeStatus::Success;
    }
    const Result<Value> held = m_blackboard.get(source.key);
    if (!held)
    {
        return false; // compiling checked it
    }
    switch (source.compare)
    {
        case Comparison::IsSet:
            return isSet(*held);
        case Comparison::NotSet:
            return !isSet(*held);
        default:
            break;
    }
    Value other = resolved(source.value);
    for (const BlackboardKey& key : m_blackboard.values())
    {
        if (key.name == source.key)
        {
            other = valueAs(other, key.type).value_or(Value{});
        }
    }
    if (source.compare == Comparison::Equal || source.compare == Comparison::NotEqual)
    {
        return (*held == other) == (source.compare == Comparison::Equal);
    }
    const auto* left = std::get_if<double>(&*held);
    const auto* right = std::get_if<double>(&other);
    if (left == nullptr || right == nullptr)
    {
        return false;
    }
    switch (source.compare)
    {
        case Comparison::Less:
            return *left < *right;
        case Comparison::LessEqual:
            return *left <= *right;
        case Comparison::Greater:
            return *left > *right;
        case Comparison::GreaterEqual:
            return *left >= *right;
        default:
            return false;
    }
}

void BehaviorRunner::abort(std::uint32_t node)
{
    // Depth-first order backwards: children before their parents.
    for (std::uint32_t i = m_tree->nodes[node].end; i-- > node;)
    {
        State& state = m_states[i];
        if (!state.active)
        {
            continue;
        }
        state.active = false;
        const BehaviorNode& source = m_tree->nodes[i].node;
        if (source.kind == NodeKind::Cooldown)
        {
            state.readyAt = m_time + static_cast<double>(source.seconds);
        }
        else if (source.kind == NodeKind::Action)
        {
            callAction(i, BehaviorCall::Stage::Stop, NodeStatus::Interrupted);
        }
        record(i, NodeStatus::Interrupted, false);
    }
}

void BehaviorRunner::callAction(std::uint32_t node, BehaviorCall::Stage stage, NodeStatus result)
{
    const BehaviorNode& source = m_tree->nodes[node].node;
    const Scripting::ScriptRecord arguments = argumentsOf(source);
    static_cast<void>((*m_call)({.stage = stage, .node = source, .arguments = arguments, .result = result}));
}

Scripting::ScriptRecord BehaviorRunner::argumentsOf(const BehaviorNode& node) const
{
    Scripting::ScriptRecord arguments = node.arguments;
    for (Scripting::ScriptField& argument : arguments.fields)
    {
        argument.value = resolved(argument.value);
    }
    return arguments;
}

Value BehaviorRunner::resolved(const Value& value) const
{
    const std::string_view key = referencedKey(value);
    return key.empty() ? value : m_blackboard.get(key).value_or(Value{});
}

void BehaviorRunner::record(std::uint32_t node, NodeStatus status, bool entering)
{
    NodeTrace& trace = m_trace[node];
    const bool changed = trace.status != status;
    trace.status = status;
    trace.time = m_time;
    // Running again and again is one event, and so is ending at once the same way as before.
    if (status == NodeStatus::Running ? !entering : (entering && !changed))
    {
        return;
    }
    if (m_events.size() == c_maxBehaviorEvents)
    {
        m_events.pop_front();
    }
    m_events.push_back({.time = m_time, .node = node, .status = status});
}
} // namespace Meow2::Ai
