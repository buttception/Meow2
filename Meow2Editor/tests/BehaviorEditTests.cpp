/// @file
/// @brief Tests for the edits of a behaviour tree (#327, T1-T4): plain functions, no editor.

#include "Editing/BehaviorEdit.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

namespace
{
using namespace Meow2::Editor;
using Meow2::ErrorCode;
using Meow2::Ai::BehaviorNode;
using Meow2::Ai::BehaviorTree;
using Meow2::Ai::NodeKind;
using Ids = std::vector<std::int32_t>;

/// @brief A node at a place.
BehaviorNode node(std::int32_t id, NodeKind kind, Ids children = {}, std::array<float, 2> position = {})
{
    return {.id = id, .kind = kind, .children = std::move(children), .position = position};
}

/// @brief A tree's node, which must exist.
const BehaviorNode& at(const BehaviorTree& tree, std::int32_t id)
{
    return *Meow2::Ai::findNode(tree, id);
}

/// @brief A root with three waits under it, one below the other.
BehaviorTree threeWaits()
{
    return {.root = 1,
            .nodes = {node(1, NodeKind::Selector, {2, 3, 4}), node(2, NodeKind::Wait, {}, {-260, -80}),
                      node(3, NodeKind::Wait, {}, {-260, 1}), node(4, NodeKind::Wait, {}, {-260, 80})}};
}

/// @brief Whether no two nodes of a tree overlap.
bool apart(const BehaviorTree& tree)
{
    for (const BehaviorNode& a : tree.nodes)
    {
        for (const BehaviorNode& b : tree.nodes)
        {
            if (a.id != b.id && std::abs(a.position[0] - b.position[0]) < 190.0F &&
                std::abs(a.position[1] - b.position[1]) < 60.0F)
            {
                return false;
            }
        }
    }
    return true;
}
} // namespace

// #327 T1: nodes get free IDs, the first is the root, and links a tree can't have are refused, changing nothing.
TEST(BehaviorEdit, AddsAndConnects)
{
    BehaviorTree tree;
    EXPECT_EQ(addBehaviorNode(tree, node(9, NodeKind::Selector)), 1);
    EXPECT_EQ(tree.root, 1);
    EXPECT_EQ(addBehaviorNode(tree, node(0, NodeKind::Invert)), 2);
    EXPECT_EQ(addBehaviorNode(tree, node(0, NodeKind::Wait)), 3);
    EXPECT_EQ(addBehaviorNode(tree, node(0, NodeKind::Wait)), 4);
    ASSERT_TRUE(connectBehaviorNodes(tree, 1, 2));
    ASSERT_TRUE(connectBehaviorNodes(tree, 2, 3));
    ASSERT_TRUE(connectBehaviorNodes(tree, 1, 3, 0)) << "a second parent is fine";
    EXPECT_EQ(at(tree, 1).children, (Ids{3, 2}));

    const BehaviorTree before = tree;
    const auto refused = [&](std::int32_t parent, std::int32_t child, ErrorCode code)
    {
        const Meow2::Result<void> connected = connectBehaviorNodes(tree, parent, child);
        ASSERT_FALSE(connected);
        EXPECT_EQ(connected.error().code, code) << connected.error().message;
    };
    refused(3, 4, ErrorCode::InvalidArgument); // a wait has no children
    refused(2, 4, ErrorCode::InvalidArgument); // invert has its child
    refused(2, 1, ErrorCode::InvalidArgument); // under itself
    refused(1, 1, ErrorCode::InvalidArgument);
    refused(1, 7, ErrorCode::NotFound);
    refused(7, 1, ErrorCode::NotFound);
    EXPECT_EQ(tree, before);

    ASSERT_TRUE(connectBehaviorNodes(tree, 1, 3, 99)) << "again: moves it to the end";
    EXPECT_EQ(at(tree, 1).children, (Ids{2, 3}));

    // IDs at the end of their range: the first gap.
    BehaviorTree full{
        .nodes = {node(std::numeric_limits<std::int32_t>::max(), NodeKind::Wait), node(1, NodeKind::Wait)}};
    EXPECT_EQ(addBehaviorNode(full, node(0, NodeKind::Wait)), 2);
}

// #327 T2: a node dropped above a sibling is tried before it; a move past none keeps the order, also in a file whose
//          order isn't its picture's.
TEST(BehaviorEdit, OrderFollowsPosition)
{
    BehaviorTree tree = threeWaits();
    ASSERT_TRUE(moveBehaviorNodes(tree, {{4, {-260, -200}}}));
    EXPECT_EQ(at(tree, 1).children, (Ids{4, 2, 3}));
    ASSERT_TRUE(moveBehaviorNodes(tree, {{4, {-300, -190}}}));
    EXPECT_EQ(at(tree, 1).children, (Ids{4, 2, 3}));
    EXPECT_EQ(at(tree, 4).position, (std::array<float, 2>{-300, -190}));
    ASSERT_TRUE(moveBehaviorNodes(tree, {{4, {-260, 200}}, {2, {-260, 300}}}));
    EXPECT_EQ(at(tree, 1).children, (Ids{3, 4, 2}));

    BehaviorTree odd = threeWaits();
    odd.nodes[0].children = {4, 3, 2}; // the lowest first
    ASSERT_TRUE(moveBehaviorNodes(odd, {{3, {-400, 10}}}));
    EXPECT_EQ(at(odd, 1).children, (Ids{4, 3, 2}));

    const BehaviorTree before = tree;
    EXPECT_FALSE(moveBehaviorNodes(tree, {{2, {0, 5}}, {9, {0, 0}}}));
    EXPECT_EQ(tree, before);
    ASSERT_TRUE(moveBehaviorNodes(tree, {{2, {0, 0}}}));
    EXPECT_NE(at(tree, 2).position, (std::array<float, 2>{0, 0})) << "(0, 0) would mean it has no place";

    // By height when connecting, too.
    ASSERT_TRUE(disconnectBehaviorNodes(tree, 1, 4));
    ASSERT_TRUE(moveBehaviorNodes(tree, {{4, {-260, -500}}}));
    ASSERT_TRUE(connectBehaviorNodes(tree, 1, 4));
    EXPECT_EQ(at(tree, 1).children.front(), 4);
}

// #327 T3: removed nodes leave their parents, their children stay; renamed keys are renamed where they're used.
TEST(BehaviorEdit, RemovesNodesAndKeys)
{
    BehaviorTree tree = threeWaits();
    tree.nodes[1] = node(2, NodeKind::Sequence, {3});
    ASSERT_TRUE(removeBehaviorNodes(tree, std::array<std::int32_t, 1>{2}));
    EXPECT_EQ(at(tree, 1).children, (Ids{3, 4}));
    EXPECT_EQ(tree.nodes.size(), 3U);
    EXPECT_FALSE(disconnectBehaviorNodes(tree, 3, 4));
    const BehaviorTree before = tree;
    EXPECT_FALSE(removeBehaviorNodes(tree, std::array<std::int32_t, 2>{3, 77}));
    EXPECT_EQ(tree, before);
    ASSERT_TRUE(removeBehaviorNodes(tree, std::array<std::int32_t, 1>{1}));
    EXPECT_EQ(tree.root, 0);
    EXPECT_FALSE(setBehaviorRoot(tree, 1));
    ASSERT_TRUE(setBehaviorRoot(tree, 4));
    EXPECT_EQ(tree.root, 4);

    BehaviorNode action = node(5, NodeKind::Action);
    action.arguments.fields = {{.name = "to", .value = std::string{"$home"}},
                               {.name = "say", .value = std::string{"home"}}};
    BehaviorNode condition = node(6, NodeKind::Condition);
    condition.key = "home";
    condition.value = std::string{"$home"};
    tree.nodes = {action, condition};
    tree.keys = {{.name = "home"}, {.name = "enemy"}};
    EXPECT_FALSE(renameBehaviorKey(tree, "home", "enemy"));
    EXPECT_FALSE(renameBehaviorKey(tree, "none", "other"));
    ASSERT_TRUE(renameBehaviorKey(tree, tree.keys[0].name, "base"));
    EXPECT_EQ(tree.keys[0].name, "base");
    EXPECT_EQ(at(tree, 6).key, "base");
    EXPECT_EQ(at(tree, 6).value, Meow2::Ai::Value{std::string{"$base"}});
    EXPECT_EQ(at(tree, 5).arguments.fields[0].value, Meow2::Ai::Value{std::string{"$base"}});
    EXPECT_EQ(at(tree, 5).arguments.fields[1].value, Meow2::Ai::Value{std::string{"home"}}) << "only a text";
}

// #327 T4: arranging puts children left of all their parents, siblings in order, nothing over another, also with shared
//          nodes, loops and nodes under no parent; only nodes without a place are placed beside those that have one.
TEST(BehaviorEdit, Arranges)
{
    BehaviorTree tree{.root = 1,
                      .nodes = {node(1, NodeKind::Selector, {2, 3, 4}), node(2, NodeKind::Sequence, {5, 6}),
                                node(3, NodeKind::Sequence, {6, 7}), node(4, NodeKind::Wait), node(5, NodeKind::Wait),
                                node(6, NodeKind::Invert, {8}), node(7, NodeKind::Wait), node(8, NodeKind::Wait),
                                node(9, NodeKind::Selector, {10}), node(10, NodeKind::Selector, {9, 11}),
                                node(11, NodeKind::Wait), node(12, NodeKind::Selector, {99})}};
    arrangeBehaviorNodes(tree);
    EXPECT_EQ(at(tree, 1).position, (std::array<float, 2>{0, 0}));
    EXPECT_TRUE(apart(tree));
    for (const std::int32_t id : {1, 2, 3, 6})
    {
        for (const std::int32_t child : at(tree, id).children)
        {
            EXPECT_LE(at(tree, child).position[0], at(tree, id).position[0] - c_behaviorColumn) << id << " " << child;
        }
    }
    EXPECT_LT(at(tree, 2).position[1], at(tree, 3).position[1]);
    EXPECT_LT(at(tree, 3).position[1], at(tree, 4).position[1]);
    EXPECT_GT(at(tree, 9).position[1], at(tree, 4).position[1]) << "what the root doesn't reach is below";
    const BehaviorTree arranged = tree;
    arrangeBehaviorNodes(tree);
    EXPECT_EQ(tree, arranged);

    BehaviorTree waits = threeWaits();
    const BehaviorTree placed = waits;
    placeBehaviorNodes(waits);
    EXPECT_EQ(waits, placed) << "every one has a place";
    waits.nodes.push_back(node(5, NodeKind::Wait));
    waits.nodes.push_back(node(6, NodeKind::Wait));
    waits.nodes[0].children.push_back(5);
    placeBehaviorNodes(waits);
    EXPECT_EQ(at(waits, 2), at(placed, 2));
    EXPECT_FLOAT_EQ(at(waits, 5).position[0], -c_behaviorColumn);
    EXPECT_GT(at(waits, 5).position[1], at(waits, 4).position[1]);
    EXPECT_TRUE(apart(waits));

    // Deeper than recursion could go.
    BehaviorTree deep{.root = 1};
    for (std::int32_t id = 1; id <= 20000; ++id)
    {
        deep.nodes.push_back(node(id, NodeKind::Invert, {id + 1}));
    }
    arrangeBehaviorNodes(deep);
    EXPECT_FLOAT_EQ(deep.nodes.back().position[0], -c_behaviorColumn * 19999.0F);
}
