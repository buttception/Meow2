#pragma once

/// @file
/// @brief BehaviorRunner: runs a behaviour tree for one character and records what it did.
/// @see docs/wiki/BehaviorTrees.md

#include <Meow2/Ai/BehaviorTree.h>
#include <Meow2/Ai/Blackboard.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Math/Random.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Ai
{
/// @brief How a node stands, or how it last ended.
enum class NodeStatus : std::uint8_t
{
    Inactive,   ///< Never ran.
    Running,    ///< Not done yet.
    Success,    ///< Did what it's for.
    Failure,    ///< Couldn't.
    Interrupted ///< Was stopped before it was done: something more important came up, or a condition no longer held.
};

/// @brief A status's name: "inactive", "running", "success", "failure", "interrupted".
/// @param status The status.
/// @return Its name.
[[nodiscard]] std::string_view nodeStatusName(NodeStatus status) noexcept;

/// @brief One node of a CompiledTree. Plain data.
struct CompiledNode
{
    BehaviorNode node;            ///< The file's node.
    std::uint32_t tree = 0;       ///< Which file it's from: an index into CompiledTree::trees.
    std::uint32_t end = 0;        ///< One past its last descendant: the nodes are in depth-first order.
    std::uint32_t firstChild = 0; ///< Its children: CompiledTree::children from here,
    std::uint32_t childCount = 0; ///< this many.
    bool test = false;            ///< Made only of conditions (without `once`): safe to check at any time, so it can
                                  ///< interrupt.
};

/// @brief A tree ready to run: its sub-trees and shared nodes copied to every place they're used, so each place has
///        its own state. Plain data; immutable once made, and shared by every character that runs it.
struct CompiledTree
{
    std::vector<AssetId> trees{};          ///< The files it's made of, the tree itself first.
    std::vector<CompiledNode> nodes{};     ///< Depth-first; the root is the first.
    std::vector<std::uint32_t> children{}; ///< Every node's children, by index into `nodes`.
    std::vector<BlackboardKey> keys{};     ///< The keys of all files; the outermost file's default counts.
};

/// @brief The most nodes a compiled tree has: sub-trees and shared nodes multiply.
inline constexpr std::size_t c_maxCompiledNodes = 4096;

/// @brief The deepest a compiled tree nests (stepping it is recursive).
inline constexpr std::size_t c_maxTreeDepth = 128;

/// @brief Reads a tree by ID, for sub-trees.
using LoadTree = std::function<Result<std::shared_ptr<const BehaviorTree>>(AssetId tree)>;

/// @brief Makes a tree ready to run: checks it (checkBehaviorTree()) and every sub-tree it uses, and copies them in.
/// @param tree The tree's ID.
/// @param load Reads trees.
/// @return The compiled tree; the first problem as an error (`node 3: ...`), also for a sub-tree that contains itself,
///         keys of the same name and different types, and trees that are too large.
[[nodiscard]] Result<std::shared_ptr<const CompiledTree>> compileBehaviorTree(AssetId tree, const LoadTree& load);

/// @brief What a BehaviorRunner asks of the entity's scripts. Plain data.
struct BehaviorCall
{
    /// @brief Why the function is called.
    enum class Stage : std::uint8_t
    {
        Test,  ///< A condition: does it hold? Answer Success or Failure.
        Start, ///< An action begins (`patrolStart`); the answer isn't used.
        Step,  ///< One step of an action: Running, Success or Failure.
        Stop   ///< An action ended (`patrolStop`), as `result` says; the answer isn't used.
    };

    Stage stage = Stage::Step;                ///< Why.
    const BehaviorNode& node;                 ///< The action or condition; its `function` is what to call.
    const Scripting::ScriptRecord& arguments; ///< Its arguments, blackboard keys already looked up.
    NodeStatus result = NodeStatus::Inactive; ///< Stage::Stop: Success, Failure or Interrupted.
};

/// @brief Answers a BehaviorCall.
using CallBehavior = std::function<NodeStatus(const BehaviorCall& call)>;

/// @brief What a runner knows of one node. Plain data.
struct NodeTrace
{
    NodeStatus status = NodeStatus::Inactive; ///< How it stands, or how it last ended.
    double time = 0.0;                        ///< When it last ran, in the runner's seconds (time()).
    std::uint64_t runs = 0;                   ///< How often it was started.
};

/// @brief Something a node did. Plain data.
struct BehaviorEvent
{
    double time = 0.0;                       ///< When, in the runner's seconds.
    std::uint32_t node = 0;                  ///< Which: an index into CompiledTree::nodes.
    NodeStatus status = NodeStatus::Running; ///< Running: it started and isn't done; otherwise how it ended.
};

/// @brief How many BehaviorEvents a runner keeps, the latest.
inline constexpr std::size_t c_maxBehaviorEvents = 256;

/// @brief Runs a tree for one character: its state, its blackboard and what it did.
///
/// Every step() goes down from the root to what's running and carries on there; when the root is done, the next step
/// starts again. **Interruption:** a running branch is left at once when
/// - a condition in front of a more important child of a Selector *becomes* true (the child takes over). A child that
///   failed though its condition held waits until the condition has been false once, so the two don't alternate;
/// - a condition before it in a Sequence no longer holds (the Sequence fails).
///
/// Conditions with `once` are left out of both. What's interrupted is stopped from the inside out, and its running
/// actions are told (BehaviorCall::Stage::Stop).
/// @par Thread safety
/// Not thread-safe; the main thread. The compiled tree is shared read-only.
class BehaviorRunner
{
public:
    /// @brief A character at the start of a tree.
    /// @param tree Its tree.
    /// @param seed For Wait's variation: the same seed waits the same times.
    BehaviorRunner(std::shared_ptr<const CompiledTree> tree, std::uint64_t seed);

    /// @brief One step.
    /// @param seconds The time since the last one.
    /// @param call    Calls the entity's scripts. It may use blackboard() and restart(), not step() or stop().
    /// @return How the root stands.
    NodeStatus step(float seconds, const CallBehavior& call);

    /// @brief Interrupts whatever runs; the next step starts at the root.
    /// @param call Calls the entity's scripts (the running actions' Stop).
    void stop(const CallBehavior& call);

    /// @brief Makes the next step begin with a stop(): for a script inside a step, which can't stop itself.
    void restart()
    {
        m_restart = true;
    }

    /// @brief The character's values.
    /// @return The blackboard; it stays where it is as long as the runner.
    [[nodiscard]] Blackboard& blackboard()
    {
        return m_blackboard;
    }

    /// @copydoc blackboard()
    [[nodiscard]] const Blackboard& blackboard() const
    {
        return m_blackboard;
    }

    /// @brief The tree it runs.
    /// @return The compiled tree.
    [[nodiscard]] const std::shared_ptr<const CompiledTree>& tree() const
    {
        return m_tree;
    }

    /// @brief What each node of the tree did, by index into CompiledTree::nodes.
    /// @return One entry per node.
    [[nodiscard]] std::span<const NodeTrace> trace() const
    {
        return m_trace;
    }

    /// @brief The latest starts and ends, oldest first, at most c_maxBehaviorEvents. A node that ends in the step it
    ///        starts, the same way as the last time, isn't repeated: a condition checked every step would fill it.
    /// @return The events.
    [[nodiscard]] const std::deque<BehaviorEvent>& events() const
    {
        return m_events;
    }

    /// @brief How long it has run.
    /// @return Seconds of steps.
    [[nodiscard]] double time() const
    {
        return m_time;
    }

private:
    /// @brief One node's state between steps. Plain data.
    struct State
    {
        bool active = false;  ///< Started and not done.
        bool blocked = false; ///< Failed while its condition held: it can't interrupt until it hasn't.
        NodeStatus done = NodeStatus::Inactive; ///< Under a Parallel: how it ended this time.
        std::uint32_t child = 0;                ///< Selector, Sequence: the child it's at.
        std::int32_t count = 0;                 ///< Repeat: how often its child succeeded.
        float elapsed = 0.0F;                   ///< Wait, TimeLimit: seconds since it started.
        float duration = 0.0F;                  ///< Wait: how long this time.
        double readyAt = 0.0;                   ///< Cooldown: when it may run again.
    };

    /// @brief What the conditions in front of a node say.
    enum class Guard : std::uint8_t
    {
        None, ///< There are none: it neither interrupts nor is interrupted by them.
        Pass, ///< They hold.
        Fail  ///< They don't.
    };

    [[nodiscard]] std::uint32_t childOf(std::uint32_t node, std::uint32_t index) const;
    [[nodiscard]] NodeStatus stepNode(std::uint32_t node);
    [[nodiscard]] NodeStatus runNode(std::uint32_t node, bool entering);
    [[nodiscard]] NodeStatus runSelector(std::uint32_t node, bool entering);
    [[nodiscard]] NodeStatus runSequence(std::uint32_t node, bool entering);
    [[nodiscard]] NodeStatus runParallel(std::uint32_t node, bool entering);
    [[nodiscard]] NodeStatus runDecorator(std::uint32_t node, bool entering);
    [[nodiscard]] NodeStatus runAction(std::uint32_t node, bool entering);
    [[nodiscard]] Guard guard(std::uint32_t node);
    [[nodiscard]] bool conditionHolds(std::uint32_t node);
    void abort(std::uint32_t node);
    void callAction(std::uint32_t node, BehaviorCall::Stage stage, NodeStatus result);
    [[nodiscard]] Scripting::ScriptRecord argumentsOf(const BehaviorNode& node) const;
    [[nodiscard]] Value resolved(const Value& value) const;
    void record(std::uint32_t node, NodeStatus status, bool entering);

    std::shared_ptr<const CompiledTree> m_tree;
    Blackboard m_blackboard;
    std::vector<State> m_states;    ///< By node.
    std::vector<NodeTrace> m_trace; ///< By node.
    std::deque<BehaviorEvent> m_events;
    Math::Random m_random;
    const CallBehavior* m_call = nullptr; ///< During step() and stop().
    float m_delta = 0.0F;                 ///< This step's seconds.
    double m_time = 0.0;
    bool m_restart = false;
};
} // namespace Meow2::Ai
