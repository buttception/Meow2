// Running behaviour trees: every kind of node, interruption, sub-trees and what's recorded. The "scripts" are a table
// of answers and a list of calls.

#include <Meow2/Ai/BehaviorRunner.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Ai;

constexpr NodeStatus c_running = NodeStatus::Running;
constexpr NodeStatus c_success = NodeStatus::Success;
constexpr NodeStatus c_failure = NodeStatus::Failure;

/// @brief Trees by ID, answers by function, and the calls made.
class BehaviorRunnerTest : public testing::Test
{
protected:
    /// @brief Adds a tree.
    AssetId add(BehaviorTree tree)
    {
        const AssetId id{m_ids.next(IdKind::Asset)};
        m_trees[id] = std::make_shared<const BehaviorTree>(std::move(tree));
        return id;
    }

    Result<std::shared_ptr<const CompiledTree>> compile(AssetId id)
    {
        return compileBehaviorTree(id,
                                   [this](AssetId wanted) -> Result<std::shared_ptr<const BehaviorTree>>
                                   {
                                       const auto found = m_trees.find(wanted);
                                       if (found == m_trees.end())
                                       {
                                           return fail(ErrorCode::NotFound, "no such tree");
                                       }
                                       return found->second;
                                   });
    }

    /// @brief Makes the runner for a tree.
    void start(BehaviorTree tree)
    {
        const Result<std::shared_ptr<const CompiledTree>> compiled = compile(add(std::move(tree)));
        ASSERT_TRUE(compiled.has_value()) << compiled.error().message;
        m_runner = std::make_unique<BehaviorRunner>(*compiled, 1);
    }

    /// @brief One step of `seconds`; clears the calls first.
    NodeStatus step(float seconds = 0.1F)
    {
        m_calls.clear();
        return m_runner->step(seconds, m_call);
    }

    /// @brief How a node of the outermost file last ended.
    NodeStatus statusOf(std::int32_t id) const
    {
        const std::vector<CompiledNode>& nodes = m_runner->tree()->nodes;
        for (std::size_t i = 0; i < nodes.size(); ++i)
        {
            if (nodes[i].tree == 0 && nodes[i].node.id == id)
            {
                return m_runner->trace()[i].status;
            }
        }
        return NodeStatus::Inactive;
    }

    static BehaviorNode action(std::int32_t id, std::string function)
    {
        return {.id = id, .kind = NodeKind::Action, .function = std::move(function)};
    }

    static BehaviorNode isSet(std::int32_t id, std::string key, bool once = false)
    {
        return {.id = id, .kind = NodeKind::Condition, .key = std::move(key), .once = once};
    }

    static BehaviorNode parent(std::int32_t id, NodeKind kind, std::vector<std::int32_t> children)
    {
        return {.id = id, .kind = kind, .children = std::move(children)};
    }

    static BlackboardKey flag(std::string name)
    {
        return {.name = std::move(name), .type = KeyType::Bool, .value = Value{false}};
    }

    /// @brief The guard: chase while alert, otherwise patrol.
    static BehaviorTree guard(bool once = false)
    {
        return {.root = 1,
                .keys = {flag("alert")},
                .nodes = {parent(1, NodeKind::Selector, {2, 5}), parent(2, NodeKind::Sequence, {3, 4}),
                          isSet(3, "alert", once), action(4, "chase"), action(5, "patrol")}};
    }

    void set(std::string_view key, const Value& value)
    {
        ASSERT_TRUE(m_runner->blackboard().set(key, value).has_value());
    }

    std::map<std::string, NodeStatus> m_answers; ///< By function; Success when it has none.
    std::vector<std::string> m_calls;            ///< `walk`, `walk+` for start, `walk-interrupted` for stop, `walk?`.
    Scripting::ScriptRecord m_arguments;         ///< Of the last step or test.
    std::unique_ptr<BehaviorRunner> m_runner;
    CallBehavior m_call = [this](const BehaviorCall& call)
    {
        const std::string& name = call.node.function;
        const auto answer = m_answers.find(name);
        const NodeStatus status = answer == m_answers.end() ? c_success : answer->second;
        switch (call.stage)
        {
            case BehaviorCall::Stage::Test:
                m_calls.push_back(name + "?");
                m_arguments = call.arguments;
                break;
            case BehaviorCall::Stage::Start:
                m_calls.push_back(name + "+");
                break;
            case BehaviorCall::Stage::Step:
                m_calls.push_back(name);
                m_arguments = call.arguments;
                break;
            case BehaviorCall::Stage::Stop:
                m_calls.push_back(name + "-" + std::string{nodeStatusName(call.result)});
                break;
        }
        return status;
    };

private:
    UuidGenerator m_ids;
    std::map<AssetId, std::shared_ptr<const BehaviorTree>> m_trees;
};

using Calls = std::vector<std::string>;

TEST_F(BehaviorRunnerTest, Composites)
{
    start({.root = 1,
           .nodes = {parent(1, NodeKind::Selector, {2, 3, 4}), action(2, "a"), action(3, "b"), action(4, "c")}});
    m_answers = {{"a", c_failure}, {"b", c_running}};
    EXPECT_EQ(step(), c_running);
    EXPECT_EQ(m_calls, (Calls{"a+", "a", "a-failure", "b+", "b"}));
    m_answers["b"] = c_failure;
    EXPECT_EQ(step(), c_success); // goes on from b, not from a
    EXPECT_EQ(m_calls, (Calls{"b", "b-failure", "c+", "c", "c-success"}));

    start({.root = 1,
           .nodes = {parent(1, NodeKind::Sequence, {2, 3, 4}), action(2, "a"), action(3, "b"), action(4, "c")}});
    m_answers = {{"b", c_running}};
    EXPECT_EQ(step(), c_running);
    EXPECT_EQ(m_calls, (Calls{"a+", "a", "a-success", "b+", "b"}));
    m_answers["b"] = c_failure;
    EXPECT_EQ(step(), c_failure);
    EXPECT_EQ(m_calls, (Calls{"b", "b-failure"}));

    start({.root = 1, .nodes = {parent(1, NodeKind::Parallel, {2, 3}), action(2, "a"), action(3, "b")}});
    m_answers = {{"b", c_running}};
    EXPECT_EQ(step(), c_running);
    EXPECT_EQ(step(), c_running);
    EXPECT_EQ(m_calls, (Calls{"b"})); // a is done
    m_answers["b"] = c_success;
    EXPECT_EQ(step(), c_success);
    m_answers = {{"a", c_running}, {"b", c_failure}};
    EXPECT_EQ(step(), c_failure);
    EXPECT_EQ(m_calls, (Calls{"a+", "a", "b+", "b", "b-failure", "a-interrupted"}));

    BehaviorTree first{.root = 1, .nodes = {parent(1, NodeKind::Parallel, {2, 3}), action(2, "a"), action(3, "b")}};
    first.nodes[0].untilFirst = true;
    start(first);
    m_answers = {{"a", c_running}, {"b", c_success}};
    EXPECT_EQ(step(), c_running);
    m_answers = {{"a", c_success}, {"b", c_running}};
    EXPECT_EQ(step(), c_success);
}

TEST_F(BehaviorRunnerTest, Decorators)
{
    start({.root = 1, .nodes = {parent(1, NodeKind::Invert, {2}), action(2, "a")}});
    EXPECT_EQ(step(), c_failure);
    m_answers = {{"a", c_failure}};
    EXPECT_EQ(step(), c_success);

    start({.root = 1, .nodes = {parent(1, NodeKind::Succeed, {2}), action(2, "a")}});
    EXPECT_EQ(step(), c_success);

    BehaviorTree repeat{.root = 1, .nodes = {parent(1, NodeKind::Repeat, {2}), action(2, "a")}};
    repeat.nodes[0].count = 3;
    start(repeat);
    m_answers.clear();
    EXPECT_EQ(step(), c_running); // one time per step
    EXPECT_EQ(step(), c_running);
    EXPECT_EQ(step(), c_success);
    repeat.nodes[0].count = 0;
    start(repeat);
    for (int i = 0; i < 50; ++i)
    {
        EXPECT_EQ(step(), c_running);
    }
    m_answers = {{"a", c_failure}};
    EXPECT_EQ(step(), c_failure);

    BehaviorTree cooldown{.root = 1, .nodes = {parent(1, NodeKind::Cooldown, {2}), action(2, "a")}};
    cooldown.nodes[0].seconds = 1.0F;
    start(cooldown);
    m_answers.clear();
    EXPECT_EQ(step(0.5F), c_success);
    EXPECT_EQ(step(0.5F), c_failure);
    EXPECT_TRUE(m_calls.empty());
    EXPECT_EQ(step(0.5F), c_success);

    BehaviorTree limit{.root = 1, .nodes = {parent(1, NodeKind::TimeLimit, {2}), action(2, "a")}};
    limit.nodes[0].seconds = 1.0F;
    start(limit);
    m_answers = {{"a", c_running}};
    EXPECT_EQ(step(0.75F), c_running); // starts here: the time counts from now
    EXPECT_EQ(step(0.75F), c_running);
    EXPECT_EQ(step(0.75F), c_failure);
    EXPECT_EQ(m_calls, (Calls{"a-interrupted"}));

    start({.root = 1, .nodes = {{.id = 1, .kind = NodeKind::Wait, .seconds = 1.0F}}});
    EXPECT_EQ(step(0.5F), c_running);
    EXPECT_EQ(step(0.5F), c_running);
    EXPECT_EQ(step(0.5F), c_success);
}

TEST_F(BehaviorRunnerTest, ConditionsAndValues)
{
    const std::vector<BlackboardKey> keys{
        {.name = "health", .type = KeyType::Number, .value = Value{0.5}},
        {.name = "limit", .type = KeyType::Number, .value = Value{0.5}},
        {.name = "home", .type = KeyType::Vector, .value = emptyValue(KeyType::Vector)}};
    const auto holds = [&](Comparison compare, Value value)
    {
        start({.root = 1,
               .keys = keys,
               .nodes = {{.id = 1, .kind = NodeKind::Condition, .key = "health", .compare = compare, .value = value}}});
        return step() == c_success;
    };
    EXPECT_TRUE(holds(Comparison::IsSet, {}));
    EXPECT_FALSE(holds(Comparison::NotSet, {}));
    EXPECT_TRUE(holds(Comparison::Less, Value{0.6}));
    EXPECT_FALSE(holds(Comparison::Less, Value{std::string{"$limit"}}));
    EXPECT_TRUE(holds(Comparison::LessEqual, Value{std::string{"$limit"}}));
    EXPECT_TRUE(holds(Comparison::Equal, Value{0.5}));
    EXPECT_TRUE(holds(Comparison::NotEqual, Value{std::int64_t{1}}));
    EXPECT_TRUE(holds(Comparison::Greater, Value{std::int64_t{0}}));
    EXPECT_FALSE(holds(Comparison::GreaterEqual, Value{0.51}));

    // A value is written, then given to an action by its key.
    BehaviorNode walk = action(3, "walk");
    walk.arguments.fields = {{.name = "speed", .value = Value{2.0}},
                             {.name = "to", .value = Value{std::string{"$home"}}}};
    const Value home{std::vector<double>{1.0, 2.0, 3.0}};
    start({.root = 1,
           .keys = keys,
           .nodes = {parent(1, NodeKind::Sequence, {2, 3}),
                     {.id = 2, .kind = NodeKind::SetValue, .key = "home", .value = home},
                     walk}});
    EXPECT_EQ(step(), c_success);
    ASSERT_EQ(m_arguments.fields.size(), 2U);
    EXPECT_EQ(m_arguments.fields[0].value, Value{2.0});
    EXPECT_EQ(m_arguments.fields[1].value, home);
}

TEST_F(BehaviorRunnerTest, HigherBranchInterrupts)
{
    start(guard());
    m_answers = {{"patrol", c_running}, {"chase", c_running}};
    EXPECT_EQ(step(), c_running);
    EXPECT_EQ(m_calls, (Calls{"patrol+", "patrol"}));
    EXPECT_EQ(step(), c_running);
    EXPECT_EQ(m_calls, (Calls{"patrol"}));

    set("alert", Value{true});
    EXPECT_EQ(step(), c_running);
    EXPECT_EQ(m_calls, (Calls{"patrol-interrupted", "chase+", "chase"}));
    EXPECT_EQ(statusOf(5), NodeStatus::Interrupted);
    EXPECT_EQ(statusOf(4), c_running);

    // stop() tells the running action, and the next step starts at the root.
    m_calls.clear();
    m_runner->stop(m_call);
    EXPECT_EQ(m_calls, (Calls{"chase-interrupted"}));
    m_runner->restart();
    step();
    EXPECT_EQ(m_calls, (Calls{"chase+", "chase"}));
    m_runner->restart();
    step();
    EXPECT_EQ(m_calls, (Calls{"chase-interrupted", "chase+", "chase"}));
}

TEST_F(BehaviorRunnerTest, FailedBranchDoesntFlicker)
{
    start(guard());
    set("alert", Value{true});
    m_answers = {{"patrol", c_running}, {"chase", c_failure}};
    step();
    EXPECT_EQ(m_calls, (Calls{"chase+", "chase", "chase-failure", "patrol+", "patrol"}));
    for (int i = 0; i < 5; ++i)
    {
        step();
        EXPECT_EQ(m_calls, (Calls{"patrol"})); // alert still holds, but chasing just failed
    }
    set("alert", Value{false});
    step();
    set("alert", Value{true});
    m_answers["chase"] = c_running;
    step();
    EXPECT_EQ(m_calls, (Calls{"patrol-interrupted", "chase+", "chase"}));
}

TEST_F(BehaviorRunnerTest, CooldownInterruptsWhenReady)
{
    BehaviorTree tree{.root = 1,
                      .nodes = {parent(1, NodeKind::Selector, {2, 4}), parent(2, NodeKind::Cooldown, {3}),
                                action(3, "attack"), action(4, "circle")}};
    tree.nodes[1].seconds = 1.0F;
    start(tree);
    m_answers = {{"attack", c_failure}, {"circle", c_running}};
    step(0.5F);
    EXPECT_EQ(m_calls, (Calls{"attack+", "attack", "attack-failure", "circle+", "circle"}));
    step(0.5F);
    EXPECT_EQ(m_calls, (Calls{"circle"}));
    m_answers["attack"] = c_running;
    step(0.5F);
    EXPECT_EQ(m_calls, (Calls{"circle-interrupted", "attack+", "attack"}));
}

TEST_F(BehaviorRunnerTest, LostConditionAborts)
{
    start(guard());
    m_answers = {{"patrol", c_running}, {"chase", c_running}};
    set("alert", Value{true});
    step();
    set("alert", Value{false});
    EXPECT_EQ(step(), c_running);
    EXPECT_EQ(m_calls, (Calls{"chase-interrupted", "patrol+", "patrol"}));

    start(guard(true)); // once: checked on the way in only
    set("alert", Value{true});
    step();
    set("alert", Value{false});
    step();
    EXPECT_EQ(m_calls, (Calls{"chase"}));
}

TEST_F(BehaviorRunnerTest, SubtreesAndSharedNodes)
{
    // The sub-tree is used twice, and so is a node of the outer tree: each place has its own state.
    BehaviorTree inner{.root = 7,
                       .keys = {flag("alert"), flag("inner")},
                       .nodes = {parent(7, NodeKind::Repeat, {8}), action(8, "wave")}};
    inner.nodes[0].count = 2;
    const AssetId innerId = add(inner);
    start({.root = 1,
           .keys = {flag("alert")},
           .nodes = {parent(1, NodeKind::Parallel, {2, 3, 4, 4}),
                     {.id = 2, .kind = NodeKind::Subtree, .tree = innerId},
                     {.id = 3, .kind = NodeKind::Subtree, .tree = innerId},
                     action(4, "nod")}});
    const CompiledTree& compiled = *m_runner->tree();
    EXPECT_EQ(compiled.nodes.size(), 9U);
    EXPECT_EQ(compiled.trees.size(), 2U);
    EXPECT_EQ(compiled.keys.size(), 2U);
    EXPECT_EQ(step(), c_running);
    EXPECT_EQ(std::ranges::count(m_calls, "wave"), 2);
    EXPECT_EQ(std::ranges::count(m_calls, "nod"), 2);
    EXPECT_EQ(step(), c_success);

    const auto refused = [this](const BehaviorTree& tree, std::string_view message)
    {
        const Result<std::shared_ptr<const CompiledTree>> made = compile(add(tree));
        ASSERT_FALSE(made.has_value());
        EXPECT_NE(made.error().message.find(message), std::string::npos) << made.error().message;
    };
    refused({.root = 1,
             .nodes = {{.id = 1, .kind = NodeKind::Subtree, .tree = AssetId{UuidGenerator{}.next(IdKind::Asset)}}}},
            "node 1: sub-tree: no such tree");
    refused({.root = 1,
             .keys = {{.name = "alert", .type = KeyType::Text, .value = Value{std::string{}}}},
             .nodes = {{.id = 1, .kind = NodeKind::Subtree, .tree = innerId}}},
            "key \"alert\"");
    refused({.root = 1, .nodes = {parent(1, NodeKind::Invert, {})}}, "node 1: invert needs one child");

    // Doubling at every level: small in the file, far too large unfolded.
    BehaviorTree doubling{.root = 1, .nodes = {}};
    for (std::int32_t i = 1; i <= 20; ++i)
    {
        doubling.nodes.push_back(parent(i, NodeKind::Sequence, {i + 1, i + 1}));
    }
    doubling.nodes.push_back(action(21, "a"));
    refused(doubling, "too large");
}

TEST_F(BehaviorRunnerTest, SubtreeInItselfIsRefused)
{
    UuidGenerator ids;
    const AssetId id{ids.next(IdKind::Asset)};
    const auto tree = std::make_shared<const BehaviorTree>(
        BehaviorTree{.root = 1, .nodes = {{.id = 1, .kind = NodeKind::Subtree, .tree = id}}});
    const Result<std::shared_ptr<const CompiledTree>> made =
        compileBehaviorTree(id, [&](AssetId) -> Result<std::shared_ptr<const BehaviorTree>> { return tree; });
    ASSERT_FALSE(made.has_value());
    EXPECT_NE(made.error().message.find("contains itself"), std::string::npos) << made.error().message;
}

TEST_F(BehaviorRunnerTest, Records)
{
    start(guard());
    m_answers = {{"patrol", c_running}, {"chase", c_running}};
    for (int i = 0; i < 10; ++i)
    {
        step();
    }
    // The condition's failure once, and patrol's start: not again each step.
    const auto countOf = [this](std::string_view function, NodeStatus status)
    {
        return std::ranges::count_if(
            m_runner->events(), [&](const BehaviorEvent& event)
            { return m_runner->tree()->nodes[event.node].node.function == function && event.status == status; });
    };
    EXPECT_EQ(countOf("patrol", c_running), 1);
    EXPECT_LE(m_runner->events().size(), 5U);
    EXPECT_EQ(statusOf(1), c_running);
    EXPECT_EQ(statusOf(2), c_failure);
    EXPECT_EQ(statusOf(3), c_failure);
    EXPECT_EQ(statusOf(4), NodeStatus::Inactive);
    EXPECT_NEAR(m_runner->time(), 1.0, 1e-5);
    EXPECT_NEAR(m_runner->trace()[0].time, 1.0, 1e-5);

    for (int i = 0; i < 300; ++i)
    {
        set("alert", Value{i % 2 == 0});
        step();
    }
    EXPECT_EQ(m_runner->events().size(), c_maxBehaviorEvents);
    EXPECT_TRUE(std::ranges::is_sorted(m_runner->events(), {}, &BehaviorEvent::time));
    EXPECT_GT(countOf("chase", NodeStatus::Interrupted), 10);
}
} // namespace
