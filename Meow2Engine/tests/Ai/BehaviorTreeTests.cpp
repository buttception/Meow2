// Behaviour tree files, their checks, and the blackboard.

#include <Meow2/Ai/BehaviorTree.h>
#include <Meow2/Ai/Blackboard.h>

#include <gtest/gtest.h>

#include <format>
#include <string>
#include <vector>

namespace
{
using namespace Meow2;
using namespace Meow2::Ai;

/// @brief Whether a problem is reported for a node with a text in it.
bool reports(const BehaviorTree& tree, std::int32_t node, std::string_view text)
{
    for (const TreeProblem& problem : checkBehaviorTree(tree))
    {
        if (problem.node == node && problem.message.find(text) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

TEST(BehaviorTreeFile, RoundTrips)
{
    UuidGenerator ids;
    BehaviorTree tree;
    tree.root = 1;
    tree.keys = {{.name = "alert", .type = KeyType::Bool, .value = Value{true}},
                 {.name = "health", .type = KeyType::Number, .value = Value{0.1}},
                 {.name = "say", .type = KeyType::Text, .value = Value{std::string{"a \"b\"\n\\é"}}},
                 {.name = "home", .type = KeyType::Vector, .value = Value{std::vector<double>{1.0, 2.5, -3.0}}},
                 {.name = "enemy", .type = KeyType::Entity, .value = emptyValue(KeyType::Entity)}};
    tree.nodes = {
        {.id = 1, .kind = NodeKind::Selector, .children = {2, 3, 4}, .comment = "Brain", .position = {10.5F, -20.0F}},
        {.id = 2, .kind = NodeKind::Sequence, .children = {5, 6}},
        {.id = 3, .kind = NodeKind::Parallel, .children = {7, 8}, .untilFirst = true},
        {.id = 4, .kind = NodeKind::Invert, .children = {9}},
        {.id = 5, .kind = NodeKind::Condition, .key = "health", .compare = Comparison::Less, .value = Value{0.25}},
        {.id = 6, .kind = NodeKind::Succeed, .children = {10}},
        {.id = 7, .kind = NodeKind::Repeat, .children = {10}, .count = 3},
        {.id = 8, .kind = NodeKind::Cooldown, .children = {11}, .seconds = 2.5F},
        {.id = 9, .kind = NodeKind::TimeLimit, .children = {12}, .seconds = 4.0F},
        {.id = 10,
         .kind = NodeKind::Action,
         .function = "walk",
         .arguments = {{{.name = "speed", .value = Value{2.0}}, {.name = "to", .value = Value{std::string{"$home"}}}}}},
        {.id = 11, .kind = NodeKind::Wait, .seconds = 1.0F, .variation = 0.5F},
        {.id = 12, .kind = NodeKind::SetValue, .key = "alert", .value = Value{false}},
        {.id = 13, .kind = NodeKind::Subtree, .tree = AssetId{ids.next(IdKind::Asset)}},
        {.id = 14, .kind = NodeKind::Condition, .function = "canSee", .once = true}};

    const std::string text = behaviorTreeText(tree);
    const Result<BehaviorTree> read = parseBehaviorTree(text, "Guard.m2tree");

    ASSERT_TRUE(read.has_value()) << read.error().message << "\n" << text;
    EXPECT_EQ(*read, tree) << text;
    EXPECT_EQ(behaviorTreeText(*read), text);
    EXPECT_TRUE(checkBehaviorTree(tree).empty());
    EXPECT_TRUE(isBehaviorTreePath("Assets/Guard.M2Tree"));
    EXPECT_FALSE(isBehaviorTreePath("Assets/Guard.m2scene"));
}

TEST(BehaviorTreeFile, RefusesBadFiles)
{
    const std::string head = "format = \"meow2.behaviortree\"\nversion = 1\n";
    const auto refused = [&](const std::string& text, ErrorCode code, std::string_view message)
    {
        const Result<BehaviorTree> read = parseBehaviorTree(text, "T.m2tree");
        ASSERT_FALSE(read.has_value()) << text;
        EXPECT_EQ(read.error().code, code) << text;
        EXPECT_NE(read.error().message.find(message), std::string::npos) << read.error().message;
        EXPECT_TRUE(read.error().message.starts_with("T.m2tree")) << read.error().message;
    };
    refused("root = = 1", ErrorCode::ParseError, "line 1");
    refused("format = \"meow2.soundgroup\"\nversion = 1\n", ErrorCode::ParseError, "not a behaviour tree");
    refused("format = \"meow2.behaviortree\"\nversion = 2\n", ErrorCode::ParseError, "version 2");
    refused(head + "node = 3\n", ErrorCode::InvalidArgument, "node must be");
    refused(head + "[[node]]\nid = 1\nkind = \"dance\"\n", ErrorCode::InvalidArgument, "node 1: kind");
    refused(head + "[[node]]\nkind = \"wait\"\n", ErrorCode::InvalidArgument, "id must be");
    refused(head + "[[node]]\nid = 1\nkind = \"wait\"\n[[node]]\nid = 1\nkind = \"wait\"\n", ErrorCode::InvalidArgument,
            "used once");
    refused(head + "[[node]]\nid = 1\nkind = \"wait\"\nseconds = -1\n", ErrorCode::InvalidArgument, "seconds");
    refused(head + "[[node]]\nid = 1\nkind = \"selector\"\nchildren = [\"a\"]\n", ErrorCode::InvalidArgument,
            "children");
    refused(head + "[[node]]\nid = 1\nkind = \"action\"\narguments = { a = { b = 1 } }\n", ErrorCode::InvalidArgument,
            "arguments.a");
    refused(head + "[[node]]\nid = 1\nkind = \"subtree\"\ntree = \"x\"\n", ErrorCode::InvalidArgument, "asset ID");
    refused(head + "[[key]]\nname = \"a b\"\ntype = \"bool\"\n", ErrorCode::InvalidArgument, "name must be");
    refused(head + "[[key]]\nname = \"a\"\ntype = \"bool\"\nvalue = 3\n", ErrorCode::InvalidArgument, "of its type");
    refused(head + "[[key]]\nname = \"a\"\ntype = \"bool\"\n[[key]]\nname = \"a\"\ntype = \"bool\"\n",
            ErrorCode::InvalidArgument, "used once");
}

TEST(BehaviorTreeCheck, ListsProblems)
{
    EXPECT_TRUE(reports({}, 0, "no root"));
    EXPECT_TRUE(reports({.root = 4}, 0, "doesn't exist"));

    BehaviorTree tree;
    tree.root = 1;
    tree.keys = {{.name = "alert", .type = KeyType::Bool, .value = Value{false}},
                 {.name = "health", .type = KeyType::Number, .value = Value{1.0}}};
    tree.nodes = {
        {.id = 1, .kind = NodeKind::Selector, .children = {2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 99}},
        {.id = 2, .kind = NodeKind::Invert, .children = {3, 4}},
        {.id = 3, .kind = NodeKind::Wait, .children = {4}},
        {.id = 4, .kind = NodeKind::Sequence},
        {.id = 5, .kind = NodeKind::Sequence, .children = {1}},
        {.id = 6, .kind = NodeKind::Condition, .key = "nope"},
        {.id = 7, .kind = NodeKind::Condition, .key = "alert", .compare = Comparison::Less, .value = Value{1.0}},
        {.id = 8, .kind = NodeKind::SetValue, .key = "health", .value = Value{std::string{"full"}}},
        {.id = 9, .kind = NodeKind::SetValue, .key = "health", .value = Value{std::string{"$alert"}}},
        {.id = 10, .kind = NodeKind::Action},
        {.id = 11,
         .kind = NodeKind::Action,
         .function = "walk",
         .arguments = {{{.name = "to", .value = Value{std::string{"$home"}}}}}},
        {.id = 12, .kind = NodeKind::Subtree},
        {.id = 50, .kind = NodeKind::Invert}}; // reached by nothing: not checked

    EXPECT_TRUE(reports(tree, 1, "node 99"));
    EXPECT_TRUE(reports(tree, 2, "needs one child, it has 2"));
    EXPECT_TRUE(reports(tree, 3, "can't have children"));
    EXPECT_TRUE(reports(tree, 4, "no children"));
    EXPECT_TRUE(reports(tree, 5, "is above it"));
    EXPECT_TRUE(reports(tree, 6, "no key \"nope\""));
    EXPECT_TRUE(reports(tree, 7, "compares numbers"));
    EXPECT_TRUE(reports(tree, 8, "isn't a number"));
    EXPECT_TRUE(reports(tree, 9, "isn't a number"));
    EXPECT_TRUE(reports(tree, 10, "names no function"));
    EXPECT_TRUE(reports(tree, 11, "argument to"));
    EXPECT_TRUE(reports(tree, 12, "names no tree"));
    EXPECT_EQ(checkBehaviorTree(tree).size(), 12U);
}

TEST(Blackboard, TypesAndOverrides)
{
    const std::vector<BlackboardKey> keys{
        {.name = "alert", .type = KeyType::Bool, .value = Value{false}},
        {.name = "health", .type = KeyType::Number, .value = Value{1.0}},
        {.name = "enemy", .type = KeyType::Entity, .value = emptyValue(KeyType::Entity)}};
    Blackboard board{keys};

    EXPECT_TRUE(board.set("health", Value{std::int64_t{3}}).has_value());
    EXPECT_EQ(board.get("health").value(), Value{3.0});
    EXPECT_TRUE(board.set("enemy", Value{Scripting::ScriptEntity{entt::entity{7}}}).has_value());
    EXPECT_TRUE(board.set("enemy", Value{}).has_value()); // nothing clears it
    EXPECT_EQ(board.get("enemy").value(), emptyValue(KeyType::Entity));
    EXPECT_EQ(board.set("alert", Value{std::string{"yes"}}).error().code, ErrorCode::InvalidArgument);
    EXPECT_EQ(board.set("alarm", Value{true}).error().code, ErrorCode::NotFound);
    EXPECT_EQ(board.get("alarm").error().code, ErrorCode::NotFound);

    // A reloaded tree: the same name and type keeps its value, another type starts over.
    const std::vector<BlackboardKey> reloaded{{.name = "health", .type = KeyType::Number, .value = Value{9.0}},
                                              {.name = "alert", .type = KeyType::Text, .value = Value{std::string{}}}};
    Blackboard next{reloaded};
    next.take(board);
    EXPECT_EQ(next.get("health").value(), Value{3.0});
    EXPECT_EQ(next.get("alert").value(), Value{std::string{}});
}
} // namespace
