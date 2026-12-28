/// @file
/// @brief Tests for making stars in the editor: `star.create` and the stars' icon (#353).

#include "Editing/StarIcons.h"
#include "Editing/StarPresets.h"
#include "EditorTestRig.h"

#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Star.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <QJsonObject>
#include <string>

namespace
{
using namespace Qt::StringLiterals;
using Meow2::Scene::Star;
using StarCommandsTest = Meow2::Tests::EditorTest;
} // namespace

// Every type and system is made in one undoable step, and the world hands its stars to the renderer.
TEST_F(StarCommandsTest, CreatesEveryKind)
{
    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    Meow2::Scene::Scene& scene = m_world.scene();
    for (const Meow2::Editor::StarKind& kind : Meow2::Editor::starKinds())
    {
        const std::string name{kind.name};
        const auto parts = Meow2::Editor::starParts(kind.name);
        const auto stars = static_cast<std::size_t>(
            std::ranges::count_if(parts, [](const auto& part) { return part.star.has_value(); }));
        ASSERT_GT(stars, 0U) << name;
        const std::size_t before = scene.registry().view<Meow2::Scene::IdComponent>().size();
        const auto made = m_commands.execute(u"star.create", {{u"kind"_s, QString::fromStdString(name)}});
        ASSERT_TRUE(made) << name;
        const auto uuid = Meow2::Uuid::parse(made.value().toObject().value(u"id").toString().toStdString());
        ASSERT_TRUE(uuid);
        EXPECT_TRUE(scene.find(Meow2::EntityId{*uuid}));
        EXPECT_EQ(scene.registry().view<Meow2::Scene::IdComponent>().size() - before, parts.size());
        m_world.update(nullptr);
        EXPECT_EQ(m_world.stars().size(), stars) << name;

        ASSERT_TRUE(m_commands.execute(u"edit.undo"));
        EXPECT_EQ(scene.registry().view<Meow2::Scene::IdComponent>().size(), before) << name << ": in one step";
        ASSERT_TRUE(m_commands.execute(u"edit.redo"));
        EXPECT_EQ(scene.registry().view<Star>().size(), stars);
        ASSERT_TRUE(m_commands.execute(u"edit.undo"));
        m_world.update(nullptr);
        EXPECT_TRUE(m_world.stars().empty());
    }
    EXPECT_FALSE(m_commands.execute(u"star.create", {{u"kind"_s, u"blackHole"_s}}));
}

// 2D scenes have no sky to put a star in.
TEST_F(StarCommandsTest, TwoDScenesHaveNone)
{
    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    Meow2::Scene::Scene& scene = m_world.scene();
    ASSERT_TRUE(m_commands.execute(u"star.create", {{u"kind"_s, u"redDwarf"_s}}));
    Meow2::Scene::Environment flat = Meow2::Scene::environment(scene);
    flat.mode = Meow2::Scene::SceneMode::TwoD;
    Meow2::Scene::setEnvironment(scene, flat);
    EXPECT_FALSE(m_commands.execute(u"star.create", {{u"kind"_s, u"redDwarf"_s}}));
    m_world.update(nullptr);
    EXPECT_TRUE(m_world.stars().empty());
}

TEST(StarIcons, ShowSizeAndReach)
{
    const auto widest = [](const Star& star)
    {
        float most = 0.0F;
        for (const auto& [a, b] : Meow2::Editor::starIconShape(star).selectedLines)
        {
            most = std::max({most, a.x, b.x});
        }
        return most;
    };
    EXPECT_NEAR(widest({.radius = 30.0F}), 30.0F, 1e-3F);
    EXPECT_NEAR(widest({.radius = 30.0F, .falloffDistance = 500.0F}), 500.0F, 1e-2F);
    EXPECT_FALSE(Meow2::Editor::starIconShape({}).fills.empty());
    EXPECT_TRUE(Meow2::Editor::starIconShape({.enabled = false}).fills.empty());
}
