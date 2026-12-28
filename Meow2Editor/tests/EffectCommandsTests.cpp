/// @file
/// @brief Tests for making effects in the editor: `effect.create` and the effects' icons.

#include "Editing/EffectIcons.h"
#include "Editing/EffectPresets.h"
#include "EditorTestRig.h"

#include <Meow2/Scene/Environment.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <QJsonObject>
#include <string>

namespace
{
using namespace Qt::StringLiterals;
using Meow2::Effects::Beam;
using Meow2::Effects::ParticleEmitter;
using Meow2::Effects::Trail;
using EffectCommandsTest = Meow2::Tests::EditorTest;
} // namespace

// #349 T12: every kind is made in one undoable step, with something that shows, in 3D and in 2D scenes.
TEST_F(EffectCommandsTest, CreatesEveryKind)
{
    ASSERT_TRUE(m_world.buildDefaultScene(nullptr));
    Meow2::Scene::Scene& scene = m_world.scene();
    const auto counted = [&scene]
    {
        return scene.registry().view<ParticleEmitter>().size() + scene.registry().view<Trail>().size() +
               scene.registry().view<Beam>().size();
    };
    for (const bool twoD : {false, true})
    {
        if (twoD)
        {
            Meow2::Scene::Environment flat = Meow2::Scene::environment(scene);
            flat.mode = Meow2::Scene::SceneMode::TwoD;
            Meow2::Scene::setEnvironment(scene, flat);
        }
        for (const Meow2::Editor::EffectKind& kind : Meow2::Editor::effectKinds())
        {
            const std::string name{kind.name};
            const std::size_t before = scene.registry().view<Meow2::Scene::IdComponent>().size();
            const auto made = m_commands.execute(u"effect.create", {{u"kind"_s, QString::fromStdString(name)}});
            ASSERT_TRUE(made) << name;
            const auto uuid = Meow2::Uuid::parse(made.value().toObject().value(u"id").toString().toStdString());
            ASSERT_TRUE(uuid);
            ASSERT_TRUE(scene.find(Meow2::EntityId{*uuid}));
            const std::size_t parts = scene.registry().view<Meow2::Scene::IdComponent>().size() - before;
            EXPECT_EQ(counted(), parts) << name << ": one effect per entity";
            EXPECT_EQ(parts, Meow2::Editor::effectParts(kind.name, twoD).size());

            // It shows in the viewport: an explosion because it's selected.
            const std::array selected{Meow2::EntityId{*uuid}};
            m_world.advanceEffects(0.05F);
            m_world.update(nullptr, selected);
            m_world.advanceEffects(0.05F);
            m_world.update(nullptr, selected);
            if (kind.name != "trail") // which shows once it moves
            {
                EXPECT_FALSE(m_world.effects().frame().emitters.empty() && m_world.effects().frame().ribbons.empty())
                    << name;
            }

            ASSERT_TRUE(m_commands.execute(u"edit.undo"));
            EXPECT_EQ(scene.registry().view<Meow2::Scene::IdComponent>().size(), before)
                << name << ": all of it in one step";
            ASSERT_TRUE(m_commands.execute(u"edit.redo"));
            EXPECT_EQ(counted(), parts);
            ASSERT_TRUE(m_commands.execute(u"edit.undo"));
        }
    }
    EXPECT_FALSE(m_commands.execute(u"effect.create", {{u"kind"_s, u"nuke"_s}}));
    EXPECT_TRUE(Meow2::Editor::effectParts("nuke", false).empty());
}

// An emitter's icon shows, when selected, where its particles start.
TEST(EffectIcons, ShowWhereParticlesStart)
{
    using Meow2::Editor::emitterIconShape;
    using Meow2::Effects::EmitterShape;
    const auto reach = [](const Meow2::Editor::IconShape& shape)
    {
        Meow2::Math::Vec3 most{};
        for (const auto& [a, b] : shape.selectedLines)
        {
            for (const Meow2::Math::Vec3& p : {a, b})
            {
                most = {std::max(most.x, std::abs(p.x)), std::max(most.y, std::abs(p.y)),
                        std::max(most.z, std::abs(p.z))};
            }
        }
        return most;
    };
    const auto sphere = reach(emitterIconShape({.shape = EmitterShape::Sphere, .radius = 3.0F}));
    EXPECT_NEAR(sphere.x, 3.0F, 1e-3F);
    EXPECT_NEAR(sphere.z, 3.0F, 1e-3F);
    const auto box = reach(emitterIconShape({.shape = EmitterShape::Box, .boxSize = {2.0F, 4.0F, 6.0F}}));
    EXPECT_NEAR(box.y, 2.0F, 1e-3F);
    EXPECT_NEAR(box.z, 3.0F, 1e-3F);
    const auto cone = reach(emitterIconShape({.shape = EmitterShape::Cone, .radius = 1.0F, .coneAngle = 30.0F}));
    EXPECT_NEAR(cone.x, 1.5F, 1e-3F);
    EXPECT_NEAR(cone.z, std::sqrt(0.75F), 1e-3F);
    const auto flat = reach(emitterIconShape({.shape = EmitterShape::Cone, .radius = 1.0F, .coneAngle = 30.0F}, true));
    EXPECT_NEAR(flat.y, std::sqrt(0.75F), 1e-3F) << "in 2D it opens along +Y";
    EXPECT_EQ(flat.z, 0.0F);
    const auto broken = reach(emitterIconShape({.radius = std::nanf(""), .coneAngle = std::nanf("")}));
    EXPECT_TRUE(std::isfinite(broken.x));
}
