/// @file
/// @brief Tests for making nebulas in the editor: `nebula.create`, saving them, and their icon (#360).

#include "Editing/NebulaIcons.h"
#include "Editing/NebulaPresets.h"
#include "EditorTestRig.h"

#include <Meow2/Scene/Environment.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <QJsonObject>
#include <string>

namespace
{
using namespace Qt::StringLiterals;
using Meow2::Effects::Nebula;
using NebulaCommandsTest = Meow2::Tests::EditorTest;
} // namespace

// Every kind is made in one undoable step, and the world hands it to the renderer.
TEST_F(NebulaCommandsTest, CreatesEveryKind)
{
    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    Meow2::Scene::Scene& scene = m_world.scene();
    for (const Meow2::Editor::NebulaKind& kind : Meow2::Editor::nebulaKinds())
    {
        const std::string name{kind.name};
        const auto made = m_commands.execute(u"nebula.create", {{u"kind"_s, QString::fromStdString(name)}});
        ASSERT_TRUE(made) << name;
        const auto uuid = Meow2::Uuid::parse(made.value().toObject().value(u"id").toString().toStdString());
        ASSERT_TRUE(uuid);
        const auto entity = scene.find(Meow2::EntityId{*uuid});
        ASSERT_TRUE(entity);
        EXPECT_EQ(scene.registry().get<Nebula>(*entity).lightning, kind.nebula.lightning) << name;
        EXPECT_EQ(scene.registry().get<Meow2::Scene::NameComponent>(*entity).name, kind.label);
        m_world.update(nullptr);
        EXPECT_EQ(m_world.nebulas().volumes().size(), 1U) << name;

        ASSERT_TRUE(m_commands.execute(u"edit.undo"));
        m_world.update(nullptr);
        EXPECT_TRUE(m_world.nebulas().volumes().empty());
        ASSERT_TRUE(m_commands.execute(u"edit.redo"));
        EXPECT_EQ(scene.registry().view<Nebula>().size(), 1U);
        ASSERT_TRUE(m_commands.execute(u"edit.undo"));
    }
    EXPECT_FALSE(m_commands.execute(u"nebula.create", {{u"kind"_s, u"blackHole"_s}}));
}

// Clouds with depth need a scene with depth.
TEST_F(NebulaCommandsTest, TwoDScenesHaveNone)
{
    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    Meow2::Scene::Scene& scene = m_world.scene();
    Meow2::Scene::Environment flat = Meow2::Scene::environment(scene);
    flat.mode = Meow2::Scene::SceneMode::TwoD;
    Meow2::Scene::setEnvironment(scene, flat);
    EXPECT_FALSE(m_commands.execute(u"nebula.create", {{u"kind"_s, u"storm"_s}}));
}

TEST(NebulaIcons, ShowWhatIsFilled)
{
    const auto widest = [](const Nebula& nebula, const Meow2::Math::Vec3& scale)
    {
        float most = 0.0F;
        for (const auto& [a, b] : Meow2::Editor::nebulaIconShape(nebula, scale).selectedLines)
        {
            most = std::max({most, a.x, b.x});
        }
        return most;
    };
    Nebula nebula;
    nebula.size = {200.0F, 100.0F, 100.0F};
    EXPECT_NEAR(widest(nebula, {1.0F, 1.0F, 1.0F}), 100.0F, 1e-2F);
    EXPECT_NEAR(widest(nebula, {-2.0F, 1.0F, 1.0F}), 200.0F, 1e-2F);
    const std::size_t calm = Meow2::Editor::nebulaIconShape(nebula, {1.0F, 1.0F, 1.0F}).edges.size();
    nebula.shape = Meow2::Effects::NebulaShape::Box;
    nebula.lightning = true;
    EXPECT_NEAR(widest(nebula, {1.0F, 1.0F, 1.0F}), 100.0F, 1e-2F);
    EXPECT_GT(Meow2::Editor::nebulaIconShape(nebula, {1.0F, 1.0F, 1.0F}).edges.size(), calm);
}
