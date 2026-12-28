/// @file
/// @brief Tests for EffectPass on a real GPU: particles are made, move, fade and die; the scene hides them; ribbons are
///        drawn between their points; frames may be left out.

#include "Graphics/Rhi/RhiTestBackend.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Effects/EffectScene.h>
#include <Meow2/Graphics/Renderer/EffectPass.h>
#include <Meow2/Graphics/Renderer/FrameResources.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <memory_resource>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_size = 64; ///< The picture is c_size × c_size pixels, and 2 × 2 metres.

class EffectPassTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_files.mountDirectory("cooked", MEOW2_COOKED_DIR).has_value());
        Result<std::unique_ptr<RenderDevice>> device = RenderDevice::create(
            {.backend = Rhi::c_testBackend, .appName = "Meow2 tests", .validation = true, .presentation = false},
            m_log);
        ASSERT_TRUE(device) << device.error().message;
        m_render = std::move(*device);
        m_library = std::make_unique<PipelineLibrary>(PipelineLibraryDeps{*m_render, m_assets, m_events, m_log});
        const Result<AssetId> shader = Uuid::parse("01a1b5e2-3c2c-8000-80a4-7b19d2e6c06d")
                                           .and_then([](const Uuid& u) { return AssetId::fromUuid(u); });
        ASSERT_TRUE(shader);
        m_pass = std::make_unique<EffectPass>(*m_render, *m_library, *shader, OffscreenTarget::format(), m_log);
        Rhi::IRhiDevice& rhi = m_render->device();
        Result<Rhi::TextureHandle> depth = rhi.createTexture(
            {.width = c_size, .height = c_size, .format = Rhi::RhiFormat::D32Float, .renderTarget = true});
        ASSERT_TRUE(depth) << depth.error().message;
        m_depth = *depth;
        Result<std::unique_ptr<OffscreenTarget>> target = OffscreenTarget::create(rhi, c_size, c_size);
        ASSERT_TRUE(target) << target.error().message;
        m_target = std::move(*target);
    }

    void TearDown() override
    {
        m_pass.reset();
        Rhi::IRhiDevice& rhi = m_render->device();
        rhi.waitIdle();
        rhi.destroy(m_depth);
        m_target.reset();
        m_library.reset();
        rhi.waitIdle();
        EXPECT_EQ(rhi.validationErrorCount(), 0U);
    }

    entt::entity make(const Math::Vec3& at)
    {
        const entt::entity entity = m_scene.create("Effect");
        Scene::WorldTransform world{};
        DirectX::XMStoreFloat4x4(&world.matrix, DirectX::XMMatrixTranslation(at.x, at.y, at.z));
        m_scene.registry().emplace<Scene::WorldTransform>(entity, world);
        return entity;
    }

    /// @brief One white particle that lives a second, straight up from `at` at `speed`.
    static Effects::ParticleEmitter one(float speed = 0.0F)
    {
        return {.loop = false,
                .rate = 0.0F,
                .burst = 1,
                .shape = Effects::EmitterShape::Point,
                .lifetimeMin = 1.0F,
                .lifetimeMax = 1.0F,
                .speedMin = 0.0F,
                .speedMax = 0.0F,
                .gravity = -speed, // nothing pushes sideways, so where it is is known
                .sizeStart = 0.6F,
                .sizeEnd = 0.6F,
                .colorStart = {1.0F, 1.0F, 1.0F, 1.0F},
                .colorEnd = {1.0F, 1.0F, 1.0F, 1.0F},
                .softness = 0.0F};
    }

    void step(float seconds)
    {
        m_effects.update(m_scene, {.seconds = seconds, .playing = true});
    }

    /// @brief Draws the effects as they are now over black, with everything in the scene at `depth` metres (0: nothing
    ///        there). The camera is at the origin and looks along +Z.
    void draw(float depth = 0.0F, bool perspective = false)
    {
        const Math::CameraLens lens{.type = perspective ? Math::ProjectionType::Perspective
                                                        : Math::ProjectionType::Orthographic,
                                    .verticalFov = Math::toRadians(90.0F),
                                    .orthographicHeight = 2.0F,
                                    .nearZ = 0.1F,
                                    .farZ = 10.1F};
        const Math::CameraMatrices camera = Math::cameraMatrices(Math::Transform{}, lens, 1.0F);
        const float cleared = depth <= 0.0F ? 0.0F : perspective ? 0.1F / depth : (10.1F - depth) / 10.0F;
        Rhi::IRhiDevice& rhi = m_render->device();
        ASSERT_TRUE(rhi.beginFrame());
        RenderGraph graph;
        const Rhi::TextureHandle colorTexture = m_target->texture();
        const Rhi::TextureHandle depthTexture = m_depth;
        const GraphResource color = graph.import(colorTexture, Rhi::ResourceState::Undefined, "Target");
        const GraphResource sceneDepth = graph.import(depthTexture, Rhi::ResourceState::Undefined, "Depth");
        graph.addPass(
            {.name = "Clear",
             .accesses = {{color, Rhi::ResourceState::ColorTarget}, {sceneDepth, Rhi::ResourceState::DepthTarget}},
             .record = [=](Rhi::IRhiCommandList& commands)
             {
                 commands.beginRendering(Rhi::RenderTargets{.color = colorTexture,
                                                            .clearColor = Math::Color{0.0F, 0.0F, 0.0F, 1.0F},
                                                            .depth = depthTexture,
                                                            .clearDepth = cleared});
                 commands.endRendering();
             }});
        m_pass->beginFrame(rhi.frameSlot());
        m_pass->simulate(graph, rhi.frameSlot(), m_effects.frame());
        const EffectPassInputs inputs{.frameSlot = rhi.frameSlot(),
                                      .view = camera.view,
                                      .projection = camera.projection,
                                      .viewProjection = camera.viewProjection,
                                      .width = c_size,
                                      .height = c_size,
                                      .color = color,
                                      .colorTexture = colorTexture,
                                      .depth = sceneDepth,
                                      .depthTexture = depthTexture};
        m_pass->addPass(graph, inputs);
        graph.compile();
        const Rhi::ResourceState state = graph.finalState(color);
        Jobs::JobSystem jobs{{.threadCount = 1}, m_log}; // one recording thread: the device was made with one
        Result<std::vector<Rhi::IRhiCommandList*>> lists = graph.execute(rhi, jobs);
        ASSERT_TRUE(lists) << lists.error().message;
        Result<Rhi::IRhiCommandList*> tail = rhi.commandList(0);
        ASSERT_TRUE(tail);
        (*tail)->barrier(colorTexture, state, Rhi::ResourceState::CopySource);
        m_target->copyToCpu(**tail);
        lists->push_back(*tail);
        ASSERT_TRUE(rhi.endFrame(*lists));
        rhi.waitIdle();
    }

    /// @brief The green of the last picture at a place, −1 to 1 both ways, Y up.
    [[nodiscard]] int at(float x, float y) const
    {
        const auto index = [](float from)
        {
            return static_cast<std::size_t>((from + 1.0F) * 0.5F * static_cast<float>(c_size));
        };
        return static_cast<int>(m_target->pixels()[(index(-y) * c_size + index(x)) * 4 + 1]);
    }

    Log::LogSystem m_logSystem{{.appName = "Test", .directory = {}, .console = true}};
    Log::Logger m_log{m_logSystem.createLogger("RHI")};
    Events::EventBus m_events{Memory::globalTracker()};
    FileSystem::FileSystem m_files{m_log};
    UuidGenerator m_ids;
    Assets::AssetManager m_assets{m_files, m_ids, m_log};
    Scene::Scene m_scene{m_ids, *std::pmr::new_delete_resource()};
    Effects::EffectScene m_effects;
    std::unique_ptr<RenderDevice> m_render;
    std::unique_ptr<PipelineLibrary> m_library;
    std::unique_ptr<EffectPass> m_pass;
    Rhi::TextureHandle m_depth{};
    std::unique_ptr<OffscreenTarget> m_target;
};
} // namespace

// T9: a particle shows where it's made, moves, and is gone after its life.
TEST_F(EffectPassTest, MakesMovesAndForgetsParticles)
{
    m_scene.registry().emplace<Effects::ParticleEmitter>(make({0.0F, -0.5F, 5.0F}), one(0.4F));
    step(0.0F);
    draw();
    EXPECT_GT(at(0.0F, -0.5F), 200) << "where it was made, before any time passes";
    EXPECT_LT(at(0.0F, 0.3F), 5);
    EXPECT_LT(at(0.5F, -0.5F), 5) << "round and small";
    for (int i = 0; i < 60; ++i)
    {
        step(0.01F);
        draw();
    }
    // ½ · 3.924 m/s² · 0.6² = 0.71 m up.
    EXPECT_GT(at(0.0F, 0.21F), 200);
    EXPECT_LT(at(0.0F, -0.5F), 5) << "it moved on";
    step(0.5F);
    draw();
    EXPECT_LT(at(0.0F, 0.21F), 5) << "dead";

    // Paused: drawn where it is.
    m_effects.clear();
    m_scene.registry().clear<Effects::ParticleEmitter>();
    m_scene.registry().emplace<Effects::ParticleEmitter>(make({0.0F, 0.0F, 5.0F}), one());
    step(0.1F);
    draw();
    step(0.0F);
    draw();
    EXPECT_GT(at(0.0F, 0.0F), 200);
}

// The scene hides what's behind it, and what's just in front fades: with both kinds of camera.
TEST_F(EffectPassTest, FadesIntoTheScene)
{
    for (const bool perspective : {false, true})
    {
        m_effects.clear();
        m_scene.registry().clear<Effects::ParticleEmitter>();
        Effects::ParticleEmitter soft = one();
        soft.softness = 1.0F;
        soft.sizeStart = soft.sizeEnd = 3.0F;
        m_scene.registry().emplace<Effects::ParticleEmitter>(make({0.0F, 0.0F, 5.0F}), soft);
        step(0.0F);
        draw(4.0F, perspective);
        EXPECT_LT(at(0.0F, 0.0F), 3) << "behind a wall";
        draw(5.5F, perspective);
        EXPECT_NEAR(at(0.0F, 0.0F), 128, 8) << "half a metre before it";
        draw(8.0F, perspective);
        EXPECT_GT(at(0.0F, 0.0F), 240);
        draw(0.0F, perspective);
        EXPECT_GT(at(0.0F, 0.0F), 240) << "before the empty sky";
    }
}

// Cloudiness tears holes into the soft dot, and stays inside it.
TEST_F(EffectPassTest, TearsIntoWisps)
{
    Effects::ParticleEmitter puff = one();
    puff.sizeStart = puff.sizeEnd = 1.6F;
    puff.cloudiness = 1.0F;
    m_scene.registry().emplace<Effects::ParticleEmitter>(make({0.0F, 0.0F, 5.0F}), puff);
    step(0.0F);
    draw();
    int darkest = 255;
    int brightest = 0;
    for (int i = 0; i < 32; ++i) // around at one distance: a soft dot has one brightness there
    {
        const float turn = static_cast<float>(i) * 0.19635F;
        const int there = at(std::cos(turn) * 0.35F, std::sin(turn) * 0.35F);
        darkest = std::min(darkest, there);
        brightest = std::max(brightest, there);
    }
    EXPECT_GT(brightest - darkest, 60);
    EXPECT_LT(at(0.95F, 0.0F), 3) << "past its edge";
}

// A beam and a trail are bands between their points that face the camera.
TEST_F(EffectPassTest, DrawsRibbons)
{
    const entt::entity gun = make({-0.8F, 0.5F, 5.0F});
    m_scene.registry().emplace<Effects::Beam>(gun, Effects::Beam{.target = make({0.8F, 0.5F, 5.0F}),
                                                                 .widthStart = 0.4F,
                                                                 .widthEnd = 0.4F,
                                                                 .colorStart = {1.0F, 1.0F, 1.0F, 1.0F},
                                                                 .colorEnd = {1.0F, 1.0F, 1.0F, 1.0F},
                                                                 .brightness = 1.0F});
    const entt::entity ship = make({0.0F, -0.9F, 5.0F});
    m_scene.registry().emplace<Effects::Trail>(ship, Effects::Trail{.duration = 1.0F,
                                                                    .widthStart = 0.4F,
                                                                    .widthEnd = 0.4F,
                                                                    .colorStart = {1.0F, 1.0F, 1.0F, 1.0F},
                                                                    .colorEnd = {1.0F, 1.0F, 1.0F, 1.0F},
                                                                    .blend = Effects::EffectBlend::Alpha,
                                                                    .softness = 0.0F});
    step(0.01F);
    m_scene.registry().get<Scene::WorldTransform>(ship).matrix._42 = 0.0F;
    step(0.01F);
    draw();
    for (const float x : {-0.7F, 0.0F, 0.7F})
    {
        EXPECT_GT(at(x, 0.5F), 200) << "the beam at " << x;
        EXPECT_LT(at(x, 0.8F), 5);
    }
    EXPECT_LT(at(0.95F, 0.5F), 5) << "past its end";
    EXPECT_GT(at(0.0F, -0.5F), 200) << "the trail";
    EXPECT_LT(at(0.5F, -0.5F), 5);
    draw(3.0F);
    EXPECT_LT(at(0.0F, 0.5F), 5) << "behind a wall";
}

// Frames that weren't drawn (a hidden window) are made up for, and more emitters than fit get another buffer.
TEST_F(EffectPassTest, CatchesUpAndGrows)
{
    Effects::ParticleEmitter steady = one();
    steady.loop = true;
    steady.burst = 0;
    steady.rate = 50.0F;
    m_scene.registry().emplace<Effects::ParticleEmitter>(make({0.0F, 0.0F, 5.0F}), steady);
    step(0.03F);
    draw();
    EXPECT_EQ(m_pass->bufferCount(), 1U);
    for (int i = 0; i < 300; ++i)
    {
        step(0.02F);
    }
    draw();
    EXPECT_GT(at(0.0F, 0.0F), 200);

    Effects::ParticleEmitter large = steady;
    large.maxParticles = 60'000;
    m_scene.registry().emplace<Effects::ParticleEmitter>(make({-0.6F, 0.6F, 5.0F}), large);
    m_scene.registry().emplace<Effects::ParticleEmitter>(make({0.6F, 0.6F, 5.0F}), large);
    step(0.1F);
    draw();
    EXPECT_EQ(m_pass->bufferCount(), 3U);
    EXPECT_GT(at(-0.6F, 0.6F), 200);
    EXPECT_GT(at(0.6F, 0.6F), 200);
    EXPECT_GT(at(0.0F, 0.0F), 200) << "the first one keeps its particles";
}
} // namespace Meow2::Renderer
