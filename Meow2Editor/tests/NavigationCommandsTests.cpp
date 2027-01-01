/// @file
/// @brief Tests for the navigation commands (`navigation.*`) and what the editor viewport draws of the mesh.

#include "Editing/NavigationCommands.h"
#include "Editing/NavigationLines.h"
#include "Editing/PlayMode.h"
#include "EditorTestRig.h"

#include <Meow2/Navigation/NavigationComponents.h>
#include <Meow2/Physics/PhysicsLibrary.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringView>
#include <thread>
#include <vector>

namespace
{
using namespace Qt::StringLiterals;
using Meow2::Math::Vec3;

QJsonObject ok(Meow2::Editor::EditorCommandRegistry& commands, QStringView name, const QJsonObject& parameters = {})
{
    const Meow2::Result<QJsonValue> result = commands.execute(name.toString(), parameters);
    EXPECT_TRUE(result) << name.toString().toStdString() << ": " << (result ? "" : result.error().message);
    return result ? result->toObject() : QJsonObject{};
}

bool same(const Meow2::Math::Color& a, const Meow2::Math::Color& b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

/// @brief The rig with a 10 × 10 m floor.
class NavigationCommandsTest : public Meow2::Tests::EditorTest
{
protected:
    void SetUp() override
    {
        if (!Meow2::Navigation::navigationAvailable())
        {
            GTEST_SKIP() << "built without navigation";
        }
        m_world.newScene();
        m_floor = box(u"Floor"_s, {0.0, -0.5, 0.0}, {10.0, 1.0, 10.0});
    }

    /// @brief A box collider.
    QString box(const QString& name, const QJsonArray& position, const QJsonArray& size)
    {
        const QString id = ok(m_commands, u"entity.create", {{u"name"_s, name}}).value(u"id").toString();
        ok(m_commands, u"component.add", {{u"id"_s, id}, {u"component"_s, u"Collider"_s}});
        set(id, u"Collider"_s, u"size"_s, size);
        set(id, u"LocalTransform"_s, u"position"_s, position);
        return id;
    }

    void set(const QString& id, const QString& component, const QString& field, const QJsonValue& value)
    {
        ok(m_commands, u"component.setField",
           {{u"id"_s, id}, {u"component"_s, component}, {u"field"_s, field}, {u"value"_s, value}});
    }

    QJsonObject status()
    {
        return ok(m_commands, u"navigation.status");
    }

    /// @brief How long the way from one side of the floor to the other is; 0 without one.
    double crossing()
    {
        return ok(m_commands, u"navigation.findPath",
                  {{u"from"_s, QJsonArray{-4.0, 0.0, 0.0}}, {u"to"_s, QJsonArray{4.0, 0.0, 0.0}}})
            .value(u"length")
            .toDouble();
    }

    QString m_floor;
};
} // namespace

// #329 T15: the mesh follows the edited scene, and answers for it.
TEST_F(NavigationCommandsTest, FindsPathsInTheEditedScene)
{
    EXPECT_NEAR(crossing(), 8.0, 0.1);
    const QJsonObject before = status();
    EXPECT_TRUE(before.value(u"built").toBool());
    EXPECT_GT(before.value(u"polygons").toInt(), 0);
    EXPECT_EQ(before.value(u"baked").toString(), u"none"_s);

    box(u"Wall"_s, {0.0, 1.0, 0.0}, {0.5, 2.0, 6.0});
    EXPECT_GT(crossing(), 9.5) << "around the wall just added";
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_GT(crossing(), 7.9);

    EXPECT_FALSE(m_commands.execute(u"navigation.findPath", {{u"from"_s, QJsonArray{0.0, 0.0, 0.0}}}));
    EXPECT_FALSE(m_commands.execute(u"navigation.findPath",
                                    {{u"from"_s, QJsonArray{0.0, 0.0}}, {u"to"_s, QJsonArray{1.0, 0.0, 0.0}}}))
        << "two numbers are only a place in a 2D scene";
    EXPECT_FALSE(m_commands.execute(u"navigation.findPath",
                                    {{u"from"_s, QJsonArray{0.0, 90.0, 0.0}}, {u"to"_s, QJsonArray{1.0, 0.0, 0.0}}}))
        << "nowhere near the mesh";
    // Another scene has another mesh, though the revision may look the same.
    m_world.newScene();
    EXPECT_EQ(status().value(u"polygons").toInt(), 0) << "nothing to stand on";
}

// #329 T15: baking writes a file beside the scene and is undone; a changed level makes it outdated.
TEST_F(NavigationCommandsTest, BakesBesideTheScene)
{
    EXPECT_FALSE(m_commands.execute(u"navigation.bake")) << "an untitled scene has no place for the file";
    EXPECT_FALSE(m_commands.execute(u"navigation.clear")) << "nothing baked";
    ok(m_commands, u"scene.saveAs", {{u"path"_s, u"Scenes/Level.m2scene"_s}});

    const QJsonObject baked = ok(m_commands, u"navigation.bake");
    EXPECT_EQ(baked.value(u"path").toString(), u"Scenes/Level.m2nav"_s);
    EXPECT_GT(baked.value(u"bytes").toInt(), 0);
    EXPECT_TRUE(std::filesystem::exists(m_project / "Scenes/Level.m2nav"));
    EXPECT_TRUE(std::filesystem::exists(m_project / "Scenes/Level.m2nav.meta"));
    EXPECT_EQ(status().value(u"baked").toString(), u"current"_s);
    EXPECT_EQ(status().value(u"file").toString(), u"Scenes/Level.m2nav"_s);
    EXPECT_TRUE(ok(m_commands, u"scene.info").value(u"unsaved").toBool()) << "the scene names it now";

    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_EQ(status().value(u"baked").toString(), u"none"_s);
    ASSERT_TRUE(m_commands.execute(u"edit.redo"));
    EXPECT_EQ(status().value(u"baked").toString(), u"current"_s);

    ok(m_commands, u"navigation.clear");
    EXPECT_EQ(status().value(u"baked").toString(), u"none"_s);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_EQ(status().value(u"baked").toString(), u"current"_s);

    box(u"Wall"_s, {0.0, 1.0, 0.0}, {0.5, 2.0, 6.0});
    EXPECT_EQ(status().value(u"baked").toString(), u"outdated"_s);
    // Baked again into the same file; undone, the file of before is back and fits no better than it did.
    ok(m_commands, u"navigation.bake");
    EXPECT_EQ(status().value(u"baked").toString(), u"current"_s);
    ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    EXPECT_EQ(status().value(u"baked").toString(), u"outdated"_s);
}

// #329 T15: showing it is a preference: saved, not undoable; hidden, nothing is drawn.
TEST_F(NavigationCommandsTest, ShowsTheMesh)
{
    const Vec3 eye{0.0F, 5.0F, -5.0F};
    EXPECT_TRUE(m_navigation->shapes(eye).triangles.empty()) << "hidden by default";
    m_history.clear();
    EXPECT_TRUE(ok(m_commands, u"navigation.show").value(u"shown").toBool()) << "the other way round";
    EXPECT_TRUE(m_config.getBool(Meow2::Editor::c_showNavigationKey, false));
    EXPECT_FALSE(m_history.canUndo());
    const Meow2::Editor::NavigationShapes shapes = m_navigation->shapes(eye);
    ASSERT_FALSE(shapes.triangles.empty());
    EXPECT_FALSE(shapes.lines.empty());
    for (const Meow2::Renderer::DebugTriangle& triangle : shapes.triangles)
    {
        for (const Vec3& corner : triangle.corners)
        {
            EXPECT_NEAR(corner.y, 0.04F, 0.1F) << "on the floor";
            EXPECT_LE(std::max(std::abs(corner.x), std::abs(corner.z)), 5.0F);
        }
    }
    // Another wall: the drawing follows, although only some tiles were built again.
    const std::size_t before = shapes.triangles.size();
    box(u"Pillar"_s, {3.0, 1.0, 3.0}, {1.0, 2.0, 1.0});
    std::this_thread::sleep_for(std::chrono::milliseconds{200}); // it follows a few times a second
    EXPECT_NE(m_navigation->shapes(eye).triangles.size(), before);
    ok(m_commands, u"navigation.show", {{u"on"_s, false}});
    EXPECT_TRUE(m_navigation->shapes(eye).triangles.empty());
}

// #329 T15: while playing, the status and the drawing are the game's; baking waits for Stop.
TEST_F(NavigationCommandsTest, ShowsThePlayingGame)
{
    if (!Meow2::Physics::physicsAvailable())
    {
        GTEST_SKIP() << "Play needs physics";
    }
    Meow2::Physics::PhysicsLibrary physics{m_log};
    const QString agent = ok(m_commands, u"entity.create", {{u"name"_s, u"Guard"_s}}).value(u"id").toString();
    const QString goal = ok(m_commands, u"entity.create", {{u"name"_s, u"Goal"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, agent}, {u"component"_s, u"NavAgent"_s}});
    set(agent, u"NavAgent"_s, u"target"_s, goal);
    set(agent, u"LocalTransform"_s, u"position"_s, QJsonArray{-4.0, 0.0, 0.0});
    set(goal, u"LocalTransform"_s, u"position"_s, QJsonArray{4.0, 0.0, 0.0});
    ok(m_commands, u"navigation.show", {{u"on"_s, true}});

    Meow2::Editor::EditorMainWindowDeps deps = windowDeps();
    deps.physics = &physics;
    Meow2::Editor::EditorMainWindow window{deps};
    ok(m_commands, u"play.start");
    for (int i = 0; i < 30; ++i)
    {
        window.playMode().fixedUpdate(1.0F / 60.0F);
    }
    const QJsonObject playing = status();
    EXPECT_TRUE(playing.value(u"playing").toBool());
    ASSERT_EQ(playing.value(u"agents").toArray().size(), 1);
    EXPECT_EQ(playing.value(u"agents").toArray().at(0)[u"status"].toString(), u"moving"_s);
    const Meow2::Editor::NavigationShapes shapes = m_navigation->shapes({0.0F, 5.0F, 0.0F});
    ASSERT_FALSE(shapes.lines.empty());
    EXPECT_TRUE(same(shapes.lines.front().color, Meow2::Editor::c_navPathColor)) << "the agent's way";
    EXPECT_FALSE(m_commands.execute(u"navigation.bake")) << "not while playing";

    ok(m_commands, u"play.stop");
    const QJsonObject stopped = status();
    EXPECT_FALSE(stopped.value(u"playing").toBool());
    EXPECT_EQ(stopped.value(u"agents").toArray().at(0)[u"status"].toString(), u"idle"_s);
    EXPECT_NEAR(crossing(), 8.0, 0.1) << "the scene that came back has its mesh";
}

// #370 T14: a ship is set up with commands, flies while playing, and the status says how it goes.
TEST_F(NavigationCommandsTest, ShipsFlyWhilePlaying)
{
    if (!Meow2::Physics::physicsAvailable())
    {
        GTEST_SKIP() << "Play needs physics";
    }
    Meow2::Physics::PhysicsLibrary physics{m_log};
    const QString ship = ok(m_commands, u"entity.create", {{u"name"_s, u"Ship"_s}}).value(u"id").toString();
    ok(m_commands, u"component.add", {{u"id"_s, ship}, {u"component"_s, u"FlightAgent"_s}});
    set(ship, u"FlightAgent"_s, u"order"_s, u"goTo"_s);
    set(ship, u"FlightAgent"_s, u"destination"_s, QJsonArray{0.0, 30.0, 300.0});
    EXPECT_EQ(status().value(u"flightAgents").toArray().at(0)[u"status"].toString(), u"idle"_s) << "not playing";

    Meow2::Editor::EditorMainWindowDeps deps = windowDeps();
    deps.physics = &physics;
    Meow2::Editor::EditorMainWindow window{deps};
    ok(m_commands, u"play.start");
    for (int i = 0; i < 60; ++i)
    {
        window.playMode().fixedUpdate(1.0F / 60.0F);
    }
    const QJsonObject flying = status().value(u"flightAgents").toArray().at(0).toObject();
    EXPECT_EQ(flying.value(u"entity").toString(), ship);
    EXPECT_EQ(flying.value(u"order").toString(), u"goTo"_s);
    EXPECT_EQ(flying.value(u"status").toString(), u"flying"_s);
    EXPECT_GT(flying.value(u"velocity").toArray().at(2).toDouble(), 5.0);
    ok(m_commands, u"play.stop");
    EXPECT_EQ(status().value(u"flightAgents").toArray().at(0)[u"status"].toString(), u"idle"_s);
}

// #329 T16: triangles, edges, links with their arrows, and ways; the nearest part of what's too much.
TEST(NavigationLinesTest, DrawsMeshAndLinks)
{
    using namespace Meow2::Editor;
    const Vec3 up{0.0F, 1.0F, 0.0F};
    Meow2::Navigation::NavMeshShape shape;
    for (int i = 0; i < 10; ++i)
    {
        const auto x = static_cast<float>(i);
        shape.triangles.insert(shape.triangles.end(), {{x, 0.0F, 0.0F}, {x, 0.0F, 1.0F}, {x + 1.0F, 0.0F, 0.0F}});
        shape.outline.insert(shape.outline.end(), {{x, 0.0F, 0.0F}, {x + 1.0F, 0.0F, 0.0F}});
    }
    const NavigationShapes mesh = navigationShapes(shape, {}, {}, up, {}, 100, 100);
    EXPECT_EQ(mesh.triangles.size(), 10U);
    EXPECT_EQ(mesh.lines.size(), 10U);
    EXPECT_GT(mesh.triangles[0].corners[0].y, 0.0F) << "lifted off the ground";

    std::vector<Meow2::Navigation::NavLinkShape> links(2);
    links[0] = {.start = {0.0F, 0.0F, 0.0F}, .end = {4.0F, 0.0F, 0.0F}, .bidirectional = false, .attached = true};
    links[1] = {.start = {0.0F, 0.0F, 0.0F},
                .end = {4.0F, 0.0F, 0.0F},
                .arcHeight = 1.0F,
                .bidirectional = true,
                .enabled = false,
                .attached = true};
    const std::vector<std::vector<Vec3>> paths{{{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 2.0F}}};
    const NavigationShapes all = navigationShapes(shape, links, paths, up, {}, 100, 100);
    const auto count = [&all](const Meow2::Math::Color& color)
    {
        return std::ranges::count_if(all.lines, [&color](const Meow2::Renderer::DebugLine& line)
                                     { return same(line.color, color); });
    };
    EXPECT_EQ(count(c_navPathColor), 2);
    EXPECT_EQ(count(c_navLinkColor), 1 + 2) << "straight, one arrow";
    EXPECT_EQ(count(c_navDeadLinkColor), 12 + 4) << "an arc, an arrow each way";
    const float highest = std::ranges::max(all.lines, {}, [](const auto& line) { return line.to.y; }).to.y;
    EXPECT_NEAR(highest, 1.0F, 0.1F) << "the top of the arc";

    // Too much: the nearest triangles to the eye, and ways and links before edges.
    const NavigationShapes some = navigationShapes(shape, links, paths, up, {9.5F, 1.0F, 0.0F}, 3, 22);
    ASSERT_EQ(some.triangles.size(), 3U);
    for (const Meow2::Renderer::DebugTriangle& triangle : some.triangles)
    {
        EXPECT_GE(triangle.corners[0].x, 7.0F);
    }
    EXPECT_EQ(some.lines.size(), 22U);
    EXPECT_TRUE(same(some.lines.front().color, c_navPathColor));
    EXPECT_TRUE(same(some.lines.back().color, c_navEdgeColor));
    EXPECT_TRUE(navigationShapes(shape, links, paths, up, {}, 0, 0).lines.empty());
}
