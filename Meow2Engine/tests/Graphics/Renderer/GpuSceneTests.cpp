/// @file
/// @brief The GPU-driven path on a real GPU (`MEOW2_GPU_TESTS=ON`): compute culling, indirect drawing, vertex pulling,
///        reversed-Z depth, and the render graph recording on jobs.

#include "Assets/SkinnedBar.h"
#include "Assets/TestFiles.h"
#include "Graphics/Renderer/ComputeTestProgram.h"
#include "Graphics/Rhi/RhiTestBackend.h"

#include <Meow2/Animation/AnimationLibrary.h>
#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Material/MaterialFile.h>
#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Assets/Texture/Image.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Effects/NebulaField.h>
#include <Meow2/Game/AnimationAudience.h>
#include <Meow2/Game/MeshPoser.h>
#include <Meow2/Graphics/Renderer/FrameResources.h>
#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Graphics/Renderer/MaterialLibrary.h>
#include <Meow2/Graphics/Renderer/MeshProcessing.h>
#include <Meow2/Graphics/Renderer/NebulaPass.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Graphics/Renderer/SkyAtmosphere.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Math/Camera.h>
#include <Meow2/Math/Packing.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Math/Transform.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Light.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <DirectXMath.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_size = 64;
constexpr std::uint32_t c_recordingThreads = 8;

/// @brief A headless device, jobs and a scene of cubes.
class GpuSceneTest : public ::testing::Test
{
protected:
    GpuSceneTest()
        : m_logSystem({.appName = "Test", .directory = {}, .console = true})
        , m_log(m_logSystem.createLogger("RHI"))
        , m_files(m_log)
        , m_assets(m_files, m_ids, m_log)
        , m_jobs({.threadCount = c_recordingThreads}, m_log)
    {
    }

    void SetUp() override
    {
        ASSERT_TRUE(m_files.mountDirectory("cooked", MEOW2_COOKED_DIR).has_value());
        Result<std::unique_ptr<RenderDevice>> device = RenderDevice::create({.backend = Rhi::c_testBackend,
                                                                             .appName = "Meow2 tests",
                                                                             .validation = true,
                                                                             .presentation = false,
                                                                             .recordingThreads = c_recordingThreads},
                                                                            m_log);
        ASSERT_TRUE(device) << device.error().message;
        m_render = std::move(*device);
        m_library = std::make_unique<PipelineLibrary>(PipelineLibraryDeps{*m_render, m_assets, m_events, m_log});
    }

    void TearDown() override
    {
        m_compute.reset();
        m_scene.reset();
        m_sky.reset(); // after the scene, which refers to it
        m_library.reset();
        if (m_depth.isSet())
        {
            m_render->device().destroy(m_depth);
        }
        m_target.reset();
        m_render->device().waitIdle();
        EXPECT_EQ(m_render->device().validationErrorCount(), 0U);
    }

    void makeScene(std::uint32_t capacity)
    {
        const Result<Uuid> uuid = Uuid::parse("01a1b5e2-3c12-8000-80a4-7b19d2e6c053");
        ASSERT_TRUE(uuid);
        const Result<AssetId> shader = AssetId::fromUuid(*uuid);
        ASSERT_TRUE(shader);
        // Optional parts: the deferred path (shaders/Deferred.hlsl) and the sun's shadow (shaders/Shadows.hlsl).
        const auto optional = [](bool wanted, const char* id)
        {
            return wanted ? Uuid::parse(id)
                                .and_then([](const Uuid& u) { return AssetId::fromUuid(u); })
                                .value_or(AssetId{})
                          : AssetId{};
        };
        Result<std::unique_ptr<GpuScene>> scene =
            GpuScene::create(*m_render, *m_library,
                             {.shader = *shader,
                              .deferredShader = optional(m_withDeferred, "01a1b5e2-3c1c-8000-80a4-7b19d2e6c05d"),
                              .shadowShader = optional(m_withShadows, "01a1b5e2-3c1e-8000-80a4-7b19d2e6c05f"),
                              .rayShadowShader = optional(m_withRays, "01a1b5e2-3c23-8000-80a4-7b19d2e6c064"),
                              .probeShader = optional(m_withRays, "01a1b5e2-3c26-8000-80a4-7b19d2e6c067"),
                              .occlusionShader = optional(true, "01a1b5e2-3c27-8000-80a4-7b19d2e6c068"),
                              .screenSpaceShader = optional(true, "01a1b5e2-3c29-8000-80a4-7b19d2e6c06a"),
                              .fogShader = optional(true, "01a1b5e2-3c2a-8000-80a4-7b19d2e6c06b"),
                              .resolveShader = optional(true, "01a1b5e2-3c2e-8000-80a4-7b19d2e6c06f"),
                              .instanceCapacity = capacity,
                              .colorFormat = OffscreenTarget::format()});
        ASSERT_TRUE(scene) << scene.error().message;
        m_scene = std::move(*scene);
        m_scene->setMeshlets(m_meshlets);
        // The camera looks along +Z from the origin, so the sun is put behind it, lighting what it sees.
        m_scene->setLighting({.sunDirection = {0.4F, 0.8F, -0.6F}});
        ASSERT_TRUE(m_scene->addMesh(makeCube()));
        makeTarget();
    }

    /// @brief Makes the images the scene is drawn into.
    void makeTarget()
    {
        Result<std::unique_ptr<OffscreenTarget>> target = OffscreenTarget::create(m_render->device(), m_size, m_size);
        ASSERT_TRUE(target) << target.error().message;
        m_target = std::move(*target);
        Result<Rhi::TextureHandle> depth = m_render->device().createTexture({.width = m_size,
                                                                             .height = m_size,
                                                                             .format = Rhi::RhiFormat::D32Float,
                                                                             .renderTarget = true,
                                                                             .name = "Depth"});
        ASSERT_TRUE(depth) << depth.error().message;
        m_depth = *depth;
    }

    /// @brief Gives the scene a sky (shaders/Sky.hlsl) to light it and be drawn behind it.
    void makeSky()
    {
        const Result<Uuid> uuid = Uuid::parse("01a1b5e2-3c16-8000-80a4-7b19d2e6c057");
        ASSERT_TRUE(uuid);
        const Result<AssetId> shader = AssetId::fromUuid(*uuid);
        ASSERT_TRUE(shader);
        Result<std::unique_ptr<SkyAtmosphere>> sky =
            SkyAtmosphere::create(*m_render, *m_library, {.shader = *shader, .colorFormat = OffscreenTarget::format()});
        ASSERT_TRUE(sky) << sky.error().message;
        m_sky = std::move(*sky);
        m_scene->setSky(m_sky.get());
    }

    static InstanceDesc instanceAt(const Math::Vec3& position, std::uint32_t material = 1)
    {
        Math::Transform transform;
        transform.position = position;
        InstanceDesc instance{};
        instance.world = Math::toMat4(transform);
        instance.material = material;
        return instance;
    }

    /// @brief A camera at the origin looking down +Z.
    void setCamera(std::uint32_t slot, Math::Frustum& frustum)
    {
        Math::Transform camera;
        camera.rotation = m_cameraRotation;
        camera.position = m_cameraPosition;
        const Math::CameraMatrices matrices = Math::cameraMatrices(camera, m_lens, 1.0F);
        frustum = m_cullFrustum.value_or(Math::frustumFromCamera(matrices)); // a frozen one, or the camera's
        Shader::FrameConstants frame{};
        frame.debugView = m_debugView;
        frame.view = matrices.view;
        frame.projection = matrices.projection;
        frame.viewProjection = matrices.viewProjection;
        frame.cameraPosition = {m_cameraPosition.x, m_cameraPosition.y, m_cameraPosition.z, 1.0F};
        const auto c_side = static_cast<float>(m_size);
        if (m_withViewport)
        {
            frame.viewport = {c_side, c_side, 1.0F / c_side, 1.0F / c_side}; // the light tiles cover it
        }
        frame.jitter = {m_jitter.x, m_jitter.y, 0.0F, 0.0F};
        if (m_sky)
        {
            m_sky->setView(slot, m_skySettings.value_or(SkySettings{.sunDirection = m_sun}), matrices.viewProjection);
        }
        m_scene->setView(slot, frame, frustum);
    }

    /// @brief Runs one frame through the graph and reads the counts back: the draw counts on the indirect path, the
    ///        meshlet counters (m_lastMeshletCounts) on the meshlet path.
    /// @return The draws in every list together (blended instances aren't in any), or on the meshlet path the
    ///         meshlets drawn.
    std::uint32_t runFrame(Math::Frustum& frustum)
    {
        const bool meshlets = m_scene->usesMeshlets();
        const std::uint64_t countBytes =
            meshlets ? MEOW2_TASK_COUNT_SIZE * sizeof(std::uint32_t) : MEOW2_DRAW_LIST_SLOTS * sizeof(std::uint32_t);
        Result<Rhi::BufferHandle> readback =
            m_render->device().createBuffer({.size = countBytes, .memory = Rhi::RhiMemory::Readback});
        EXPECT_TRUE(readback);
        Result<Rhi::IRhiCommandList*> first = m_render->device().beginFrame();
        EXPECT_TRUE(first);
        setCamera(m_render->device().frameSlot(), frustum);

        RenderGraph sceneGraph;
        if (m_sky)
        {
            m_sky->addPasses(sceneGraph, m_render->device().frameSlot());
        }
        if (m_compute)
        {
            m_compute->beginFrame(m_render->device().frameSlot());
            m_compute->simulate(sceneGraph, m_render->device().frameSlot(), m_runs);
        }
        const GraphResource colour = m_scene->addPasses(sceneGraph, m_render->device().frameSlot(), nullptr,
                                                        m_target->texture(), m_depth, m_clear);
        if (m_overlay)
        {
            m_scene->addOverlayPass(sceneGraph, "Overlay", *m_overlay, colour, m_target->texture(), m_depth,
                                    m_render->device().frameSlot());
        }
        sceneGraph.compile();
        m_lastPasses.clear();
        for (const GraphPass& pass : sceneGraph.passes())
        {
            m_lastPasses.emplace_back(pass.name, pass.skipped);
        }
        Result<std::vector<Rhi::IRhiCommandList*>> lists = sceneGraph.execute(m_render->device(), m_jobs);
        EXPECT_TRUE(lists) << lists.error().message;
        m_scene->endFrame(sceneGraph);
        if (m_compute)
        {
            m_compute->endFrame(sceneGraph);
        }
        if (m_sky)
        {
            m_sky->endFrame();
        }

        Result<Rhi::IRhiCommandList*> last = m_render->device().commandList(0);
        EXPECT_TRUE(last);
        lists->push_back(*last);
        Rhi::IRhiCommandList& tail = **last;
        if (meshlets)
        {
            // The scene's own readback pass leaves the counters in CopySource; overlays may have counted since.
            const Rhi::ResourceState counted =
                m_overlay ? Rhi::ResourceState::ShaderWrite : Rhi::ResourceState::CopySource;
            tail.barrier(m_scene->meshletCountBuffer(), counted, Rhi::ResourceState::CopySource);
            tail.copyBuffer(m_scene->meshletCountBuffer(), *readback, countBytes);
            tail.barrier(m_scene->meshletCountBuffer(), Rhi::ResourceState::CopySource, counted);
        }
        else
        {
            tail.barrier(m_scene->countBuffer(), Rhi::ResourceState::IndirectArgs, Rhi::ResourceState::CopySource);
            tail.copyBuffer(m_scene->countBuffer(), *readback, countBytes);
            tail.barrier(m_scene->countBuffer(), Rhi::ResourceState::CopySource, Rhi::ResourceState::IndirectArgs);
        }
        tail.barrier(*readback, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::HostRead);
        tail.barrier(m_target->texture(), sceneGraph.finalState(colour), Rhi::ResourceState::CopySource);
        m_target->copyToCpu(tail);
        EXPECT_TRUE(m_render->device().endFrame(*lists));
        m_render->device().waitIdle();

        if (meshlets)
        {
            std::memcpy(m_lastMeshletCounts.data(), m_render->device().mappedMemory(*readback).data(), countBytes);
            m_render->device().destroy(*readback);
            return m_lastMeshletCounts[MEOW2_TASK_COUNT_MESHLETS];
        }
        std::array<std::uint32_t, MEOW2_DRAW_LIST_SLOTS> counts{};
        std::memcpy(counts.data(), m_render->device().mappedMemory(*readback).data(), countBytes);
        m_render->device().destroy(*readback);
        m_lastCounts = counts;
        return std::accumulate(counts.begin(), counts.end(), 0U);
    }

    /// @brief Runs frames until the GPU's statistics of an identical one are back: the first may have no depth to test
    ///        against yet, the second does, and its counts come when its slot is used again.
    [[nodiscard]] OcclusionStats occlusionAfter(Math::Frustum& frustum)
    {
        for (std::uint32_t i = 0; i < Rhi::c_maxFramesInFlight + 2; ++i)
        {
            (void)runFrame(frustum);
        }
        return m_scene->occlusionStats();
    }

    /// @brief The G-buffer's motion vector in the middle of the last deferred frame.
    /// @param left The state the frame left it in: glass is drawn into it last.
    [[nodiscard]] Math::Vec2 motionAtCentre(Rhi::ResourceState left = Rhi::ResourceState::ShaderRead)
    {
        Rhi::IRhiDevice& device = m_render->device();
        const Rhi::TextureHandle motion = m_scene->gBuffer()[4];
        Result<Rhi::BufferHandle> readback =
            device.createBuffer({.size = std::uint64_t{c_size} * c_size * 4, .memory = Rhi::RhiMemory::Readback});
        EXPECT_TRUE(readback);
        EXPECT_TRUE(device.beginFrame());
        Result<Rhi::IRhiCommandList*> list = device.commandList(0);
        EXPECT_TRUE(list);
        (*list)->barrier(motion, left, Rhi::ResourceState::CopySource);
        (*list)->copyTextureToBuffer(motion, *readback);
        (*list)->barrier(motion, Rhi::ResourceState::CopySource, left);
        (*list)->barrier(*readback, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::HostRead);
        EXPECT_TRUE(device.endFrame(std::vector<Rhi::IRhiCommandList*>{*list}));
        device.waitIdle();
        std::array<std::uint16_t, 2> half{};
        std::memcpy(half.data(),
                    device.mappedMemory(*readback).data() + (std::size_t{c_size / 2} * c_size + c_size / 2) * 4, 4);
        device.destroy(*readback);
        return Math::Vec2{Math::fromHalf(half[0]), Math::fromHalf(half[1])};
    }

    /// @brief The target's pixels after the last runFrame(), RGBA8.
    [[nodiscard]] std::vector<std::uint8_t> image() const
    {
        std::vector<std::uint8_t> pixels(std::size_t{m_size} * m_size * 4);
        std::memcpy(pixels.data(), m_target->pixels().data(), pixels.size());
        return pixels;
    }

    [[nodiscard]] std::array<std::uint8_t, 4> pixelAt(std::uint32_t x, std::uint32_t y) const
    {
        std::array<std::uint8_t, 4> pixel{};
        std::memcpy(pixel.data(), m_target->pixels().data() + (std::size_t{y} * m_size + x) * 4, 4);
        return pixel;
    }

    std::uint32_t m_size = c_size; ///< The target's width and height in pixels; set it before makeScene().
    bool m_meshlets = false;     ///< The meshlet path; off by default, since most tests check the indirect draw counts.
    bool m_withShadows = false;  ///< Give the scene the sun's shadow (shaders/Shadows.hlsl).
    bool m_withRays = false;     ///< Give the scene ray-traced shadows (shaders/RayShadows.hlsl).
    bool m_withDeferred = false; ///< Give the scene the deferred path (shaders/Deferred.hlsl).
    std::array<std::uint32_t, MEOW2_TASK_COUNT_SIZE> m_lastMeshletCounts{}; ///< From the last meshlet-path frame.
    Math::Vec2 m_jitter{};                                                  ///< FrameConstants::jitter, in clip space.
    bool m_withViewport = true;                                             ///< Whether the frame says how big it is.
    std::uint32_t m_debugView = 0;              ///< FrameConstants::debugView, for the DEBUG_VIEW = 1 pipelines.
    std::optional<Math::Frustum> m_cullFrustum; ///< Culls with this instead of the camera's (frozen culling).
    Math::Vec3 m_cameraPosition{};              ///< Where the camera is.
    Math::Quat m_cameraRotation{};              ///< The camera at the origin; identity looks down +Z.
    Math::CameraLens m_lens{};                  ///< And what it sees with.
    std::optional<DrawPipelines> m_overlay;     ///< Drawn over the scene after its passes.
    Math::Color m_clear{.a = 1.0F};             ///< The colour the scene clears to.
    Log::LogSystem m_logSystem;
    Log::Logger m_log;
    Events::EventBus m_events{Memory::globalTracker()};
    FileSystem::FileSystem m_files;
    UuidGenerator m_ids;
    Assets::AssetManager m_assets;
    Jobs::JobSystem m_jobs;
    std::unique_ptr<RenderDevice> m_render;
    std::unique_ptr<PipelineLibrary> m_library;
    std::unique_ptr<SkyAtmosphere> m_sky;     ///< Optional: declared before the scene, which refers to it.
    std::optional<SkySettings> m_skySettings; ///< A whole sky instead of m_sun alone.
    Math::Vec3 m_sun{0.4F, 0.8F, -0.6F};      ///< The sky's sun: the same as the fixture's scene lighting.
    std::unique_ptr<GpuScene> m_scene;
    std::unique_ptr<OffscreenTarget> m_target;
    Rhi::TextureHandle m_depth;
    std::unique_ptr<ComputePass> m_compute; ///< Optional: runs m_runs before the scene.
    std::vector<Effects::ComputeRun> m_runs;
    std::array<std::uint32_t, MEOW2_DRAW_LIST_SLOTS> m_lastCounts{}; ///< Per list, from the last runFrame().
    /// @brief The last runFrame()'s passes: name, and whether it was skipped.
    std::vector<std::pair<std::string, bool>> m_lastPasses;
};
} // namespace

TEST_F(GpuSceneTest, CubeIsVisible)
{
    makeScene(1);
    const std::vector<InstanceDesc> instances{instanceAt({0.0F, 0.0F, 3.0F})};
    m_scene->setInstances(instances);
    Math::Frustum frustum{};

    EXPECT_EQ(runFrame(frustum), 1U);
    const auto center = pixelAt(c_size / 2, c_size / 2);
    EXPECT_GT(center[0] + center[1] + center[2], 0) << "the cube";
    const auto corner = pixelAt(0, 0);
    EXPECT_EQ(corner[0] + corner[1] + corner[2], 0) << "the clear colour";
}

TEST_F(GpuSceneTest, HundredThousandInstancesCullLikeTheCpu)
{
    constexpr std::uint32_t c_count = 100'000;
    constexpr std::uint32_t c_side = 47; // 47³ is a little over 100k
    makeScene(c_count);
    std::vector<InstanceDesc> instances;
    instances.reserve(c_count);
    for (std::uint32_t i = 0; i < c_count; ++i)
    {
        const auto x = static_cast<float>(i % c_side) - 23.0F;
        const auto y = static_cast<float>((i / c_side) % c_side) - 23.0F;
        const auto z = static_cast<float>(i / (c_side * c_side)) - 23.0F;
        instances.push_back(instanceAt({x * 3.0F, y * 3.0F, z * 3.0F}, i));
    }
    m_scene->setInstances(instances);
    Math::Frustum frustum{};

    const std::uint32_t drawn = runFrame(frustum);

    const float radius = std::sqrt(0.75F);
    std::uint32_t expected = 0;
    for (const InstanceDesc& instance : instances)
    {
        const Math::Sphere sphere{.center = {instance.world.m[3][0], instance.world.m[3][1], instance.world.m[3][2]},
                                  .radius = radius};
        expected += Math::test(frustum, sphere) != Math::Containment::Outside ? 1U : 0U;
    }
    EXPECT_GT(drawn, 0U);
    EXPECT_LT(drawn, c_count);
    EXPECT_EQ(drawn, expected);
}

TEST_F(GpuSceneTest, ReversedDepthKeepsTheNearestCube)
{
    makeScene(2);
    // The far cube is drawn second, so only the depth test can keep the near one on top.
    const std::vector<InstanceDesc> instances{instanceAt({0.0F, 0.0F, 3.0F}, 1), instanceAt({0.0F, 0.0F, 6.0F}, 2)};
    m_scene->setInstances(instances);
    Math::Frustum frustum{};
    EXPECT_EQ(runFrame(frustum), 2U);
    const auto both = pixelAt(c_size / 2, c_size / 2);

    const std::vector<InstanceDesc> nearOnly{instanceAt({0.0F, 0.0F, 3.0F}, 1)};
    m_scene->setInstances(nearOnly);
    EXPECT_EQ(runFrame(frustum), 1U);
    EXPECT_EQ(pixelAt(c_size / 2, c_size / 2), both);
}
TEST_F(GpuSceneTest, ModelDrawsWithItsTexture)
{
    makeScene(4);
    // A quad 3 units in front of the camera, facing it, with a red texture: the importer's output, made by hand.
    Assets::ImportedModel model;
    Assets::Image red{.width = 2, .height = 2, .pixels = {}};
    for (int i = 0; i < 4; ++i)
    {
        red.pixels.insert(red.pixels.end(), {std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}});
    }
    model.images.push_back(red);
    Assets::ImportedMaterial material;
    material.baseColor.image = 0;
    material.metallicFactor = 0.0F; // a dielectric shows its colour; a metal (glTF's default) only reflects
    model.materials.push_back(material);
    Assets::ImportedPrimitive quad;
    quad.positions = {{-1.0F, -1.0F, 0.0F}, {-1.0F, 1.0F, 0.0F}, {1.0F, 1.0F, 0.0F}, {1.0F, -1.0F, 0.0F}};
    quad.normals.assign(4, Math::Vec3{0.0F, 0.0F, -1.0F});
    quad.uvs = {{0.0F, 1.0F}, {0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}};
    quad.indices = {0, 1, 2, 0, 2, 3}; // clockwise seen from the camera
    quad.material = 0;
    quad.bounds = {.center = {0.0F, 0.0F, 0.0F}, .extents = {1.0F, 1.0F, 0.0F}};
    model.meshes.push_back({.name = "Quad", .primitives = {quad}});
    Assets::ImportedNode node;
    node.local.position = Math::WorldPosition{0.0F, 0.0F, 3.0F};
    node.mesh = 0;
    model.nodes.push_back(node);

    RenderMeshes meshes;
    const Result<std::vector<AssetId>> meshIds = uploadModel(*m_scene, model, m_ids, meshes, m_log);
    ASSERT_TRUE(meshIds) << meshIds.error().message;
    Scene::Scene world{m_ids, Memory::globalTracker()};
    Scene::TransformHierarchy hierarchy{world, m_jobs};
    const std::vector<entt::entity> entities = instantiateModel(world, hierarchy, model, *meshIds);
    ASSERT_EQ(entities.size(), 1U);
    hierarchy.update();
    std::vector<InstanceDesc> instances;
    const std::optional<Math::Aabb> bounds = gatherInstances(world, meshes, instances);
    ASSERT_EQ(instances.size(), 1U);
    ASSERT_TRUE(bounds);
    EXPECT_NEAR(bounds->center.z, 3.0F, 1e-5F);
    m_scene->setInstances(instances);
    Math::Frustum frustum{};

    EXPECT_EQ(runFrame(frustum), 1U);
    const auto center = pixelAt(c_size / 2, c_size / 2);
    EXPECT_GT(center[0], 100) << "red from the texture, lit";
    EXPECT_LT(center[1], 30);
    EXPECT_LT(center[2], 30);

    // The same model whose image couldn't be read (the importer leaves it empty): a pink and black checker instead.
    model.images.front() = {};
    const Result<std::vector<AssetId>> without = uploadModel(*m_scene, model, m_ids, meshes, m_log);
    ASSERT_TRUE(without) << without.error().message;
    world.registry().get<MeshRenderer>(entities.front()).mesh = without->front();
    static_cast<void>(gatherInstances(world, meshes, instances));
    m_scene->setInstances(instances);
    ASSERT_EQ(runFrame(frustum), 1U);
    int pink = 0;
    int black = 0;
    for (std::uint32_t y = c_size * 3 / 8; y < c_size * 5 / 8; ++y)
    {
        for (std::uint32_t x = c_size * 3 / 8; x < c_size * 5 / 8; ++x)
        {
            const auto pixel = pixelAt(x, y);
            EXPECT_LT(pixel[1], 60) << "never green or white";
            pink += pixel[0] > 100 && pixel[2] > 100 ? 1 : 0;
            black += pixel[0] < 60 && pixel[2] < 60 ? 1 : 0;
        }
    }
    const auto quarter = static_cast<int>(c_size * c_size / 16) / 4;
    EXPECT_GT(pink, quarter) << "about half the squares";
    EXPECT_GT(black, quarter) << "and the other half";
}

// #375: a part whose primitive names no material had no slot, so MeshRenderer::materials was ignored on it.
TEST_F(GpuSceneTest, PartWithoutMaterialCanBeOverridden)
{
    makeScene(4);
    Assets::ImportedPrimitive triangle;
    triangle.positions = {{-1.0F, -1.0F, 0.0F}, {-1.0F, 1.0F, 0.0F}, {1.0F, 1.0F, 0.0F}};
    triangle.normals.assign(3, Math::Vec3{0.0F, 0.0F, -1.0F});
    triangle.uvs.assign(3, Math::Vec2{0.0F, 0.0F});
    triangle.indices = {0, 1, 2};
    triangle.bounds = {.center = {0.0F, 0.0F, 0.0F}, .extents = {1.0F, 1.0F, 0.0F}};
    ASSERT_LT(triangle.material, 0) << "no material unless one is named";
    Assets::ImportedNode node;
    node.mesh = 0;

    // Without any material in the file the part is slot 0; beside named ones it comes after them, which keep theirs.
    for (const std::uint32_t named : {0U, 2U})
    {
        SCOPED_TRACE(named);
        Assets::ImportedModel model;
        model.materials.resize(named);
        Assets::ImportedMesh mesh{.name = "Part", .primitives = {}};
        for (std::uint32_t i = 0; i < named; ++i)
        {
            mesh.primitives.push_back(triangle);
            mesh.primitives.back().material = static_cast<std::int32_t>(i);
        }
        mesh.primitives.push_back(triangle);
        model.meshes.push_back(mesh);
        model.nodes.push_back(node);

        RenderMeshes meshes;
        const Result<std::vector<AssetId>> meshIds = uploadModel(*m_scene, model, m_ids, meshes, m_log);
        ASSERT_TRUE(meshIds) << meshIds.error().message;
        Scene::Scene world{m_ids, Memory::globalTracker()};
        Scene::TransformHierarchy hierarchy{world, m_jobs};
        const std::vector<entt::entity> entities = instantiateModel(world, hierarchy, model, *meshIds);
        ASSERT_EQ(entities.size(), 1U);
        hierarchy.update();

        const AssetId other = m_ids.next<AssetId::c_kind>();
        constexpr std::uint32_t c_other = 77;
        std::vector<AssetId>& overrides = world.registry().get<MeshRenderer>(entities.front()).materials;
        overrides.resize(named + 1);
        overrides.back() = other;
        std::vector<InstanceDesc> instances;
        static_cast<void>(gatherInstances(
            world, meshes, instances, nullptr, [other](AssetId id) -> std::optional<std::uint32_t>
            { return id == other ? std::optional<std::uint32_t>{std::uint32_t{c_other}} : std::nullopt; }));
        ASSERT_EQ(instances.size(), named + 1U);
        EXPECT_EQ(std::ranges::count(instances, c_other, &InstanceDesc::material), 1);
        EXPECT_EQ(instances.back().material, c_other) << "the part without a material";
    }
}
namespace
{
/// @brief A 2 × 2 quad in the XY plane facing -Z (towards a camera on -Z), clockwise from there, U along +X.
MeshData makeQuad()
{
    const std::array<Math::Vec3, 4> positions{
        {{-1.0F, -1.0F, 0.0F}, {-1.0F, 1.0F, 0.0F}, {1.0F, 1.0F, 0.0F}, {1.0F, -1.0F, 0.0F}}};
    const std::array<Math::Vec3, 4> normals{
        {{0.0F, 0.0F, -1.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 0.0F, -1.0F}}};
    // The bitangent, cross(normal, tangent) × w, must point to decreasing V (+Y here): cross(-Z, +X) = -Y, so w = -1.
    const std::array<Math::Vec4, 4> tangents{
        {{1.0F, 0.0F, 0.0F, -1.0F}, {1.0F, 0.0F, 0.0F, -1.0F}, {1.0F, 0.0F, 0.0F, -1.0F}, {1.0F, 0.0F, 0.0F, -1.0F}}};
    const std::array<Math::Vec2, 4> uvs{{{0.0F, 1.0F}, {0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}}};
    const std::array<std::uint32_t, 6> indices{0, 1, 2, 0, 2, 3};
    return makeMesh({.positions = positions, .normals = normals, .tangents = tangents, .uvs = uvs, .indices = indices},
                    {.center = {0.0F, 0.0F, 0.0F}, .extents = {1.0F, 1.0F, 0.01F}});
}

/// @brief A transform that only moves. (Built by assignment: Transform::rotation has no default member initialiser,
///        so a designated initialiser naming only some fields warns on Clang.)
Math::Transform at(const Math::Vec3& position)
{
    Math::Transform transform;
    transform.position = position;
    return transform;
}

/// @brief An instance of `mesh` with a transform.
InstanceDesc instanceOf(const Math::Transform& transform, std::uint32_t mesh, std::uint32_t material)
{
    InstanceDesc instance{};
    instance.world = Math::toMat4(transform);
    instance.mesh = mesh;
    instance.material = material;
    return instance;
}

/// @brief A 1 × 1 image of one colour.
Assets::Image solidImage(std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    return {.width = 1, .height = 1, .pixels = {std::byte{r}, std::byte{g}, std::byte{b}, std::byte{255}}};
}

/// @brief The sum of a pixel's colour channels.
int brightness(const std::array<std::uint8_t, 4>& pixel)
{
    return pixel[0] + pixel[1] + pixel[2];
}
} // namespace

TEST_F(GpuSceneTest, MirroredAndDoubleSidedInstancesDraw)
{
    makeScene(4);
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    ASSERT_TRUE(quad);
    const Result<std::uint32_t> oneSided = m_scene->addMaterial({.metallic = 0.0F});
    const Result<std::uint32_t> twoSided = m_scene->addMaterial({.metallic = 0.0F, .doubleSided = true});
    ASSERT_TRUE(oneSided && twoSided);
    Math::Frustum frustum{};

    // Turned around, the quad shows its back: culled when one-sided, drawn when double-sided.
    Math::Transform behind = at({0.0F, 0.0F, 3.0F});
    behind.rotation = Math::fromAxisAngle(Math::c_up, Math::c_pi);
    std::vector<InstanceDesc> instances{instanceOf(behind, *quad, *oneSided)};
    m_scene->setInstances(instances);
    EXPECT_EQ(runFrame(frustum), 1U);
    EXPECT_EQ(brightness(pixelAt(c_size / 2, c_size / 2)), 0) << "one-sided, seen from behind: culled";

    instances = {instanceOf(behind, *quad, *twoSided)};
    m_scene->setInstances(instances);
    EXPECT_EQ(runFrame(frustum), 1U);
    EXPECT_EQ(m_lastCounts[MEOW2_DRAW_LIST_DOUBLE_SIDED], 1U);
    EXPECT_GT(brightness(pixelAt(c_size / 2, c_size / 2)), 60) << "double-sided: drawn, and lit from its own side";

    // Mirrored by a negative scale, the front faces wind the other way; the mirrored list culls the right side.
    Math::Transform mirrored = at({0.0F, 0.0F, 3.0F});
    mirrored.scale = {-1.0F, 1.0F, 1.0F};
    instances = {instanceOf(mirrored, *quad, *oneSided)};
    m_scene->setInstances(instances);
    EXPECT_EQ(runFrame(frustum), 1U);
    EXPECT_EQ(m_lastCounts[MEOW2_DRAW_LIST_MIRRORED], 1U);
    EXPECT_GT(brightness(pixelAt(c_size / 2, c_size / 2)), 60) << "mirrored: its front face is visible";
}

TEST_F(GpuSceneTest, BlendedMaterialMixesWithWhatsBehind)
{
    makeScene(4);
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    ASSERT_TRUE(quad);
    const Result<std::uint32_t> green =
        m_scene->addMaterial({.baseColorFactor = {0.0F, 1.0F, 0.0F, 1.0F}, .metallic = 0.0F});
    const Result<std::uint32_t> glass =
        m_scene->addMaterial({.baseColorFactor = {1.0F, 0.0F, 0.0F, 0.5F}, .metallic = 0.0F, .blend = true});
    ASSERT_TRUE(green && glass);
    Math::Frustum frustum{};

    std::vector<InstanceDesc> instances{instanceOf(at({0.0F, 0.0F, 4.0F}), *quad, *green)};
    m_scene->setInstances(instances);
    EXPECT_EQ(runFrame(frustum), 1U);
    const auto opaque = pixelAt(c_size / 2, c_size / 2);
    EXPECT_GT(opaque[1], 60);

    instances.push_back(instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, *glass));
    m_scene->setInstances(instances);
    EXPECT_EQ(runFrame(frustum), 1U) << "the blended quad isn't in the indirect lists";
    const auto mixed = pixelAt(c_size / 2, c_size / 2);
    EXPECT_GT(mixed[0], 60) << "red from the glass";
    EXPECT_GT(mixed[1], 30) << "green through it";
    EXPECT_LT(mixed[1], opaque[1]) << "but less of it";
}

TEST_F(GpuSceneTest, NormalMapChangesLighting)
{
    makeScene(4);
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    ASSERT_TRUE(quad);
    // A normal tilted 45° towards +U (+X), where the sun is: x = 0.707 encodes as 218, z as 218.
    const Result<std::uint32_t> tilted = m_scene->addTexture(solidImage(218, 128, 218), false, "Tilted normal");
    ASSERT_TRUE(tilted);
    const Result<std::uint32_t> flat = m_scene->addMaterial({.metallic = 0.0F});
    const Result<std::uint32_t> bumpy =
        m_scene->addMaterial({.metallic = 0.0F, .normal = {.texture = static_cast<std::int32_t>(*tilted)}});
    ASSERT_TRUE(flat && bumpy);
    m_scene->setLighting({.sunDirection = {1.0F, 0.0F, -1.0F}, .sunIntensity = 2.0F});
    Math::Frustum frustum{};

    std::vector<InstanceDesc> instances{instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, *flat)};
    m_scene->setInstances(instances);
    EXPECT_EQ(runFrame(frustum), 1U);
    const int flatLight = brightness(pixelAt(c_size / 2, c_size / 2));

    instances = {instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, *bumpy)};
    m_scene->setInstances(instances);
    EXPECT_EQ(runFrame(frustum), 1U);
    const int bumpyLight = brightness(pixelAt(c_size / 2, c_size / 2));
    EXPECT_GT(bumpyLight, flatLight + 20) << "the map turns the surface towards the sun";
}

TEST_F(GpuSceneTest, TextureTransformMovesTheTexture)
{
    makeScene(4);
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    ASSERT_TRUE(quad);
    // Four texels across: red, green, green, red. The quad's centre is U = 0.5, between the two greens; offset by half
    // the texture it's U = 1.0, which wraps to between the two reds.
    Assets::Image stripes{.width = 4, .height = 1, .pixels = {}};
    for (const std::uint8_t red : std::array<std::uint8_t, 4>{255, 0, 0, 255})
    {
        stripes.pixels.insert(stripes.pixels.end(), {std::byte{red}, std::byte{static_cast<std::uint8_t>(255 - red)},
                                                     std::byte{0}, std::byte{255}});
    }
    const Result<std::uint32_t> texture = m_scene->addTexture(stripes, true, "Stripes");
    ASSERT_TRUE(texture);
    const auto textureIndex = static_cast<std::int32_t>(*texture);
    const Result<std::uint32_t> plain =
        m_scene->addMaterial({.baseColor = {.texture = textureIndex}, .metallic = 0.0F});
    const Result<std::uint32_t> moved =
        m_scene->addMaterial({.baseColor = {.texture = textureIndex, .uvOffset = {0.5F, 0.0F}}, .metallic = 0.0F});
    ASSERT_TRUE(plain && moved);
    Math::Frustum frustum{};

    std::vector<InstanceDesc> instances{instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, *plain)};
    m_scene->setInstances(instances);
    EXPECT_EQ(runFrame(frustum), 1U);
    const auto before = pixelAt(c_size / 2, c_size / 2);
    EXPECT_GT(before[1], before[0] + 50) << "green in the middle";

    instances = {instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, *moved)};
    m_scene->setInstances(instances);
    EXPECT_EQ(runFrame(frustum), 1U);
    const auto after = pixelAt(c_size / 2, c_size / 2);
    EXPECT_GT(after[0], after[1] + 50) << "red in the middle once the texture moves by half";
}

TEST_F(GpuSceneTest, SmoothMetalReflectsTheSky)
{
    makeScene(4);
    makeSky();
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    const Result<std::uint32_t> mirror = m_scene->addMaterial({.metallic = 1.0F, .roughness = 0.05F});
    ASSERT_TRUE(quad && mirror);
    Math::Frustum frustum{};
    // The camera looks along +Z. Tilted back 45°, the quad reflects the view straight up, into the sky; tilted
    // forward, straight down, at the ground. (The target is linear, so the values are small: the zenith is darker
    // than ground lit by a sun 53° up.)
    std::array<std::array<std::uint8_t, 4>, 2> seen{};
    for (const float tilt : {45.0F, -45.0F})
    {
        Math::Transform transform = at({0.0F, 0.0F, 3.0F});
        transform.rotation = Math::fromAxisAngle({1.0F, 0.0F, 0.0F}, Math::toRadians(tilt));
        const std::vector<InstanceDesc> instances{instanceOf(transform, *quad, *mirror)};
        m_scene->setInstances(instances);
        EXPECT_EQ(runFrame(frustum), 1U);
        seen[tilt > 0.0F ? 0 : 1] = pixelAt(c_size / 2, c_size / 2);
    }
    const auto& sky = seen[0];
    const auto& ground = seen[1];
    const auto values =
        std::format("sky {} {} {}, ground {} {} {}", sky[0], sky[1], sky[2], ground[0], ground[1], ground[2]);
    EXPECT_GT(sky[2], sky[0] * 2 + 4) << "blue from the sky overhead: " << values;
    EXPECT_GT(ground[0], ground[2]) << "the sunlit ground is a warm grey: " << values;
    EXPECT_GT(ground[0], sky[0] + 10) << "the two reflections differ: " << values;
    const auto corner = pixelAt(0, 0);
    EXPECT_GT(corner[0] + corner[1] + corner[2], 0) << "the sky is drawn behind the scene";
}

namespace
{
/// @brief The pixel a point of the plane z = 3 lands on, for the test camera (origin, +Z, 60° vertical, square).
std::pair<std::uint32_t, std::uint32_t> pixelFor(float x, float y)
{
    const float perUnit = 1.0F / (3.0F * std::tan(Math::toRadians(30.0F))); // NDC per world unit at z = 3
    const auto toPixel = [](float ndc)
    {
        return static_cast<std::uint32_t>((ndc + 1.0F) * 0.5F * c_size);
    };
    return {toPixel(x * perUnit), toPixel(-y * perUnit)};
}

int channel(const std::array<std::uint8_t, 4>& pixel, std::size_t c)
{
    return pixel[c];
}
} // namespace

TEST_F(GpuSceneTest, DebugViewsShowTheirChannel)
{
    makeScene(4);
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    ASSERT_TRUE(quad);
    const Result<std::uint32_t> material =
        m_scene->addMaterial({.baseColorFactor = {0.2F, 0.6F, 0.9F, 1.0F}, .metallic = 0.3F, .roughness = 0.7F});
    ASSERT_TRUE(material);
    const Result<DrawPipelines> views = m_scene->makeDrawPipelines({.options = {{"DEBUG_VIEW", "1"}}, .name = "Views"});
    ASSERT_TRUE(views) << views.error().message;
    m_scene->setPipelineOverride(*views);
    const std::vector<InstanceDesc> instances{instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, *material)};
    m_scene->setInstances(instances);
    Math::Frustum frustum{};
    const auto [x, y] = pixelFor(0.4F, 0.3F); // inside the quad, off its diagonal

    // The target is linear RGBA8: a value v reads back as v × 255.
    const auto expectView = [&](std::uint32_t view, std::array<int, 3> expected, const char* name)
    {
        m_debugView = view;
        EXPECT_EQ(runFrame(frustum), 1U);
        const std::array<std::uint8_t, 4> pixel = pixelAt(x, y);
        for (std::size_t c = 0; c < 3; ++c)
        {
            EXPECT_NEAR(channel(pixel, c), expected[c], 3) << name << ", channel " << c;
        }
    };
    expectView(MEOW2_DEBUG_VIEW_BASE_COLOR, {51, 153, 230}, "base colour");
    expectView(MEOW2_DEBUG_VIEW_METALLIC, {77, 77, 77}, "metallic");
    expectView(MEOW2_DEBUG_VIEW_ROUGHNESS, {179, 179, 179}, "roughness");
    expectView(MEOW2_DEBUG_VIEW_GEOMETRY_NORMAL, {128, 128, 0}, "normal (0, 0, -1), towards the camera");
    // Depth: 1 - log2(distance / near) / 16 at distance 3 (the plane) with the default near plane of 0.1.
    const int shade = static_cast<int>((1.0F - std::log2(3.0F / 0.1F) / 16.0F) * 255.0F + 0.5F);
    expectView(MEOW2_DEBUG_VIEW_DEPTH, {shade, shade, shade}, "depth");
}

TEST_F(GpuSceneTest, WireframeDrawsOnlyEdges)
{
    makeScene(4);
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    ASSERT_TRUE(quad);
    const Result<std::uint32_t> material = m_scene->addMaterial({.metallic = 0.0F});
    ASSERT_TRUE(material);
    // Wireframe only: black surfaces (they still write depth), then the edges over them.
    const Result<DrawPipelines> views = m_scene->makeDrawPipelines({.options = {{"DEBUG_VIEW", "1"}}, .name = "Views"});
    const Result<DrawPipelines> wire = m_scene->makeDrawPipelines(
        {.options = {{"DEBUG_VIEW", "2"}}, .fill = Rhi::FillMode::Wireframe, .depthWrite = false, .name = "Wire"});
    ASSERT_TRUE(views && wire);
    m_scene->setPipelineOverride(*views);
    m_debugView = MEOW2_DEBUG_VIEW_BLACK;
    m_overlay = *wire;
    m_clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
    const std::vector<InstanceDesc> instances{instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, *material)};
    m_scene->setInstances(instances);
    Math::Frustum frustum{};
    EXPECT_EQ(runFrame(frustum), 1U);

    // The edge colour is the bright accent (1, 0.353, 0.4).
    const auto isEdge = [](const std::array<std::uint8_t, 4>& pixel)
    {
        return pixel[0] > 200 && pixel[1] < 130;
    };
    const auto [insideX, insideY] = pixelFor(0.5F, -0.5F); // inside, away from every edge and the diagonal
    const std::array<std::uint8_t, 4> inside = pixelAt(insideX, insideY);
    EXPECT_FALSE(isEdge(inside)) << "a face's inside stays black";
    EXPECT_LT(channel(inside, 0) + channel(inside, 1) + channel(inside, 2), 10);
    // Across the middle row: the left and right edges and the diagonal.
    int edges = 0;
    for (std::uint32_t column = 0; column < c_size; ++column)
    {
        edges += isEdge(pixelAt(column, c_size / 2)) ? 1 : 0;
    }
    EXPECT_GE(edges, 3) << "left edge, diagonal, right edge";
    EXPECT_LE(edges, 9) << "edges are lines, not filled";
}

TEST_F(GpuSceneTest, OverdrawCountsLayers)
{
    makeScene(4);
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    ASSERT_TRUE(quad);
    const Result<DrawPipelines> overdraw = m_scene->makeDrawPipelines({.options = {{"DEBUG_VIEW", "1"}},
                                                                       .blend = Rhi::BlendMode::Additive,
                                                                       .depthTest = false,
                                                                       .depthWrite = false,
                                                                       .name = "Overdraw"});
    ASSERT_TRUE(overdraw) << overdraw.error().message;
    m_scene->setPipelineOverride(*overdraw);
    m_debugView = MEOW2_DEBUG_VIEW_OVERDRAW;
    m_clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
    // Two quads side by side, overlapping between x = -0.5 and 1.
    const std::vector<InstanceDesc> instances{instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, 0),
                                              instanceOf(at({0.5F, 0.0F, 3.0F}), *quad, 0)};
    m_scene->setInstances(instances);
    Math::Frustum frustum{};
    EXPECT_EQ(runFrame(frustum), 2U);

    // 1/16 per layer: 16 for one, 32 for two (of 255).
    const auto valueAt = [&](float x)
    {
        const auto [px, py] = pixelFor(x, 0.4F);
        return channel(pixelAt(px, py), 0);
    };
    EXPECT_NEAR(valueAt(-0.75F), 16, 2) << "only the first quad";
    EXPECT_NEAR(valueAt(0.25F), 32, 2) << "both";
    EXPECT_NEAR(valueAt(1.25F), 16, 2) << "only the second quad";
}

TEST_F(GpuSceneTest, FrozenCullingKeepsTheOldFrustum)
{
    makeScene(4);
    const std::vector<InstanceDesc> instances{instanceAt({0.0F, 0.0F, 3.0F})};
    m_scene->setInstances(instances);
    Math::Frustum frustum{};
    m_cameraRotation = Math::fromAxisAngle(Math::Vec3{0.0F, 1.0F, 0.0F}, Math::c_pi); // looking down -Z, away from it
    EXPECT_EQ(runFrame(frustum), 0U) << "behind the camera: culled";

    // Frozen while the camera looked down +Z: the cube is still in that frustum, so it's still drawn.
    m_cullFrustum = Math::frustumFromCamera(Math::cameraMatrices(Math::Transform{}, Math::CameraLens{}, 1.0F));
    EXPECT_EQ(runFrame(frustum), 1U);
}

namespace
{
/// @brief Mesh arrays to build test meshes from. Plain data.
struct TestMesh
{
    std::vector<Math::Vec3> positions;
    std::vector<Math::Vec3> normals;
    std::vector<Math::Vec2> uvs;
    std::vector<std::uint32_t> indices;
};

/// @brief Adds a triangle wound clockwise seen from the side its first vertex's normal faces (the engine's front
///        faces: the cross product of two edges points out of a front face). Skips degenerate ones.
void addTriangle(TestMesh& mesh, std::uint32_t a, std::uint32_t b, std::uint32_t c)
{
    using namespace DirectX;
    const XMVECTOR p0 = Math::load(mesh.positions[a]);
    const XMVECTOR facing = XMVector3Cross(XMVectorSubtract(Math::load(mesh.positions[b]), p0),
                                           XMVectorSubtract(Math::load(mesh.positions[c]), p0));
    if (XMVectorGetX(XMVector3LengthSq(facing)) < 1e-12F)
    {
        return;
    }
    const bool outwards = XMVectorGetX(XMVector3Dot(facing, Math::load(mesh.normals[a]))) > 0.0F;
    mesh.indices.insert(mesh.indices.end(), {a, outwards ? b : c, outwards ? c : b});
}

/// @brief Packs a test mesh.
MeshData build(const TestMesh& mesh, const Math::Aabb& bounds)
{
    return makeMesh({.positions = mesh.positions, .normals = mesh.normals, .uvs = mesh.uvs, .indices = mesh.indices},
                    bounds);
}

/// @brief A unit sphere around the origin, `rings` × `segments` quads, facing outwards.
MeshData makeSphere(std::uint32_t rings, std::uint32_t segments)
{
    TestMesh mesh;
    for (std::uint32_t r = 0; r <= rings; ++r)
    {
        const float theta = Math::c_pi * static_cast<float>(r) / static_cast<float>(rings);
        for (std::uint32_t s = 0; s <= segments; ++s)
        {
            const float phi = 2.0F * Math::c_pi * static_cast<float>(s) / static_cast<float>(segments);
            const Math::Vec3 point{std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
            mesh.positions.push_back(point);
            mesh.normals.push_back(point);
            mesh.uvs.push_back({static_cast<float>(s) / static_cast<float>(segments),
                                static_cast<float>(r) / static_cast<float>(rings)});
        }
    }
    for (std::uint32_t r = 0; r < rings; ++r)
    {
        for (std::uint32_t s = 0; s < segments; ++s)
        {
            const std::uint32_t a = r * (segments + 1) + s;
            const std::uint32_t c = a + segments + 1;
            addTriangle(mesh, a, c, c + 1);
            addTriangle(mesh, a, c + 1, a + 1);
        }
    }
    return build(mesh, {.center = {0.0F, 0.0F, 0.0F}, .extents = {1.0F, 1.0F, 1.0F}});
}

/// @brief A 2 × 2 grid of `cells` × `cells` quads in the XY plane, facing -Z like makeQuad().
MeshData makeGrid(std::uint32_t cells)
{
    TestMesh mesh;
    for (std::uint32_t y = 0; y <= cells; ++y)
    {
        for (std::uint32_t x = 0; x <= cells; ++x)
        {
            const float u = static_cast<float>(x) / static_cast<float>(cells);
            const float v = static_cast<float>(y) / static_cast<float>(cells);
            mesh.positions.push_back({u * 2.0F - 1.0F, v * 2.0F - 1.0F, 0.0F});
            mesh.normals.push_back({0.0F, 0.0F, -1.0F});
            mesh.uvs.push_back({u, 1.0F - v});
        }
    }
    for (std::uint32_t y = 0; y < cells; ++y)
    {
        for (std::uint32_t x = 0; x < cells; ++x)
        {
            const std::uint32_t a = y * (cells + 1) + x;
            const std::uint32_t c = a + cells + 1;
            addTriangle(mesh, a, c, c + 1);
            addTriangle(mesh, a, c + 1, a + 1);
        }
    }
    return build(mesh, {.center = {0.0F, 0.0F, 0.0F}, .extents = {1.0F, 1.0F, 0.01F}});
}

/// @brief How many pixels of two images differ by more than `tolerance` in a colour channel.
std::size_t differentPixels(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b, int tolerance = 1)
{
    std::size_t count = 0;
    for (std::size_t i = 0; i + 3 < a.size() && i + 3 < b.size(); i += 4)
    {
        for (std::size_t c = 0; c < 3; ++c)
        {
            if (std::abs(int{a[i + c]} - int{b[i + c]}) > tolerance)
            {
                ++count;
                break;
            }
        }
    }
    return count;
}
} // namespace

TEST_F(GpuSceneTest, MeshletPathMatchesIndirect)
{
    m_meshlets = true;
    makeScene(8);
    if (!m_scene->meshletsAvailable())
    {
        GTEST_SKIP() << "this GPU has no mesh shaders";
    }
    const Result<std::uint32_t> sphere = m_scene->addMesh(makeSphere(24, 48));
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    const Result<std::uint32_t> oneSided = m_scene->addMaterial({.baseColorFactor = {0.8F, 0.4F, 0.2F, 1.0F}});
    const Result<std::uint32_t> twoSided = m_scene->addMaterial({.metallic = 0.0F, .doubleSided = true});
    ASSERT_TRUE(sphere && quad && oneSided && twoSided);

    // Every list: a turned sphere, a mirrored one, a double-sided quad seen from behind, and the cube.
    Math::Transform turned = at({-1.2F, 0.3F, 5.0F});
    turned.rotation = Math::fromAxisAngle(Math::Vec3{0.3F, 1.0F, 0.0F}, 0.8F);
    Math::Transform mirrored = at({1.2F, -0.4F, 5.0F});
    mirrored.scale = {-1.0F, 1.0F, 1.0F};
    Math::Transform behind = at({0.0F, 1.6F, 6.0F});
    behind.rotation = Math::fromAxisAngle(Math::c_up, Math::c_pi);
    behind.scale = {0.6F, 0.6F, 0.6F};
    const std::vector<InstanceDesc> instances{
        instanceOf(turned, *sphere, *oneSided), instanceOf(mirrored, *sphere, *oneSided),
        instanceOf(behind, *quad, *twoSided), instanceOf(at({0.0F, -1.6F, 4.0F}), 0, 9)};
    m_scene->setInstances(instances);
    Math::Frustum frustum{};

    m_scene->setMeshlets(false);
    EXPECT_EQ(runFrame(frustum), 4U) << "the indirect path draws all four";
    const std::vector<std::uint8_t> indirect = image();

    m_scene->setMeshlets(true);
    ASSERT_TRUE(m_scene->usesMeshlets());
    EXPECT_GT(runFrame(frustum), 0U);
    EXPECT_EQ(differentPixels(indirect, image()), 0U) << "the same triangles, shaded the same way";
}

TEST_F(GpuSceneTest, MeshletCullingSkipsHiddenClusters)
{
    m_meshlets = true;
    makeScene(2);
    if (!m_scene->meshletsAvailable())
    {
        GTEST_SKIP() << "this GPU has no mesh shaders";
    }
    const Result<std::uint32_t> grid = m_scene->addMesh(makeGrid(32));
    const Result<std::uint32_t> sphere = m_scene->addMesh(makeSphere(24, 48));
    const Result<std::uint32_t> oneSided = m_scene->addMaterial({.metallic = 0.0F});
    const Result<std::uint32_t> twoSided = m_scene->addMaterial({.metallic = 0.0F, .doubleSided = true});
    ASSERT_TRUE(grid && sphere && oneSided && twoSided);
    Math::Frustum frustum{};

    // Draws one instance through both paths: the same image, and how many meshlets the meshlet path drew.
    const auto drawBoth = [&](const InstanceDesc& instance)
    {
        const std::vector<InstanceDesc> instances{instance};
        m_scene->setInstances(instances);
        m_scene->setMeshlets(false);
        EXPECT_EQ(runFrame(frustum), 1U);
        const std::vector<std::uint8_t> indirect = image();
        m_scene->setMeshlets(true);
        const std::uint32_t drawn = runFrame(frustum);
        EXPECT_EQ(differentPixels(indirect, image()), 0U) << "culling removed only what can't be seen";
        return drawn;
    };

    // A wide grid reaching far to the left of the view: its instance is drawn, most of its meshlets aren't.
    Math::Transform wide = at({-7.0F, 0.0F, 3.0F});
    wide.scale = {8.0F, 8.0F, 8.0F};
    std::uint32_t drawn = drawBoth(instanceOf(wide, *grid, *oneSided));
    const std::uint32_t gridMeshlets = m_scene->meshletStats().meshlets;
    EXPECT_GT(drawn, 0U);
    EXPECT_LT(drawn, gridMeshlets / 2) << "meshlets outside the frustum are culled";

    // A sphere: the meshlets on its far side face away, so their cones cull them.
    drawn = drawBoth(instanceOf(at({0.0F, 0.0F, 4.0F}), *sphere, *oneSided));
    const std::uint32_t sphereMeshlets = m_scene->meshletStats().meshlets;
    EXPECT_GT(drawn, 0U);
    EXPECT_LT(drawn, sphereMeshlets) << "back-facing meshlets are culled";

    // Double-sided, both sides show: nothing is culled by its cone.
    drawn = drawBoth(instanceOf(at({0.0F, 0.0F, 4.0F}), *sphere, *twoSided));
    EXPECT_EQ(drawn, sphereMeshlets);
    EXPECT_EQ(m_lastMeshletCounts[MEOW2_TASK_COUNT_TRIANGLES], m_scene->meshletStats().triangles);
}

/// @brief A detailed sphere with its simpler levels.
MeshData leveledSphere()
{
    MeshData sphere = makeSphere(64, 128);
    optimizeMesh(sphere);
    buildLevels(sphere);
    buildMeshlets(sphere);
    return sphere;
}

// given a detailed sphere near and far, when levels of detail are on, then the near one is drawn in full and the far
// one from fewer triangles, on both draw paths, and nobody can tell; off, nothing changes
TEST_F(GpuSceneTest, PicksLevelsBySize)
{
    for (const bool meshlets : {false, true})
    {
        m_scene.reset();
        m_target.reset();
        if (m_depth.isSet())
        {
            m_render->device().destroy(m_depth);
            m_depth = {};
        }
        makeScene(4);
        m_scene->setMeshlets(meshlets);
        if (meshlets && !m_scene->meshletsAvailable())
        {
            continue;
        }
        SCOPED_TRACE(meshlets ? "meshlets" : "indirect");
        const Result<std::uint32_t> sphere = m_scene->addMesh(leveledSphere());
        const Result<std::uint32_t> material = m_scene->addMaterial({.metallic = 0.0F});
        ASSERT_TRUE(sphere && material);
        Math::Frustum frustum{};
        m_scene->setOcclusionCulling(OcclusionCulling::On); // it counts, and draws in two phases
        const auto simplerAt = [&](float distance)
        {
            const std::vector<InstanceDesc> instances{instanceOf(at({0.0F, 0.0F, distance}), *sphere, *material)};
            m_scene->setInstances(instances);
            m_scene->setLevelError(0.0F);
            EXPECT_EQ(occlusionAfter(frustum).instancesSimpler, 0U) << "off";
            const std::vector<std::uint8_t> full = image();
            const std::uint32_t triangles = m_lastMeshletCounts[MEOW2_TASK_COUNT_TRIANGLES];
            m_scene->setLevelError(1.0F);
            const OcclusionStats stats = occlusionAfter(frustum);
            EXPECT_EQ(stats.instances, 1U);
            EXPECT_LT(differentPixels(full, image(), 24), 12U) << "at " << distance;
            if (meshlets && stats.instancesSimpler != 0)
            {
                EXPECT_LT(m_lastMeshletCounts[MEOW2_TASK_COUNT_TRIANGLES] * 2, triangles);
                EXPECT_GT(m_lastMeshletCounts[MEOW2_TASK_COUNT_TRIANGLES], 0U);
            }
            return stats.instancesSimpler;
        };
        EXPECT_EQ(simplerAt(1.3F), 0U) << "close enough to touch";
        EXPECT_EQ(simplerAt(12.0F), 1U);
        EXPECT_EQ(simplerAt(40.0F), 1U);
    }
}

// given a static caster with levels and the sun's cached shadow maps, when the camera only turns or the level error
// stays, then no static map is drawn again; another level error draws them all again
TEST_F(GpuSceneTest, StaticShadowsStayCached)
{
    m_withShadows = true;
    makeScene(3);
    m_scene->setShadows({.cascades = {.count = 2, .resolution = 512}});
    m_scene->setLevelError(1.0F);
    const Result<std::uint32_t> sphere = m_scene->addMesh(leveledSphere());
    const Result<std::uint32_t> material = m_scene->addMaterial({.metallic = 0.0F});
    ASSERT_TRUE(sphere && material);
    const std::vector<InstanceDesc> instances{instanceOf(at({0.0F, 0.0F, 9.0F}), *sphere, *material)};
    m_scene->setInstances(instances);
    Math::Frustum frustum{};
    (void)runFrame(frustum);
    const std::uint32_t first = m_scene->staticShadowRedraws();
    EXPECT_EQ(first, 2U);
    m_cameraPosition = {0.0F, 0.0F, 0.001F}; // less than a texel
    m_scene->setLevelError(1.0F);
    (void)runFrame(frustum);
    EXPECT_EQ(m_scene->staticShadowRedraws(), first);
    m_scene->setLevelError(0.0F);
    (void)runFrame(frustum);
    EXPECT_EQ(m_scene->staticShadowRedraws(), first + 2U);
}

// given a wall in front of small cubes and one beside it, when occlusion culling is on, then the cubes behind are
// skipped and the image is the same; when the wall goes or the camera steps aside, they're there in that very frame
TEST_F(GpuSceneTest, SkipsHiddenInstances)
{
    for (const bool deferred : {false, true})
    {
        for (const bool meshlets : {false, true})
        {
            m_scene.reset();
            m_withDeferred = deferred;
            m_size = 96; // not a power of two: the pyramid's first level is smaller than the depth
            m_target.reset();
            if (m_depth.isSet())
            {
                m_render->device().destroy(m_depth);
                m_depth = {};
            }
            m_cameraPosition = {};
            makeScene(64);
            m_scene->setDeferred(deferred);
            m_scene->setMeshlets(meshlets);
            if (meshlets && !m_scene->meshletsAvailable())
            {
                continue;
            }
            SCOPED_TRACE(std::format("deferred {}, meshlets {}", deferred, meshlets));
            std::vector<InstanceDesc> instances;
            InstanceDesc wall = instanceAt({0.0F, 0.0F, 6.0F});
            wall.world = Math::toMat4(
                Math::Transform{.position = {0.0F, 0.0F, 6.0F}, .rotation = {}, .scale = {4.0F, 4.0F, 0.2F}});
            instances.push_back(wall);
            for (int i = 0; i < 25; ++i)
            {
                InstanceDesc cube = instanceAt({});
                const Math::Vec3 position{static_cast<float>(i % 5 - 2) * 0.6F, static_cast<float>(i / 5 - 2) * 0.6F,
                                          12.0F};
                cube.world =
                    Math::toMat4(Math::Transform{.position = position, .rotation = {}, .scale = {0.3F, 0.3F, 0.3F}});
                instances.push_back(cube);
            }
            instances.push_back(instanceAt({5.0F, 0.0F, 14.0F})); // beside the wall
            m_scene->setInstances(instances);
            Math::Frustum frustum{};

            m_scene->setOcclusionCulling(OcclusionCulling::Off);
            (void)runFrame(frustum);
            const std::vector<std::uint8_t> all = image();
            EXPECT_FALSE(m_scene->occlusionStats().valid);
            m_scene->setOcclusionCulling(OcclusionCulling::On);
            (void)runFrame(frustum);
            EXPECT_EQ(differentPixels(all, image()), 0U) << "the first frame, with no depth to go by";
            const OcclusionStats stats = occlusionAfter(frustum);
            EXPECT_EQ(differentPixels(all, image()), 0U);
            ASSERT_TRUE(stats.valid);
            EXPECT_EQ(stats.instances, 27U);
            EXPECT_EQ(stats.instancesHidden, 25U) << "the cubes behind the wall";

            // Frozen: what was hidden stays so, however far the camera goes; an overlay still sees it.
            m_scene->setOcclusionCulling(OcclusionCulling::Frozen);
            m_cullFrustum = frustum;
            m_cameraPosition = {0.0F, 0.0F, 9.0F}; // past the wall
            (void)runFrame(frustum);
            const std::vector<std::uint8_t> frozen = image();
            m_scene->setOcclusionCulling(OcclusionCulling::Off);
            (void)runFrame(frustum);
            EXPECT_GT(differentPixels(frozen, image()), 100U) << "frozen, the cubes are missing from here";
            m_cullFrustum.reset();

            // Stepping past the wall in one frame, nothing is missing.
            m_cameraPosition = {};
            m_scene->setOcclusionCulling(OcclusionCulling::On);
            (void)runFrame(frustum);
            (void)runFrame(frustum);
            m_cameraPosition = {0.0F, 0.0F, 9.0F};
            (void)runFrame(frustum);
            const std::vector<std::uint8_t> stepped = image();
            m_scene->setOcclusionCulling(OcclusionCulling::Off);
            (void)runFrame(frustum);
            EXPECT_EQ(differentPixels(stepped, image()), 0U) << "the second phase drew what came into view";

            // And with the wall gone.
            m_cameraPosition = {};
            m_scene->setOcclusionCulling(OcclusionCulling::On);
            (void)runFrame(frustum);
            (void)runFrame(frustum);
            instances.erase(instances.begin());
            m_scene->setInstances(instances);
            (void)runFrame(frustum);
            const std::vector<std::uint8_t> opened = image();
            m_scene->setOcclusionCulling(OcclusionCulling::Off);
            (void)runFrame(frustum);
            EXPECT_EQ(differentPixels(opened, image()), 0U);
        }
    }
}

// given a cube behind a wall, when an overlay without depth testing is drawn (as picking and the selection outline
// are), then it shows the cube, though the scene skipped it
TEST_F(GpuSceneTest, OverlaysSeeHiddenInstances)
{
    makeScene(4);
    const Result<DrawPipelines> wire = m_scene->makeDrawPipelines({.options = {{"DEBUG_VIEW", "2"}},
                                                                   .fill = Rhi::FillMode::Wireframe,
                                                                   .depthTest = false,
                                                                   .depthWrite = false,
                                                                   .name = "Seen through"});
    ASSERT_TRUE(wire);
    InstanceDesc wall = instanceAt({});
    wall.world =
        Math::toMat4(Math::Transform{.position = {0.0F, 0.0F, 4.0F}, .rotation = {}, .scale = {3.0F, 3.0F, 0.2F}});
    const std::vector<InstanceDesc> instances{wall, instanceAt({0.0F, 0.0F, 9.0F})};
    m_scene->setInstances(instances);
    for (const bool meshlets : {false, true})
    {
        m_scene->setMeshlets(meshlets);
        SCOPED_TRACE(m_scene->usesMeshlets() ? "meshlets" : "indirect");
        Math::Frustum frustum{};
        m_overlay.reset();
        m_scene->setOcclusionCulling(OcclusionCulling::On);
        EXPECT_EQ(occlusionAfter(frustum).instancesHidden, 1U);
        const std::vector<std::uint8_t> plain = image();
        m_overlay = *wire;
        (void)runFrame(frustum);
        const std::vector<std::uint8_t> with = image();
        m_scene->setOcclusionCulling(OcclusionCulling::Off);
        (void)runFrame(frustum);
        EXPECT_EQ(differentPixels(with, image()), 0U);
        EXPECT_GT(differentPixels(with, plain), 0U);
    }
}

// given a big mesh mostly behind a wall, when meshlets are drawn, then its hidden meshlets are skipped one by one
TEST_F(GpuSceneTest, SkipsHiddenMeshlets)
{
    m_meshlets = true;
    makeScene(4);
    if (!m_scene->meshletsAvailable())
    {
        GTEST_SKIP() << "this GPU has no mesh shaders";
    }
    const Result<std::uint32_t> grid = m_scene->addMesh(makeGrid(32));
    const Result<std::uint32_t> material = m_scene->addMaterial({.metallic = 0.0F, .doubleSided = true});
    ASSERT_TRUE(grid && material);
    Math::Transform back = at({0.0F, 0.0F, 8.0F});
    back.scale = {6.0F, 6.0F, 6.0F};
    InstanceDesc wall = instanceAt({});
    wall.world =
        Math::toMat4(Math::Transform{.position = {1.2F, 0.0F, 4.0F}, .rotation = {}, .scale = {2.4F, 6.0F, 0.2F}});
    const std::vector<InstanceDesc> instances{instanceOf(back, *grid, *material), wall};
    m_scene->setInstances(instances);
    Math::Frustum frustum{};
    const std::uint32_t before = runFrame(frustum);
    const std::vector<std::uint8_t> all = image();
    m_scene->setOcclusionCulling(OcclusionCulling::On);
    const OcclusionStats stats = occlusionAfter(frustum);
    EXPECT_EQ(differentPixels(all, image()), 0U);
    EXPECT_EQ(stats.instancesHidden, 0U) << "half of the grid shows";
    EXPECT_GT(stats.meshletsHidden, 0U);
    EXPECT_EQ(m_lastMeshletCounts[MEOW2_TASK_COUNT_MESHLETS] + stats.meshletsHidden, before)
        << "each meshlet is drawn once or hidden";
}

TEST_F(GpuSceneTest, MeshletViewColoursClusters)
{
    m_meshlets = true;
    makeScene(1);
    if (!m_scene->meshletsAvailable())
    {
        GTEST_SKIP() << "this GPU has no mesh shaders";
    }
    const Result<std::uint32_t> sphere = m_scene->addMesh(makeSphere(24, 48));
    const Result<std::uint32_t> material = m_scene->addMaterial({.metallic = 0.0F});
    ASSERT_TRUE(sphere && material);
    Result<DrawPipelines> views = m_scene->makeDrawPipelines({.options = {{"DEBUG_VIEW", "1"}}, .name = "Views"});
    ASSERT_TRUE(views) << views.error().message;
    ASSERT_TRUE(views->hasMeshLists);
    m_scene->setPipelineOverride(*views);
    const std::vector<InstanceDesc> instances{instanceOf(at({0.0F, 0.0F, 3.0F}), *sphere, *material)};
    m_scene->setInstances(instances);
    m_debugView = MEOW2_DEBUG_VIEW_MESHLETS;
    Math::Frustum frustum{};

    EXPECT_GT(runFrame(frustum), 0U);
    std::vector<std::uint32_t> colours;
    for (std::uint32_t y = c_size / 4; y < c_size * 3 / 4; ++y)
    {
        for (std::uint32_t x = c_size / 4; x < c_size * 3 / 4; ++x)
        {
            const std::array<std::uint8_t, 4> pixel = pixelAt(x, y);
            // The hue, without the shading: the largest channel scaled to 255.
            const int top = std::max({int{pixel[0]}, int{pixel[1]}, int{pixel[2]}, 1});
            const std::uint32_t hue = (static_cast<std::uint32_t>(pixel[0] * 7 / top) << 8U) |
                                      (static_cast<std::uint32_t>(pixel[1] * 7 / top) << 4U) |
                                      static_cast<std::uint32_t>(pixel[2] * 7 / top);
            if (std::find(colours.begin(), colours.end(), hue) == colours.end())
            {
                colours.push_back(hue);
            }
        }
    }
    EXPECT_GE(colours.size(), 4U) << "neighbouring meshlets get different colours";

    // The same view on the indirect path: no meshlets to colour, so grey (0.25).
    DrawPipelines indirectViews = *views;
    indirectViews.hasMeshLists = false;
    m_scene->setPipelineOverride(indirectViews);
    EXPECT_FALSE(m_scene->usesMeshlets());
    EXPECT_EQ(runFrame(frustum), 1U);
    const std::array<std::uint8_t, 4> centre = pixelAt(c_size / 2, c_size / 2);
    for (std::size_t c = 0; c < 3; ++c)
    {
        EXPECT_NEAR(int{centre[c]}, 64, 2) << "channel " << c;
    }
}

namespace
{
/// @brief An instance at a position with a scale (the fixture's cube is 1 m across), optionally movable.
InstanceDesc placed(const Math::Vec3& position, const Math::Vec3& scale, bool movable = false)
{
    Math::Transform transform;
    transform.position = position;
    transform.scale = scale;
    InstanceDesc instance{};
    instance.world = Math::toMat4(transform);
    instance.material = 1;
    instance.movable = movable;
    return instance;
}

/// @brief The camera the shadow tests use: at the origin, looking ahead and down at the ground.
const Math::Quat c_lookingDown = Math::lookRotation({0.0F, -0.45F, 1.0F});

/// @brief The pixel a world point lands on, for that camera, or for one looking straight ahead.
std::array<std::uint32_t, 2> pixelOf(const Math::Vec3& world, std::uint32_t size = c_size, bool down = true)
{
    using namespace DirectX;
    Math::Transform camera;
    camera.rotation = down ? c_lookingDown : Math::Quat{};
    const Math::CameraMatrices matrices = Math::cameraMatrices(camera, Math::CameraLens{}, 1.0F);
    const XMVECTOR clip =
        XMVector4Transform(XMVectorSetW(Math::load(world), 1.0F), Math::load(matrices.viewProjection));
    const float x = XMVectorGetX(clip) / XMVectorGetW(clip);
    const float y = XMVectorGetY(clip) / XMVectorGetW(clip);
    return {static_cast<std::uint32_t>((x * 0.5F + 0.5F) * size), static_cast<std::uint32_t>((0.5F - y * 0.5F) * size)};
}

/// @brief The ground's top is at y = -1.45: a slab 8 m across, 0.1 m thick, centred 6 m ahead.
constexpr float c_groundTop = -1.45F;
} // namespace

TEST_F(GpuSceneTest, BoxShadowsTheGround)
{
    m_withShadows = true;
    m_withDeferred = true;
    makeScene(2);
    m_cameraRotation = c_lookingDown;
    // The sun nearly overhead, a little towards +Z: the box's shadow falls just in front of it.
    m_scene->setLighting({.sunDirection = {0.0F, 1.0F, 0.15F}});
    m_scene->setShadows({.cascades = {.count = 4, .resolution = 1024}});
    m_scene->setInstances(std::vector<InstanceDesc>{placed({0.0F, -1.5F, 6.0F}, {8.0F, 0.1F, 8.0F}),
                                                    placed({0.0F, 0.0F, 6.0F}, {1.0F, 1.0F, 1.0F})});
    const auto under = pixelOf({0.0F, c_groundTop, 5.6F});  // in the box's shadow
    const auto beside = pixelOf({2.5F, c_groundTop, 5.6F}); // in the sun
    for (const bool deferred : {false, true})
    {
        m_scene->setDeferred(deferred);
        Math::Frustum frustum;
        static_cast<void>(runFrame(frustum));
        EXPECT_EQ(m_scene->drewDeferred(), deferred);
        EXPECT_EQ(m_scene->shadowCascades().size(), 4U);
        const auto shadowed = pixelAt(under[0], under[1]);
        const auto lit = pixelAt(beside[0], beside[1]);
        const int shadowedSum = shadowed[0] + shadowed[1] + shadowed[2];
        const int litSum = lit[0] + lit[1] + lit[2];
        EXPECT_GT(litSum, 0) << "the ground is drawn";
        EXPECT_LT(shadowedSum * 10, litSum * 7)
            << (deferred ? "deferred" : "forward") << ": the ground under the box is darker than beside it";
    }
}

namespace
{
/// @brief Lights of every kind scattered through what the default camera sees, the same each run.
std::vector<LightDesc> scatteredLights(std::uint32_t count)
{
    Math::Random random{7};
    std::vector<LightDesc> lights;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        Math::Vec3 direction = random.unitVector();
        lights.push_back({.spot = i % 2 == 1,
                          .position = {random.range(-8.0F, 8.0F), random.range(-4.0F, 4.0F), random.range(1.0F, 20.0F)},
                          .direction = direction,
                          .color = {random.range(0.2F, 1.0F), random.range(0.2F, 1.0F), random.range(0.2F, 1.0F), 1.0F},
                          .intensity = 2.0F,
                          .range = random.range(0.5F, 3.0F),
                          .innerAngle = 0.3F,
                          .outerAngle = random.range(0.35F, 1.2F)});
    }
    return lights;
}
} // namespace

// #300: every light that reaches any point behind a tile's pixels has its bit set in that tile, checked point by point
// on the CPU; and most tiles hold far fewer lights than there are.
TEST_F(GpuSceneTest, LightTilesMatchBruteForce)
{
    makeScene(1);
    m_scene->setInstances(std::vector<InstanceDesc>{instanceAt({0.0F, 0.0F, 30.0F})});
    m_scene->setLights(scatteredLights(200));
    Math::Frustum frustum;
    static_cast<void>(runFrame(frustum));
    const std::uint32_t count = m_scene->lightsInView();
    ASSERT_GT(count, 64U) << "more than two words of bits";

    // The same list the view built: buildLightGrid() is deterministic.
    LightGrid grid;
    const Math::CameraMatrices matrices = Math::cameraMatrices(Math::Transform{}, Math::CameraLens{}, 1.0F);
    buildLightGrid(scatteredLights(200), matrices.view, frustum, grid);
    ASSERT_EQ(grid.lights.size(), count);

    constexpr std::uint32_t c_wide = (c_size + MEOW2_LIGHT_TILE_SIZE - 1) / MEOW2_LIGHT_TILE_SIZE;
    const std::uint32_t words = (count + 31) / 32;
    const std::uint64_t bytes = std::uint64_t{c_wide} * c_wide * words * 4;
    Result<Rhi::BufferHandle> readback =
        m_render->device().createBuffer({.size = bytes, .memory = Rhi::RhiMemory::Readback});
    ASSERT_TRUE(readback);
    ASSERT_TRUE(m_render->device().beginFrame());
    Result<Rhi::IRhiCommandList*> list = m_render->device().commandList(0);
    ASSERT_TRUE(list);
    const Rhi::BufferHandle tiles = m_scene->lightTileBuffer();
    (*list)->barrier(tiles, Rhi::ResourceState::ShaderRead, Rhi::ResourceState::CopySource);
    (*list)->copyBuffer(tiles, *readback, bytes);
    (*list)->barrier(tiles, Rhi::ResourceState::CopySource, Rhi::ResourceState::ShaderRead);
    (*list)->barrier(*readback, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::HostRead);
    ASSERT_TRUE(m_render->device().endFrame(std::array<Rhi::IRhiCommandList*, 1>{*list}));
    m_render->device().waitIdle();
    std::vector<std::uint32_t> masks(bytes / 4);
    std::memcpy(masks.data(), m_render->device().mappedMemory(*readback).data(), bytes);
    m_render->device().destroy(*readback);

    std::uint32_t missing = 0;
    std::uint64_t marked = 0;
    const float tangent = std::tan(Math::CameraLens{}.verticalFov * 0.5F);
    for (std::uint32_t ty = 0; ty < c_wide; ++ty)
    {
        for (std::uint32_t tx = 0; tx < c_wide; ++tx)
        {
            const std::uint32_t* const tile = masks.data() + (std::size_t{ty} * c_wide + tx) * words;
            for (std::uint32_t light = 0; light < count; ++light)
            {
                const bool set = (tile[light / 32] >> (light % 32) & 1U) != 0;
                marked += set ? 1U : 0U;
                bool reaches = false;
                for (std::uint32_t sample = 0; sample < 4 * 100 && !reaches; ++sample)
                {
                    const float px = std::min((static_cast<float>(tx) + static_cast<float>(sample % 2)) * 16.0F,
                                              static_cast<float>(c_size));
                    const float py = std::min((static_cast<float>(ty) + static_cast<float>(sample / 2 % 2)) * 16.0F,
                                              static_cast<float>(c_size));
                    const float z = static_cast<float>(sample / 4) * 0.25F + 0.2F;
                    const float x = (px / static_cast<float>(c_size) * 2.0F - 1.0F) * tangent * z;
                    const float y = (1.0F - py / static_cast<float>(c_size) * 2.0F) * tangent * z;
                    const Shader::float4& bounds = grid.lights[light].bounds;
                    const float dx = x - bounds.x;
                    const float dy = y - bounds.y;
                    const float dz = z - bounds.z;
                    reaches = dx * dx + dy * dy + dz * dz < grid.lights[light].color.w * grid.lights[light].color.w;
                }
                missing += reaches && !set ? 1U : 0U;
            }
        }
    }
    EXPECT_EQ(missing, 0U) << "lights missing from tiles they touch";
    EXPECT_LT(marked * 2, std::uint64_t{c_wide} * c_wide * count) << "tiles hold only some of the lights";
}

// #300: forward (with its tile and depth-bin lookup) and deferred light the same scene the same way, with many lights;
// and lights change the picture at all.
TEST_F(GpuSceneTest, LocalLightsForwardMatchesDeferred)
{
    m_withDeferred = true;
    makeScene(64);
    m_scene->setLighting({.sunDirection = {0.0F, 1.0F, 0.0F}, .sunIntensity = 0.0F});
    std::vector<InstanceDesc> instances;
    for (int i = 0; i < 64; ++i)
    {
        instances.push_back(instanceAt({static_cast<float>(i % 8) * 1.5F - 5.0F, static_cast<float>(i / 8) - 4.0F,
                                        8.0F + static_cast<float>(i % 5) * 2.0F},
                                       static_cast<std::uint32_t>(i) + 1U));
    }
    m_scene->setInstances(instances);
    Math::Frustum frustum;
    static_cast<void>(runFrame(frustum));
    const std::vector<std::uint8_t> unlit = image();
    m_scene->setLights(scatteredLights(300));
    m_scene->setDeferred(false);
    static_cast<void>(runFrame(frustum));
    const std::vector<std::uint8_t> forward = image();
    m_scene->setDeferred(true);
    static_cast<void>(runFrame(frustum));
    ASSERT_TRUE(m_scene->drewDeferred());
    const std::vector<std::uint8_t> deferred = image();

    std::size_t changed = 0;
    std::size_t different = 0;
    for (std::size_t i = 0; i < forward.size(); ++i)
    {
        changed += std::abs(int{forward[i]} - int{unlit[i]}) > 8 ? 1U : 0U;
        different += std::abs(int{forward[i]} - int{deferred[i]}) > 8 ? 1U : 0U;
    }
    EXPECT_GT(changed, forward.size() / 50) << "the lights show";
    EXPECT_LT(different, forward.size() / 1000) << "the same picture either way (but for the G-buffer's rounding)";
}

// #331, T3: a clear coat over a rough, dark surface reflects the sun as varnish does; its roughness spreads it out.
TEST_F(GpuSceneTest, ClearCoatReflectsTheSun)
{
    m_withDeferred = true;
    makeScene(4);
    m_scene->setLighting({.sunDirection = {0.0F, 0.0F, -1.0F}}); // behind the camera: the quad mirrors it at its middle
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    const MaterialDesc plain{.baseColorFactor = {0.05F, 0.05F, 0.05F, 1.0F}, .metallic = 0.0F, .roughness = 1.0F};
    MaterialDesc coated = plain;
    coated.clearCoat = 1.0F;
    coated.clearCoatRoughness = 0.3F;
    MaterialDesc dull = coated;
    dull.clearCoatRoughness = 1.0F;
    ASSERT_TRUE(quad);
    for (const bool deferred : {false, true})
    {
        SCOPED_TRACE(deferred ? "deferred" : "forward");
        m_scene->setDeferred(deferred);
        std::vector<int> middle;
        for (const MaterialDesc& desc : {plain, coated, dull})
        {
            const Result<std::uint32_t> material = m_scene->addMaterial(desc);
            ASSERT_TRUE(material);
            m_scene->setInstances(std::vector<InstanceDesc>{instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, *material)});
            Math::Frustum frustum{};
            EXPECT_EQ(runFrame(frustum), 1U);
            middle.push_back(brightness(pixelAt(c_size / 2, c_size / 2)));
        }
        EXPECT_GT(middle[1], middle[0] + 60) << "the coat's highlight";
        EXPECT_GT(middle[1], middle[2] + 60) << "a rough coat has no sharp one";
    }
}

// #331, T4: a sheen lights a sphere's edges, not its middle.
TEST_F(GpuSceneTest, SheenBrightensTheEdges)
{
    m_withDeferred = true;
    makeScene(4);
    m_scene->setLighting({.sunDirection = {0.0F, 0.0F, -1.0F}});
    const Result<std::uint32_t> sphere = m_scene->addMesh(makeSphere(32, 64));
    MaterialDesc cloth{.baseColorFactor = {0.02F, 0.02F, 0.02F, 1.0F}, .metallic = 0.0F, .roughness = 1.0F};
    const Result<std::uint32_t> plain = m_scene->addMaterial(cloth);
    cloth.sheenColor = {1.0F, 0.0F, 0.0F, 1.0F};
    cloth.sheenRoughness = 0.4F;
    const Result<std::uint32_t> sheen = m_scene->addMaterial(cloth);
    ASSERT_TRUE(sphere && plain && sheen);
    for (const bool deferred : {false, true})
    {
        SCOPED_TRACE(deferred ? "deferred" : "forward");
        m_scene->setDeferred(deferred);
        std::array<std::array<std::uint8_t, 4>, 2> centre{};
        std::array<std::array<std::uint8_t, 4>, 2> edge{};
        for (const std::size_t i : {std::size_t{0}, std::size_t{1}})
        {
            m_scene->setInstances(
                std::vector<InstanceDesc>{instanceOf(at({0.0F, 0.0F, 3.0F}), *sphere, i == 0 ? *plain : *sheen)});
            Math::Frustum frustum{};
            EXPECT_EQ(runFrame(frustum), 1U);
            centre[i] = pixelAt(c_size / 2, c_size / 2);
            // The last pixel of the sphere on the middle row, a little inside its outline.
            std::uint32_t x = c_size - 1;
            while (x > 0 && brightness(pixelAt(x, c_size / 2)) == 0)
            {
                --x;
            }
            edge[i] = pixelAt(x - 1, c_size / 2);
        }
        const int edgeGain = edge[1][0] - edge[0][0];
        const int centreGain = centre[1][0] - centre[0][0];
        EXPECT_GT(edgeGain, 20);
        EXPECT_GT(edgeGain, centreGain * 2) << "centre " << centreGain;
        EXPECT_LE(edge[1][2], edge[0][2] + 1) << "a red sheen adds no blue";
    }
}

// #356, T6: a glowing outline lights a sphere's edges and not its middle, on solid and see-through materials.
TEST_F(GpuSceneTest, EdgeGlowLightsTheOutline)
{
    m_withDeferred = true;
    makeScene(4);
    m_scene->setLighting({.sunDirection = {0.0F, 0.0F, -1.0F}});
    const Result<std::uint32_t> sphere = m_scene->addMesh(makeSphere(32, 64));
    MaterialDesc desc{
        .baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F}, .metallic = 0.0F, .roughness = 1.0F, .specular = 0.0F};
    desc.edgeColor = {1.0F, 0.0F, 0.0F, 1.0F};
    const Result<std::uint32_t> solid = m_scene->addMaterial(desc);
    desc.baseColorFactor.a = 0.0F;
    desc.blend = true;
    const Result<std::uint32_t> shield = m_scene->addMaterial(desc);
    ASSERT_TRUE(sphere && solid && shield);
    for (const bool deferred : {false, true})
    {
        std::array<int, 2> outline{};
        for (const std::size_t i : {std::size_t{0}, std::size_t{1}})
        {
            SCOPED_TRACE(std::format("{} {}", deferred ? "deferred" : "forward", i == 0 ? "solid" : "see-through"));
            m_scene->setDeferred(deferred);
            m_scene->setInstances(
                std::vector<InstanceDesc>{instanceOf(at({0.0F, 0.0F, 3.0F}), *sphere, i == 0 ? *solid : *shield)});
            Math::Frustum frustum{};
            (void)runFrame(frustum);
            std::string row;
            for (std::uint32_t x = 0; x < c_size; ++x)
            {
                outline[i] += pixelAt(x, c_size / 2)[0];
                row += std::format("{} ", pixelAt(x, c_size / 2)[0]);
            }
            EXPECT_GT(outline[i], 400) << row;
            EXPECT_LT(pixelAt(c_size / 2, c_size / 2)[0], 5) << "nothing in the middle";
        }
        // Without a surface under it it's no darker, and the far side's outline shows through as well.
        EXPECT_GT(outline[1], outline[0]);
        EXPECT_LT(outline[1], 2 * outline[0]);
    }
}

// #356, T6: grid lines are where they should be, as far apart on a larger copy, and a side they lie in isn't filled.
TEST_F(GpuSceneTest, GridGlowDrawsLines)
{
    m_withDeferred = true;
    makeScene(4);
    m_scene->setLighting({.sunDirection = {0.0F, 0.0F, -1.0F}});
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    MaterialDesc desc{
        .baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F}, .metallic = 0.0F, .roughness = 1.0F, .specular = 0.0F};
    desc.gridColor = {1.0F, 0.0F, 0.0F, 1.0F};
    desc.gridSize = 1.0F;
    desc.gridWidth = 0.2F;
    const Result<std::uint32_t> solid = m_scene->addMaterial(desc);
    desc.baseColorFactor.a = 0.0F;
    desc.blend = true;
    const Result<std::uint32_t> hologram = m_scene->addMaterial(desc);
    ASSERT_TRUE(quad && solid && hologram);
    // The most separate lines any row of the picture crosses.
    const auto linesAcross = [&]
    {
        int most = 0;
        for (std::uint32_t y = 0; y < c_size; ++y)
        {
            int lines = 0;
            bool inLine = false;
            for (std::uint32_t x = 0; x < c_size; ++x)
            {
                const bool lit = pixelAt(x, y)[0] > 100;
                lines += lit && !inLine ? 1 : 0;
                inLine = lit;
            }
            most = std::max(most, lines);
        }
        return most;
    };
    for (const bool deferred : {false, true})
    {
        for (const std::uint32_t material : {*solid, *hologram})
        {
            SCOPED_TRACE(std::format("{} material {}", deferred ? "deferred" : "forward", material));
            m_scene->setDeferred(deferred);
            Math::Frustum frustum{};
            // The quad faces along Z, and the line through its middle on that axis lies in it.
            m_scene->setInstances(std::vector<InstanceDesc>{instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, material)});
            (void)runFrame(frustum);
            EXPECT_GT(pixelAt(c_size / 2, c_size / 2)[0], 100) << "lines cross in the middle";
            EXPECT_EQ(linesAcross(), 3) << "2 m wide: the sides and the middle";
            // Twice as large and twice as far: the same on screen, but for its lines.
            Math::Transform large = at({0.0F, 0.0F, 6.0F});
            large.scale = {2.0F, 2.0F, 2.0F};
            m_scene->setInstances(std::vector<InstanceDesc>{instanceOf(large, *quad, material)});
            (void)runFrame(frustum);
            EXPECT_EQ(linesAcross(), 5) << "4 m wide";
        }
    }
}

// #331, T5: the strength of a non-metal's reflections and its index of refraction; metals ignore both.
TEST_F(GpuSceneTest, SpecularChangesReflections)
{
    m_withDeferred = true;
    makeScene(4);
    m_scene->setLighting({.sunDirection = {0.0F, 0.0F, -1.0F}});
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    ASSERT_TRUE(quad);
    const auto middleOf = [&](const MaterialDesc& desc)
    {
        const Result<std::uint32_t> material = m_scene->addMaterial(desc);
        EXPECT_TRUE(material);
        m_scene->setInstances(std::vector<InstanceDesc>{instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, *material)});
        Math::Frustum frustum{};
        EXPECT_EQ(runFrame(frustum), 1U);
        return pixelAt(c_size / 2, c_size / 2);
    };
    for (const bool deferred : {false, true})
    {
        SCOPED_TRACE(deferred ? "deferred" : "forward");
        m_scene->setDeferred(deferred);
        MaterialDesc desc{.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F}, .metallic = 0.0F, .roughness = 0.5F};
        const int usual = brightness(middleOf(desc));
        desc.ior = 1.8F;
        const int strong = brightness(middleOf(desc));
        desc.ior = 1.5F;
        desc.specularColor = {1.0F, 0.0F, 0.0F, 1.0F};
        const std::array<std::uint8_t, 4> red = middleOf(desc);
        desc.specular = 0.0F;
        const int none = brightness(middleOf(desc));
        EXPECT_GT(usual, 10);
        EXPECT_GT(strong, usual + 10) << "bends light more, reflects more";
        EXPECT_GT(red[0], red[2] + 3) << "tinted";
        EXPECT_EQ(none, 0) << "a black surface that reflects nothing";

        MaterialDesc metal{.baseColorFactor = {0.5F, 0.4F, 0.3F, 1.0F}, .metallic = 1.0F, .roughness = 0.5F};
        const int before = brightness(middleOf(metal));
        metal.specular = 0.0F;
        metal.ior = 2.0F;
        EXPECT_NEAR(brightness(middleOf(metal)), before, 3) << "metals reflect their own colour";
    }
}

namespace
{
/// @brief A scene to look through glass at: a glowing wall behind, which nothing but its own light shows.
class GlassTest : public GpuSceneTest
{
protected:
    void SetUp() override
    {
        GpuSceneTest::SetUp();
        m_withDeferred = true;
        makeScene(16);
        m_scene->setLighting(
            {.sunIntensity = 0.0F, .skyColor = {0.0F, 0.0F, 0.0F, 1.0F}, .groundColor = {0.0F, 0.0F, 0.0F, 1.0F}});
        const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
        ASSERT_TRUE(quad);
        m_quad = *quad;
        m_grey = glowing({0.4F, 0.4F, 0.4F, 1.0F});
        m_red = glowing({0.8F, 0.0F, 0.0F, 1.0F});
    }

    /// @brief A black material that glows.
    std::uint32_t glowing(const Math::Color& light)
    {
        return m_scene
            ->addMaterial({.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F}, .metallic = 0.0F, .emissiveFactor = light})
            .value_or(0);
    }

    /// @brief Clear, smooth glass to change.
    static MaterialDesc clearGlass()
    {
        return {.metallic = 0.0F, .roughness = 0.0F, .transmission = 1.0F};
    }

    /// @brief The wall: 6 m ahead, big enough to fill the picture from `left` on.
    [[nodiscard]] InstanceDesc wall(float left = -8.0F) const
    {
        Math::Transform transform = at({left + 8.0F, 0.0F, 6.0F});
        transform.scale = {8.0F, 8.0F, 1.0F};
        return instanceOf(transform, m_quad, m_grey);
    }

    /// @brief A pane 3 m ahead that fills the picture, turned by an angle around Y.
    [[nodiscard]] InstanceDesc pane(const MaterialDesc& desc, float angle = 0.0F)
    {
        Math::Transform transform = at({0.0F, 0.0F, 3.0F});
        transform.scale = {6.0F, 6.0F, 1.0F};
        transform.rotation = Math::fromAxisAngle(Math::c_up, angle);
        return instanceOf(transform, m_quad, m_scene->addMaterial(desc).value_or(0));
    }

    /// @brief Draws instances and gives the middle pixel.
    std::array<std::uint8_t, 4> draw(const std::vector<InstanceDesc>& instances)
    {
        m_scene->setInstances(instances);
        Math::Frustum frustum{};
        (void)runFrame(frustum);
        return pixelAt(c_size / 2, c_size / 2);
    }

    /// @brief How many passes of a name the last frame had.
    [[nodiscard]] std::ptrdiff_t passes(std::string_view name) const
    {
        return std::ranges::count(m_lastPasses, name, &std::pair<std::string, bool>::first);
    }

    std::uint32_t m_quad = 0; ///< makeQuad().
    std::uint32_t m_grey = 0; ///< The wall's material.
    std::uint32_t m_red = 0;  ///< A red one.
};
} // namespace

// #335, T3: glass shows what's behind it, tinted by its colour; without transmission it hides it.
TEST_F(GlassTest, ShowsWhatIsBehind)
{
    for (const bool deferred : {false, true})
    {
        SCOPED_TRACE(deferred ? "deferred" : "forward");
        m_scene->setDeferred(deferred);
        const int bare = brightness(draw({wall()}));
        ASSERT_GT(bare, 100);
        MaterialDesc desc = clearGlass();
        const std::array<std::uint8_t, 4> clear = draw({wall(), pane(desc)});
        EXPECT_LT(brightness(clear), bare) << "it reflects a little";
        EXPECT_GT(brightness(clear), bare - 24);
        desc.baseColorFactor = {1.0F, 0.1F, 0.1F, 1.0F};
        const std::array<std::uint8_t, 4> tinted = draw({wall(), pane(desc)});
        EXPECT_NEAR(tinted[0], clear[0], 3);
        EXPECT_LT(tinted[1], clear[1] / 2) << "a red pane";
        desc.transmission = 0.0F;
        EXPECT_LT(brightness(draw({wall(), pane(desc)})), 3) << "a solid one";
    }
}

// Whoever draws may leave the frame's size out (the golden tests do): glass still shows what's behind it, not the
// corner.
TEST_F(GlassTest, NeedsNoViewportSize)
{
    m_withViewport = false;
    const InstanceDesc right = wall(-0.5F); // the left edge of the picture stays empty
    const int bare = brightness(draw({right}));
    ASSERT_GT(bare, 100);
    EXPECT_GT(brightness(draw({right, pane(clearGlass())})), bare - 24);
}

// Alpha counts only where the material asks for blending: half there, the pane tints half as much.
TEST_F(GlassTest, BlendsByAlpha)
{
    MaterialDesc desc = clearGlass();
    desc.baseColorFactor = {1.0F, 0.0F, 0.0F, 0.5F};
    const std::array<std::uint8_t, 4> whole = draw({wall(), pane(desc)});
    EXPECT_LT(whole[1], 3) << "alpha means nothing";
    desc.blend = true;
    const std::array<std::uint8_t, 4> half = draw({wall(), pane(desc)});
    EXPECT_GT(half[1], 40) << "half of the wall's green";
    EXPECT_LT(half[1], half[0] - 20);
}

// #335, T4: rough glass blurs what's behind it.
TEST_F(GlassTest, FrostedGlassBlurs)
{
    // The wall's edge goes down the middle: how many pixels of the middle row are neither dark nor bright?
    const auto softness = [&](const MaterialDesc& desc)
    {
        (void)draw({wall(0.0F), pane(desc)});
        const int bright = brightness(pixelAt(c_size - 1, c_size / 2));
        int soft = 0;
        for (std::uint32_t x = 0; x < c_size; ++x)
        {
            const int value = brightness(pixelAt(x, c_size / 2));
            soft += value > bright / 8 && value < bright * 7 / 8 ? 1 : 0;
        }
        return soft;
    };
    MaterialDesc desc = clearGlass();
    const int clear = softness(desc);
    desc.roughness = 0.3F;
    const int frosted = softness(desc);
    desc.roughness = 0.6F;
    const int rough = softness(desc);
    EXPECT_LE(clear, 1);
    EXPECT_GT(frosted, 2);
    EXPECT_GT(rough, frosted + 3);
}

// #335, T5: thick glass bends what's behind it by its index of refraction, and its colour deepens with its thickness.
TEST_F(GlassTest, ThickGlassBendsAndColours)
{
    // Where the wall's edge is seen through a pane at an angle.
    const auto edge = [&](const MaterialDesc& desc)
    {
        (void)draw({wall(0.0F), pane(desc, 0.6F)});
        std::uint32_t x = 0;
        while (x < c_size && brightness(pixelAt(x, c_size / 2)) < 60)
        {
            ++x;
        }
        return static_cast<int>(x);
    };
    MaterialDesc desc = clearGlass();
    const int thin = edge(desc);
    EXPECT_NEAR(thin, static_cast<int>(c_size) / 2, 1) << "a thin sheet bends nothing";
    desc.thickness = 0.4F; // × the pane's average scale
    const int bent = edge(desc);
    EXPECT_GT(std::abs(bent - thin), 1);
    desc.ior = 2.0F;
    EXPECT_GT(std::abs(edge(desc) - thin), std::abs(bent - thin)) << "bends light more";
    desc.ior = 1.0F;
    EXPECT_NEAR(edge(desc), thin, 1) << "like air";

    desc = clearGlass();
    desc.attenuationColor = {0.2F, 1.0F, 0.2F, 1.0F};
    desc.attenuationDistance = 1.0F;
    const std::array<std::uint8_t, 4> none = draw({wall(), pane(desc)});
    EXPECT_NEAR(none[0], none[1], 1) << "no thickness, no inside to colour";
    desc.thickness = 0.1F;
    const std::array<std::uint8_t, 4> some = draw({wall(), pane(desc)});
    desc.thickness = 0.3F;
    const std::array<std::uint8_t, 4> more = draw({wall(), pane(desc)});
    EXPECT_LT(some[0], none[0] - 15);
    EXPECT_LT(more[0], some[0] - 15);
    EXPECT_NEAR(more[1], none[1], 3) << "green passes";
}

// #335, T8: something before the glass isn't drawn into it a second time.
TEST_F(GlassTest, DoesNotBendInWhatIsInFront)
{
    Math::Transform before = at({0.0F, 0.0F, 1.5F});
    before.scale = {0.15F, 0.4F, 1.0F};
    const InstanceDesc post = instanceOf(before, m_quad, m_red);
    const auto redPixels = [&]
    {
        int count = 0;
        for (std::uint32_t y = 0; y < c_size; ++y)
        {
            for (std::uint32_t x = 0; x < c_size; ++x)
            {
                const std::array<std::uint8_t, 4> pixel = pixelAt(x, y);
                count += pixel[0] > pixel[1] + 40 ? 1 : 0;
            }
        }
        return count;
    };
    (void)draw({wall(), post});
    const int alone = redPixels();
    ASSERT_GT(alone, 50);
    MaterialDesc desc = clearGlass();
    desc.thickness = 0.4F;
    (void)draw({wall(), pane(desc, 0.6F), post});
    EXPECT_EQ(redPixels(), alone);
}

// #335, T7: only a frame that shows glass copies the picture for it.
TEST_F(GlassTest, PlainScenesKeepNoPicture)
{
    (void)draw({wall()});
    EXPECT_EQ(passes("Picture behind glass"), 0);
    EXPECT_EQ(passes("Blended"), 0);
    InstanceDesc behind = pane(clearGlass());
    behind.world = Math::toMat4(at({0.0F, 0.0F, -5.0F}));
    (void)draw({wall(), behind});
    EXPECT_EQ(passes("Picture behind glass"), 0) << "behind the camera";
    (void)draw({wall(), pane(clearGlass())});
    EXPECT_EQ(passes("Picture behind glass"), 1);
    EXPECT_EQ(passes("Blended behind glass"), 0);
    (void)draw({wall(), pane(clearGlass()), pane(clearGlass())});
    EXPECT_EQ(passes("Picture behind glass"), 1) << "one for all";
}

// Smoke behind the glass is in the picture; smoke before it is drawn over it.
TEST_F(GlassTest, BlendedSurfacesOnBothSides)
{
    const Result<std::uint32_t> smoke = m_scene->addMaterial({.baseColorFactor = {0.0F, 0.0F, 0.0F, 0.5F},
                                                              .metallic = 0.0F,
                                                              .emissiveFactor = {0.0F, 0.6F, 0.0F, 1.0F},
                                                              .blend = true});
    ASSERT_TRUE(smoke);
    const auto smokeAt = [&](float z)
    {
        Math::Transform transform = at({0.0F, 0.0F, z});
        transform.scale = {6.0F, 6.0F, 1.0F};
        return instanceOf(transform, m_quad, *smoke);
    };
    const std::array<std::uint8_t, 4> clear = draw({wall(), pane(clearGlass())});
    const std::array<std::uint8_t, 4> behind = draw({wall(), pane(clearGlass()), smokeAt(4.5F)});
    EXPECT_EQ(passes("Blended behind glass"), 1);
    const std::array<std::uint8_t, 4> before = draw({wall(), pane(clearGlass()), smokeAt(2.0F)});
    EXPECT_EQ(passes("Blended behind glass"), 0);
    for (const std::array<std::uint8_t, 4>& seen : {behind, before})
    {
        EXPECT_LT(seen[0], clear[0] - 20) << "half hidden";
        EXPECT_GT(seen[1], seen[0] + 20) << "and green";
    }
}

// Temporal anti-aliasing follows glass by its own motion, not by that of what's behind it.
TEST_F(GlassTest, WritesItsMotion)
{
    m_scene->setDeferred(true);
    (void)draw({wall(), pane(clearGlass())});
    (void)draw({wall(), pane(clearGlass())});
    const Math::Vec2 still = motionAtCentre(Rhi::ResourceState::ColorTarget);
    EXPECT_NEAR(still.x, 0.0F, 1e-3F);
    // Moved in place, so its last transform is known.
    InstanceDesc moved = pane(clearGlass());
    Math::Transform transform = at({0.3F, 0.0F, 3.0F});
    transform.scale = {6.0F, 6.0F, 1.0F};
    moved.world = Math::toMat4(transform);
    m_scene->updateInstance(1, moved);
    Math::Frustum frustum{};
    (void)runFrame(frustum);
    const Math::Vec2 after = motionAtCentre(Rhi::ResourceState::ColorTarget);
    // 0.3 m to the right at 3 m: what the projection makes of it.
    const float expected = 0.1F / std::tan(Math::CameraLens{}.verticalFov * 0.5F);
    EXPECT_NEAR(after.x, expected, 0.005F);
    EXPECT_NEAR(after.y, 0.0F, 1e-3F);
}

// #335, T6: glass looks the same however the rest is drawn, mirrored or double-sided too.
TEST_F(GlassTest, MatchesOnEveryPath)
{
    const Result<std::uint32_t> sphere = m_scene->addMesh(makeSphere(24, 48));
    MaterialDesc desc = clearGlass();
    desc.baseColorFactor = {0.6F, 0.9F, 0.7F, 1.0F};
    desc.roughness = 0.2F;
    desc.thickness = 0.6F;
    desc.attenuationColor = {0.5F, 0.9F, 0.6F, 1.0F};
    desc.attenuationDistance = 1.0F;
    const Result<std::uint32_t> green = m_scene->addMaterial(desc);
    desc.clearCoat = 1.0F;
    desc.doubleSided = true;
    const Result<std::uint32_t> coated = m_scene->addMaterial(desc);
    const Result<std::uint32_t> paint =
        m_scene->addMaterial({.baseColorFactor = {0.7F, 0.2F, 0.1F, 1.0F}, .metallic = 0.0F});
    ASSERT_TRUE(sphere && green && coated && paint);
    m_scene->setLighting({.sunDirection = {0.4F, 0.8F, -0.6F}});
    Math::Transform mirrored = at({1.2F, 0.3F, 4.0F});
    mirrored.scale = {-1.0F, 1.0F, 1.0F};
    m_scene->setInstances(std::vector<InstanceDesc>{
        wall(), instanceOf(at({-1.2F, 0.0F, 4.0F}), *sphere, *green), instanceOf(mirrored, *sphere, *coated),
        instanceOf(at({-0.6F, 0.4F, 5.2F}), *sphere, *paint), instanceOf(at({0.4F, -1.3F, 3.6F}), *sphere, *paint)});
    m_scene->setDeferred(false);
    m_scene->setOcclusionCulling(OcclusionCulling::Off);
    Math::Frustum frustum{};
    (void)runFrame(frustum);
    const std::vector<std::uint8_t> reference = image();
    for (const bool deferred : {false, true})
    {
        for (const bool meshlets : {false, true})
        {
            if (meshlets && !m_scene->meshletsAvailable())
            {
                continue;
            }
            for (const OcclusionCulling culling : {OcclusionCulling::Off, OcclusionCulling::On})
            {
                SCOPED_TRACE(std::format("deferred {}, meshlets {}, occlusion culling {}", deferred, meshlets,
                                         culling == OcclusionCulling::On));
                m_scene->setDeferred(deferred);
                m_scene->setMeshlets(meshlets);
                m_scene->setOcclusionCulling(culling);
                (void)runFrame(frustum);
                (void)runFrame(frustum); // the second has a depth pyramid to test against
                const std::vector<std::uint8_t> drawn = image();
                std::size_t different = 0;
                for (std::size_t i = 0; i < drawn.size(); ++i)
                {
                    different += std::abs(int{drawn[i]} - int{reference[i]}) > 8 ? 1U : 0U;
                }
                EXPECT_LT(different, drawn.size() / 200);
            }
        }
    }
}

// #331, T6: coated materials look the same however they're drawn: cut out, mirrored, double-sided and hidden behind
// others, with deferred and forward shading, on both draw paths, with and without occlusion culling.
TEST_F(GpuSceneTest, CoatedMatchesOnEveryPath)
{
    m_withDeferred = true;
    m_meshlets = true;
    makeScene(16);
    const Result<std::uint32_t> sphere = m_scene->addMesh(makeSphere(24, 48));
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    MaterialDesc desc{.baseColorFactor = {0.6F, 0.1F, 0.1F, 1.0F}, .metallic = 0.0F, .roughness = 0.6F};
    const Result<std::uint32_t> plain = m_scene->addMaterial(desc);
    desc.clearCoat = 1.0F;
    desc.clearCoatRoughness = 0.2F;
    const Result<std::uint32_t> coated = m_scene->addMaterial(desc);
    desc.sheenColor = {0.3F, 0.3F, 0.9F, 1.0F};
    desc.sheenRoughness = 0.5F;
    desc.doubleSided = true;
    const Result<std::uint32_t> twoSided = m_scene->addMaterial(desc);
    Assets::Image holes{.width = 2, .height = 1, .pixels = std::vector<std::byte>(8, std::byte{255})};
    holes.pixels[7] = std::byte{0}; // see-through on the right
    const Result<std::uint32_t> texture = m_scene->addTexture(holes, true);
    ASSERT_TRUE(texture);
    desc.baseColor = {.texture = static_cast<std::int32_t>(*texture)};
    desc.alphaMask = true;
    const Result<std::uint32_t> cutOut = m_scene->addMaterial(desc);
    ASSERT_TRUE(sphere && quad && plain && coated && twoSided && cutOut);

    Math::Transform turned = at({-1.3F, 0.4F, 5.0F});
    turned.rotation = Math::fromAxisAngle(Math::Vec3{0.3F, 1.0F, 0.0F}, 0.8F);
    Math::Transform mirrored = at({1.3F, -0.4F, 5.0F});
    mirrored.scale = {-1.0F, 1.0F, 1.0F};
    Math::Transform behind = at({0.0F, 1.6F, 6.0F});
    behind.rotation = Math::fromAxisAngle(Math::c_up, Math::c_pi);
    m_scene->setInstances(std::vector<InstanceDesc>{
        instanceOf(turned, *sphere, *coated), instanceOf(mirrored, *sphere, *coated),
        instanceOf(behind, *quad, *twoSided), instanceOf(at({0.0F, -1.6F, 4.5F}), *quad, *cutOut),
        instanceOf(at({0.0F, 0.0F, 9.0F}), *sphere, *coated), instanceOf(at({0.4F, 0.2F, 6.5F}), *sphere, *plain),
        instanceOf(at({-1.3F, 0.4F, 12.0F}), *sphere, *coated)}); // hidden behind the first
    m_scene->setLights(scatteredLights(40));

    m_scene->setDeferred(false);
    m_scene->setMeshlets(false);
    m_scene->setOcclusionCulling(OcclusionCulling::Off);
    Math::Frustum frustum{};
    EXPECT_EQ(runFrame(frustum), 7U);
    const std::vector<std::uint8_t> reference = image();
    for (const bool deferred : {false, true})
    {
        for (const bool meshlets : {false, true})
        {
            if (meshlets && !m_scene->meshletsAvailable())
            {
                continue;
            }
            for (const OcclusionCulling culling : {OcclusionCulling::Off, OcclusionCulling::On})
            {
                SCOPED_TRACE(std::format("deferred {}, meshlets {}, occlusion culling {}", deferred, meshlets,
                                         culling == OcclusionCulling::On));
                m_scene->setDeferred(deferred);
                m_scene->setMeshlets(meshlets);
                m_scene->setOcclusionCulling(culling);
                (void)occlusionAfter(frustum);
                // The G-buffer rounds the plain surfaces' colours and normals a little; nothing may differ by much.
                EXPECT_LE(differentPixels(reference, image(), 3), std::size_t{4});
                EXPECT_EQ(differentPixels(reference, image(), 24), 0U);
            }
        }
    }
}

// #331, T7: the extra pass is there only while something that's drawn is coated.
TEST_F(GpuSceneTest, PlainScenesHaveNoCoatedPass)
{
    m_withDeferred = true;
    makeScene(4);
    m_scene->setDeferred(true);
    const auto hasPass = [this]
    {
        return std::ranges::any_of(m_lastPasses, [](const auto& pass) { return pass.first == "Coated"; });
    };
    MaterialDesc desc{.metallic = 0.0F};
    const Result<std::uint32_t> material = m_scene->addMaterial(desc);
    ASSERT_TRUE(material);
    m_scene->setInstances(std::vector<InstanceDesc>{instanceAt({0.0F, 0.0F, 4.0F}, *material)});
    Math::Frustum frustum{};
    EXPECT_EQ(runFrame(frustum), 1U);
    ASSERT_TRUE(m_scene->drewDeferred());
    EXPECT_FALSE(hasPass());

    desc.clearCoat = 0.5F;
    ASSERT_TRUE(m_scene->setMaterial(*material, desc));
    EXPECT_EQ(runFrame(frustum), 1U);
    EXPECT_TRUE(hasPass());
    EXPECT_EQ(m_lastCounts[MEOW2_DRAW_LIST_COATED + MEOW2_DRAW_LIST_BACK], 1U) << "in a list of its own";

    m_scene->setDeferred(false);
    EXPECT_EQ(runFrame(frustum), 1U);
    EXPECT_FALSE(hasPass()) << "forward shading does it where it's drawn";
    m_scene->setDeferred(true);

    desc.clearCoat = 0.0F;
    ASSERT_TRUE(m_scene->setMaterial(*material, desc));
    EXPECT_EQ(runFrame(frustum), 1U);
    EXPECT_FALSE(hasPass());
}

// #300: a point light lights what's near and not what's past its range; a spot lights inside its cone only.
TEST_F(GpuSceneTest, LocalLightFalloffAndCone)
{
    m_withDeferred = true;
    makeScene(1);
    m_cameraRotation = c_lookingDown;
    m_scene->setLighting({.sunIntensity = 0.0F, .skyColor = {}, .groundColor = {}});
    m_scene->setInstances(std::vector<InstanceDesc>{placed({0.0F, -1.5F, 6.0F}, {12.0F, 0.1F, 12.0F})});
    const auto brightness = [this](const Math::Vec3& world)
    {
        const auto at = pixelOf(world);
        const auto pixel = pixelAt(at[0], at[1]);
        return pixel[0] + pixel[1] + pixel[2];
    };
    for (const bool deferred : {false, true})
    {
        m_scene->setDeferred(deferred);
        Math::Frustum frustum;
        m_scene->setLights(
            std::vector<LightDesc>{{.position = {0.0F, c_groundTop + 1.0F, 6.0F}, .intensity = 4.0F, .range = 2.0F}});
        static_cast<void>(runFrame(frustum));
        const int under = brightness({0.0F, c_groundTop, 6.0F});
        const int off = brightness({1.0F, c_groundTop, 6.0F});
        EXPECT_GT(under, off) << "brightest right under it";
        EXPECT_GT(off, 0);
        EXPECT_EQ(brightness({2.2F, c_groundTop, 6.0F}), 0) << "past its range";

        // The same place, shining straight down in a 20° cone: 0.36 m across at the ground.
        m_scene->setLights(std::vector<LightDesc>{{.spot = true,
                                                   .position = {0.0F, c_groundTop + 1.0F, 6.0F},
                                                   .direction = {0.0F, -1.0F, 0.0F},
                                                   .intensity = 4.0F,
                                                   .range = 2.0F,
                                                   .innerAngle = 0.3F,
                                                   .outerAngle = 0.35F}});
        static_cast<void>(runFrame(frustum));
        EXPECT_NEAR(brightness({0.0F, c_groundTop, 6.0F}), under, 3) << "as bright as the point light in its middle";
        EXPECT_EQ(brightness({0.6F, c_groundTop, 6.0F}), 0) << "outside the cone";
    }
}

TEST_F(GpuSceneTest, StaticShadowsAreCached)
{
    m_withShadows = true;
    makeScene(3);
    m_cameraRotation = c_lookingDown;
    m_scene->setLighting({.sunDirection = {0.0F, 1.0F, 0.15F}});
    m_scene->setShadows({.cascades = {.count = 4, .resolution = 512}});
    const InstanceDesc ground = placed({0.0F, -1.5F, 6.0F}, {8.0F, 0.1F, 8.0F});
    const InstanceDesc box = placed({-1.5F, 0.0F, 6.0F}, {1.0F, 1.0F, 1.0F});
    std::vector<InstanceDesc> instances{ground, box, placed({1.5F, 0.0F, 5.0F}, {1.0F, 1.0F, 1.0F}, true)};
    m_scene->setInstances(instances);
    Math::Frustum frustum;
    const auto darkness = [&](const Math::Vec3& world)
    {
        const auto at = pixelOf(world);
        const auto pixel = pixelAt(at[0], at[1]);
        return pixel[0] + pixel[1] + pixel[2];
    };

    static_cast<void>(runFrame(frustum));
    const std::uint32_t first = m_scene->staticShadowRedraws();
    EXPECT_EQ(first, 4U) << "every cascade's static casters drawn once";
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(m_scene->staticShadowRedraws(), first) << "nothing changed: the cache is used";
    const int underMoverBefore = darkness({1.5F, c_groundTop, 4.6F});
    const int whereItGoes = darkness({1.5F, c_groundTop, 7.6F});
    EXPECT_LT(underMoverBefore * 10, whereItGoes * 7) << "the movable box shadows the ground under it";

    // The movable box moves: its shadow moves with it, and no static map is drawn again.
    instances[2] = placed({1.5F, 0.0F, 8.0F}, {1.0F, 1.0F, 1.0F}, true);
    m_scene->setInstances(instances);
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(m_scene->staticShadowRedraws(), first) << "a movable caster never invalidates the cache";
    EXPECT_LT(darkness({1.5F, c_groundTop, 7.6F}) * 10, darkness({1.5F, c_groundTop, 4.6F}) * 7)
        << "the shadow followed the box";

    // The sun turns: every cascade's cache is drawn again.
    m_scene->setLighting({.sunDirection = {0.1F, 1.0F, 0.2F}});
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(m_scene->staticShadowRedraws(), first + 4U);

    // A static caster moves: every cache again.
    instances[1] = placed({-1.5F, 0.0F, 6.5F}, {1.0F, 1.0F, 1.0F});
    m_scene->setInstances(instances);
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(m_scene->staticShadowRedraws(), first + 8U);
}

namespace
{
/// @brief A spot straight above the ground 6 m ahead, shining down through a 45° half angle.
LightDesc spotAbove(float height, float size)
{
    return {.spot = true,
            .position = {0.0F, c_groundTop + height, 6.0F},
            .direction = {0.0F, -1.0F, 0.0F},
            .intensity = 12.0F,
            .range = 8.0F,
            .innerAngle = 0.75F,
            .outerAngle = 0.785F,
            .castShadows = true,
            .size = size,
            .key = 1};
}

/// @brief The pixel a world point lands on, for a camera at the origin turned by `rotation`.
std::array<std::uint32_t, 2> pixelFrom(const Math::Quat& rotation, const Math::Vec3& world, std::uint32_t size = c_size)
{
    using namespace DirectX;
    Math::Transform camera;
    camera.rotation = rotation;
    const Math::CameraMatrices matrices = Math::cameraMatrices(camera, Math::CameraLens{}, 1.0F);
    const XMVECTOR clip =
        XMVector4Transform(XMVectorSetW(Math::load(world), 1.0F), Math::load(matrices.viewProjection));
    return {static_cast<std::uint32_t>((XMVectorGetX(clip) / XMVectorGetW(clip) * 0.5F + 0.5F) * size),
            static_cast<std::uint32_t>((0.5F - XMVectorGetY(clip) / XMVectorGetW(clip) * 0.5F) * size)};
}
} // namespace

// The sun dazzles: a glow that fades with the angle from it, orange when it's low, gone when it has set.
TEST_F(GpuSceneTest, SunGlowsInTheSky)
{
    m_size = 256;
    makeScene(1);
    makeSky();
    Math::Frustum frustum{};
    // Red, green and blue of the sky this many degrees to the side of straight ahead, at this elevation.
    const auto skyAt = [this](float side, float elevation)
    {
        const float yaw = Math::toRadians(side);
        const float pitch = Math::toRadians(elevation);
        const Math::Vec3 point{1000.0F * std::sin(yaw) * std::cos(pitch), 1000.0F * std::sin(pitch),
                               1000.0F * std::cos(yaw) * std::cos(pitch)};
        const auto at = pixelFrom(m_cameraRotation, point, m_size);
        return pixelAt(at[0], at[1]);
    };
    const auto sumOf = [](const std::array<std::uint8_t, 4>& pixel)
    {
        return pixel[0] + pixel[1] + pixel[2];
    };

    m_sun = {0.0F, std::sin(Math::toRadians(15.0F)), std::cos(Math::toRadians(15.0F))};
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(sumOf(skyAt(0.0F, 15.0F)), 3 * 255) << "the disc";
    EXPECT_GT(sumOf(skyAt(2.0F, 15.0F)), sumOf(skyAt(5.0F, 15.0F)) + 30);
    EXPECT_GT(sumOf(skyAt(5.0F, 15.0F)), sumOf(skyAt(20.0F, 15.0F)));

    m_sun = {0.0F, std::sin(Math::toRadians(2.0F)), std::cos(Math::toRadians(2.0F))};
    static_cast<void>(runFrame(frustum));
    const auto low = skyAt(2.0F, 2.0F);
    EXPECT_GT(low[0], low[2] + 20) << "orange near the horizon";

    m_sun = {0.0F, std::sin(Math::toRadians(-3.0F)), std::cos(Math::toRadians(-3.0F))};
    static_cast<void>(runFrame(frustum));
    EXPECT_LT(sumOf(skyAt(0.0F, 2.0F)), sumOf(low) / 2) << "no glare from a sun that has set";
}

namespace
{
/// @brief What a picture of the sky holds.
struct SkyCount
{
    int stars = 0;      ///< Pixels clearly brighter than their surroundings.
    double light = 0.0; ///< Average of a pixel's red + green + blue.
    int red = 0;        ///< Pixels far redder than they are green or blue.
};
} // namespace

// #351: on a planet the stars come out at night above the horizon only; in space they're all round.
TEST_F(GpuSceneTest, StarsOnAPlanetAndInSpace)
{
    m_size = 512; // stars are small: a coarser picture spreads them thin
    makeScene(1);
    makeSky();
    m_scene->setLighting({.exposure = 4.0F});
    Math::Frustum frustum{};
    const auto look = [&](float pitchDegrees, const Scene::Environment& environment)
    {
        m_cameraRotation = Math::fromAxisAngle({1.0F, 0.0F, 0.0F}, Math::toRadians(-pitchDegrees));
        m_skySettings = skySettings(environment, 0.05F, 0.0F, 0.0F);
        static_cast<void>(runFrame(frustum));
        const auto sum = [this](std::uint32_t x, std::uint32_t y)
        {
            const auto rgb = pixelAt(x, y);
            return rgb[0] + rgb[1] + rgb[2];
        };
        SkyCount count;
        for (std::uint32_t y = 4; y < m_size - 4; ++y)
        {
            for (std::uint32_t x = 4; x < m_size - 4; ++x)
            {
                const int here = sum(x, y);
                count.light += static_cast<double>(here);
                const auto pixel = pixelAt(x, y);
                count.red += pixel[0] > pixel[1] + 60 && pixel[0] > pixel[2] + 60 ? 1 : 0;
                const int around = std::max({sum(x - 4, y), sum(x + 4, y), sum(x, y - 4), sum(x, y + 4)});
                count.stars += here > around + 24 ? 1 : 0;
            }
        }
        count.light /= static_cast<double>(m_size - 8) * static_cast<double>(m_size - 8);
        return count;
    };
    Scene::Environment sky{.sunElevation = 50.0F, .sunAzimuth = 180.0F, .stars = 1.0F};
    EXPECT_EQ(look(45.0F, sky).stars, 0) << "none by day";
    sky.sunElevation = -30.0F;
    const SkyCount up = look(45.0F, sky);
    EXPECT_GT(up.stars, 50) << "at night";
    EXPECT_EQ(look(-60.0F, sky).stars, 0) << "never in front of the ground";
    // The same picture twice: nothing is left to chance. Another seed: other stars.
    EXPECT_EQ(look(45.0F, sky).light, up.light);
    sky.skySeed = 3;
    const SkyCount seeded = look(45.0F, sky);
    EXPECT_GT(seeded.stars, 50);
    EXPECT_NE(seeded.light, up.light);
    sky.skySeed = 0;
    // Turning by parts of a pixel (0.12 degrees here) must not make stars blink.
    for (const float step : {0.03F, 0.06F, 0.09F})
    {
        EXPECT_NEAR(look(45.0F + step, sky).light, up.light, up.light * 0.05) << step << " degrees";
    }
    // Stars take the scene's colours.
    sky.starColor = sky.starColor2 = sky.starColor3 = {1.0F, 0.0F, 0.0F, 1.0F};
    EXPECT_GT(look(45.0F, sky).red, up.red + 30);
    sky.starColor = sky.starColor2 = sky.starColor3 = {1.0F, 1.0F, 1.0F, 1.0F};

    sky.sky = Scene::SkyKind::Space;
    sky.sunElevation = 0.0F; // behind the camera
    for (const float pitch : {80.0F, 0.0F, -45.0F, -80.0F})
    {
        EXPECT_GT(look(pitch, sky).stars, 50) << "in space, looking " << pitch << " degrees up";
    }
    const SkyCount black = look(-45.0F, sky);
    sky.nebula = 1.0F;
    EXPECT_GT(look(-45.0F, sky).light, black.light + 1.0) << "nebulas glow below too";
    sky.stars = 0.0F;
    sky.nebula = 0.0F;
    EXPECT_NEAR(look(-45.0F, sky).light, 0.0, 0.01) << "space without anything in it is black: no ground, no air";
}

// #383: stars must not line up. Made cell by cell, they once all kept to the middle of their cells, which showed as a
// grid on the sides of a box. Folding their places at every spacing finds any such grid: random places cancel out.
TEST_F(GpuSceneTest, StarsFollowNoGrid)
{
    m_size = 1024;
    makeScene(1);
    makeSky();
    m_scene->setLighting({.exposure = 8.0F});
    Math::Frustum frustum{};
    Scene::Environment space{.sunElevation = 0.0F, .stars = 1.0F};
    space.sky = Scene::SkyKind::Space;
    m_skySettings = skySettings(space, 0.05F, 0.0F, 0.0F);
    static_cast<void>(runFrame(frustum));

    const auto sum = [this](std::uint32_t x, std::uint32_t y)
    {
        const auto rgb = pixelAt(x, y);
        return rgb[0] + rgb[1] + rgb[2];
    };
    // Each star's place as angles from the middle of the picture, which is the middle of a cube's side.
    const double halfHeight = std::tan(static_cast<double>(Math::CameraLens{}.verticalFov) * 0.5);
    std::vector<std::array<double, 2>> places;
    for (std::uint32_t y = 2; y < m_size - 2; ++y)
    {
        for (std::uint32_t x = 2; x < m_size - 2; ++x)
        {
            const int here = sum(x, y);
            if (here < 40 || here <= sum(x - 1, y) || here <= sum(x, y - 1) || here < sum(x + 1, y) ||
                here < sum(x, y + 1))
            {
                continue;
            }
            const auto angle = [&](std::uint32_t at)
            {
                return std::atan(((at + 0.5) / m_size * 2.0 - 1.0) * halfHeight);
            };
            places.push_back({angle(x), angle(y)});
        }
    }
    ASSERT_GT(places.size(), 500U);
    double strongest = 0.0;
    int spacing = 0;
    // Wider spacings find the regions with more stars than others, which are wanted.
    for (int cells = 20; cells <= 160; ++cells) // along a quarter turn
    {
        for (const std::size_t axis : {std::size_t{0}, std::size_t{1}})
        {
            double real = 0.0;
            double imaginary = 0.0;
            for (const std::array<double, 2>& place : places)
            {
                real += std::cos(place[axis] * 4.0 * cells); // a whole turn per cell
                imaginary += std::sin(place[axis] * 4.0 * cells);
            }
            const double strength = std::hypot(real, imaginary) / static_cast<double>(places.size());
            if (strength > strongest)
            {
                strongest = strength;
                spacing = cells;
            }
        }
    }
    EXPECT_LT(strongest, 0.1) << places.size() << " stars line up at " << spacing << " to a quarter turn";
}

// #351: the moon is drawn with its phase, hides the stars behind it, and lights the sky and the scene.
TEST_F(GpuSceneTest, TheMoonLightsTheScene)
{
    m_size = 256;
    makeScene(2);
    makeSky();
    Math::Frustum frustum{};
    Scene::Environment sky{.sunElevation = -30.0F,
                           .moon = 0.15F,
                           .moonElevation = 20.0F,
                           .moonAzimuth = 0.0F,
                           .moonPhase = 0.5F,
                           .moonSize = 6.0F};
    float exposure = 4.0F;
    const auto render = [&]
    {
        const Scene::KeyLight key = Scene::keyLight(sky);
        m_scene->setLighting({.sunDirection = key.direction,
                              .sunColor = key.color,
                              .sunIntensity = key.intensity,
                              .exposure = exposure});
        m_skySettings = skySettings(sky, 0.05F, 0.0F, 0.0F);
        static_cast<void>(runFrame(frustum));
    };
    const auto draw = [&](float side)
    {
        render();
        const float yaw = Math::toRadians(side);
        const float pitch = Math::toRadians(20.0F);
        const Math::Vec3 point{1000.0F * std::sin(yaw) * std::cos(pitch), 1000.0F * std::sin(pitch),
                               1000.0F * std::cos(yaw) * std::cos(pitch)};
        const auto at = pixelFrom(m_cameraRotation, point, m_size);
        const auto pixel = pixelAt(at[0], at[1]);
        return pixel[0] + pixel[1] + pixel[2];
    };
    EXPECT_GT(draw(0.0F), 200) << "the full moon's face";
    const int beside = draw(12.0F);
    EXPECT_GT(beside, 0) << "it lights the air";
    EXPECT_GT(draw(0.0F), beside + 100);
    sky.moonPhase = 0.25F; // a half moon: one side lit, the other dark
    EXPECT_GT(std::abs(draw(2.0F) - draw(-2.0F)), 60);

    // By day it's a pale face in a blue sky, unless the scene doesn't want one.
    sky.moonPhase = 0.5F;
    sky.sunElevation = 50.0F;
    sky.sunAzimuth = 180.0F;
    sky.sunIntensity = 3.0F;
    exposure = 1.0F;
    const int dayMoon = draw(0.0F);
    sky.moonByDay = 0.0F;
    const int daySky = draw(0.0F);
    EXPECT_GT(daySky, 30) << "a day sky";
    EXPECT_GT(dayMoon, daySky + 20);
    sky.moonByDay = 1.0F;
    sky.sunElevation = -30.0F;
    exposure = 4.0F;

    // Ground below the camera, seen by the moon's light and without it.
    sky.moonPhase = 0.5F;
    m_scene->setInstances(std::vector<InstanceDesc>{placed({0.0F, -1.5F, 6.0F}, {8.0F, 0.1F, 8.0F})});
    m_cameraRotation = c_lookingDown;
    const auto ground = [&]
    {
        render();
        const auto pixel = pixelAt(m_size / 2, m_size / 2);
        return pixel[0] + pixel[1] + pixel[2];
    };
    const int moonlit = ground();
    sky.moon = 0.0F;
    sky.sunIntensity = 0.0F;
    EXPECT_GT(moonlit, ground() + 20);
}

// #353: the scene's own sun in space has the colour and the size it's given, and lights things with that colour.
TEST_F(GpuSceneTest, TheSunInSpaceHasAColourAndASize)
{
    m_size = 256;
    makeScene(2);
    makeSky();
    Math::Frustum frustum{};
    Scene::Environment sky{.sunElevation = 0.0F,
                           .sunAzimuth = 0.0F, // ahead
                           .sunColor = {1.0F, 0.12F, 0.04F, 1.0F},
                           .sunSize = 20.0F,
                           .sky = Scene::SkyKind::Space,
                           .stars = 0.0F};
    const auto pixelAhead = [&](float side)
    {
        const Scene::KeyLight key = Scene::keyLight(sky);
        m_scene->setLighting({.sunDirection = key.direction, .sunColor = key.color, .sunIntensity = key.intensity});
        m_skySettings = skySettings(sky, 0.05F, 0.0F, 0.0F);
        static_cast<void>(runFrame(frustum));
        const float yaw = Math::toRadians(side);
        const auto at = pixelFrom(m_cameraRotation, {1000.0F * std::sin(yaw), 0.0F, 1000.0F * std::cos(yaw)}, m_size);
        return pixelAt(at[0], at[1]);
    };
    const auto middle = pixelAhead(0.0F);
    EXPECT_GT(middle[0], 180);
    EXPECT_GT(middle[0], middle[2] + 60) << "red";
    const auto inside = pixelAhead(8.0F);
    EXPECT_GT(inside[0], 100) << "20 degrees across";
    const auto corona = pixelAhead(12.0F);
    EXPECT_GT(corona[0], corona[2]) << "its glow is red too";
    EXPECT_LT(corona[0], inside[0]);
    sky.sunGlow = 0.0F;
    EXPECT_EQ(pixelAhead(12.0F)[0], 0) << "without a glow, black beside it";
    sky.sunSize = 5.0F;
    EXPECT_EQ(pixelAhead(8.0F)[0], 0) << "smaller";
}

// #353: stars in the world show at their place, are hidden by what's in front of them, and light the scene together.
TEST_F(GpuSceneTest, StarsAreDrawnAndLightTheScene)
{
    m_size = 256;
    m_withViewport = true;
    makeScene(2);
    makeSky();
    Math::Frustum frustum{};
    m_scene->setLighting({.sunIntensity = 0.0F, .skyColor = {}, .groundColor = {}});
    m_skySettings = skySettings({.sunIntensity = 0.0F, .sky = Scene::SkyKind::Space, .stars = 0.0F}, 0.05F, 0.0F, 0.0F);
    const StarDesc red{.key = 1,
                       .position = {-400.0F, 0.0F, 1500.0F},
                       .color = {1.0F, 0.1F, 0.05F, 1.0F},
                       .radius = 150.0F,
                       .glow = 0.0F};
    const StarDesc blue{.key = 2,
                        .position = {400.0F, 0.0F, 1500.0F},
                        .color = {0.05F, 0.1F, 1.0F, 1.0F},
                        .radius = 150.0F,
                        .glow = 0.0F};
    const auto look = [&](const std::vector<StarDesc>& stars, const Math::Vec3& at)
    {
        m_sky->setStars(stars);
        static_cast<void>(runFrame(frustum));
        const auto pixel = pixelFrom(m_cameraRotation, at, m_size);
        return pixelAt(pixel[0], pixel[1]);
    };
    const auto left = look({red, blue}, red.position);
    EXPECT_GT(left[0], left[2] + 60);
    const auto right = look({red, blue}, blue.position);
    EXPECT_GT(right[2], right[0] + 60);
    EXPECT_EQ(look({red, blue}, {0.0F, 0.0F, 1500.0F})[0], 0) << "black between them";

    // A wall in front of the red one; lit by neither, as it shows its back.
    m_scene->setInstances(std::vector<InstanceDesc>{placed({-3.0F, 0.0F, 10.0F}, {2.0F, 2.0F, 0.1F})});
    EXPECT_LT(look({red, blue}, red.position)[0], 30);
    EXPECT_GT(look({red, blue}, blue.position)[2], 100);

    // The ground, lit from both sides: red and blue together, one of them as a lamp.
    m_scene->setInstances(std::vector<InstanceDesc>{placed({0.0F, -1.5F, 6.0F}, {8.0F, 0.1F, 8.0F})});
    m_cameraRotation = c_lookingDown;
    StarDesc high = red;
    high.position = {-1000.0F, 1000.0F, 0.0F};
    StarDesc other = blue;
    other.position = {1000.0F, 1000.0F, 0.0F};
    const auto ground = [&](const std::vector<StarDesc>& stars)
    {
        m_sky->setStars(stars);
        static_cast<void>(runFrame(frustum));
        return pixelAt(m_size / 2, m_size / 2);
    };
    const auto one = ground({high});
    const auto two = ground({other});
    const auto both = ground({high, other});
    EXPECT_GT(one[0], one[2] + 40);
    EXPECT_GT(two[2], two[0] + 20) << "the ground itself is warm";
    EXPECT_NEAR(both[0], one[0], 12);
    EXPECT_NEAR(both[2], two[2], 12);
    EXPECT_EQ(m_scene->lightsInView(), 1U) << "one of them is a lamp, the other the main light";
    EXPECT_LT(ground({})[0], 5);
}

// #353: thirteen kilometres from the origin the sky is the same picture, not torn by rounding.
TEST_F(GpuSceneTest, TheSkyIsSteadyFarFromTheOrigin)
{
    m_size = 512;
    makeScene(1);
    makeSky();
    m_scene->setLighting({.exposure = 4.0F});
    m_cameraRotation = Math::fromAxisAngle({0.36F, 0.48F, 0.8F}, 0.7F);
    m_skySettings = skySettings({.sky = Scene::SkyKind::Space, .stars = 1.0F, .nebula = 1.0F}, 0.05F, 0.0F, 0.0F);
    Math::Frustum frustum{};
    const auto picture = [&](const Math::Vec3& at)
    {
        m_cameraPosition = at;
        static_cast<void>(runFrame(frustum));
        std::vector<int> pixels;
        pixels.reserve(std::size_t{m_size} * m_size);
        for (std::uint32_t y = 0; y < m_size; ++y)
        {
            for (std::uint32_t x = 0; x < m_size; ++x)
            {
                const auto rgb = pixelAt(x, y);
                pixels.push_back(rgb[0] + rgb[1] + rgb[2]);
            }
        }
        return pixels;
    };
    const std::vector<int> here = picture({});
    const std::vector<int> there = picture({13000.0F, 1200.0F, -2000.0F});
    int other = 0;
    for (std::size_t i = 0; i < here.size(); ++i)
    {
        other += std::abs(here[i] - there[i]) > 24 ? 1 : 0;
    }
    EXPECT_GT(std::ranges::count_if(here, [](int sum) { return sum > 60; }), 500) << "there's something to see";
    EXPECT_LT(other, 100);
}

// #302: a box under a spot light shadows the ground behind it, the same in forward and deferred shading.
TEST_F(GpuSceneTest, SpotLightCastsAShadow)
{
    m_withShadows = true;
    m_withDeferred = true;
    makeScene(2);
    m_cameraRotation = c_lookingDown;
    m_scene->setLighting({.sunIntensity = 0.0F, .skyColor = {}, .groundColor = {}});
    m_scene->setInstances(std::vector<InstanceDesc>{placed({0.0F, -1.5F, 6.0F}, {8.0F, 0.1F, 8.0F}),
                                                    placed({1.0F, -0.7F, 6.0F}, {0.5F, 0.1F, 1.5F})});
    // 2.5 m above the ground: the slab's shadow reaches from x = 1.1 to 1.8.
    const auto shadowed = pixelOf({1.55F, c_groundTop, 6.0F});
    const auto lit = pixelOf({-1.55F, c_groundTop, 6.0F}); // the same, on the side with no slab
    const auto sumAt = [this](const std::array<std::uint32_t, 2>& at)
    {
        const auto pixel = pixelAt(at[0], at[1]);
        return pixel[0] + pixel[1] + pixel[2];
    };
    for (const bool deferred : {false, true})
    {
        m_scene->setDeferred(deferred);
        Math::Frustum frustum;
        m_scene->setLights(std::vector<LightDesc>{spotAbove(2.5F, 0.02F)});
        static_cast<void>(runFrame(frustum));
        EXPECT_EQ(m_scene->drewDeferred(), deferred);
        EXPECT_GT(sumAt(lit), 60);
        EXPECT_LT(sumAt(shadowed), 5) << (deferred ? "deferred" : "forward");
        EXPECT_EQ(m_scene->lightShadowStats().lights, 1U);
        EXPECT_EQ(m_scene->lightShadowStats().maps, 1U);

        // The same light without shadows lights both sides alike.
        LightDesc open = spotAbove(2.5F, 0.02F);
        open.castShadows = false;
        m_scene->setLights(std::vector<LightDesc>{open});
        static_cast<void>(runFrame(frustum));
        EXPECT_NEAR(sumAt(shadowed), sumAt(lit), 12);
        EXPECT_EQ(m_scene->lightShadowStats().lights, 0U);
    }
}

// #302: a point light has a map for every direction: a small box on each side of it shadows the wall behind.
TEST_F(GpuSceneTest, PointLightShadowsEveryDirection)
{
    m_withShadows = true;
    makeScene(2);
    m_scene->setLighting({.sunIntensity = 0.0F, .skyColor = {}, .groundColor = {}});
    const std::array<Math::Vec3, 6> directions{{{1.0F, 0.0F, 0.0F},
                                                {-1.0F, 0.0F, 0.0F},
                                                {0.0F, 1.0F, 0.0F},
                                                {0.0F, -1.0F, 0.0F},
                                                {0.0F, 0.0F, 1.0F},
                                                {0.0F, 0.0F, -1.0F}}};
    for (const Math::Vec3& out : directions)
    {
        SCOPED_TRACE(std::format("direction {} {} {}", out.x, out.y, out.z));
        // The camera looks down +Z at the light, or down -Z to see the wall on that side of it.
        const float ahead = out.z < 0.0F ? -1.0F : 1.0F;
        m_cameraRotation = ahead < 0.0F ? Math::fromAxisAngle(Math::Vec3{0.0F, 1.0F, 0.0F}, Math::c_pi) : Math::Quat{};
        const Math::Vec3 light{0.0F, 0.0F, 4.0F * ahead};
        const auto along = [&](float distance, const Math::Vec3& side)
        {
            return Math::Vec3{light.x + out.x * distance + side.x, light.y + out.y * distance + side.y,
                              light.z + out.z * distance + side.z};
        };
        const bool wallAhead = out.z != 0.0F;
        const Math::Vec3 wall{out.x != 0.0F ? 0.1F : 6.0F, out.y != 0.0F ? 0.1F : 6.0F, wallAhead ? 0.1F : 6.0F};
        m_scene->setInstances(
            std::vector<InstanceDesc>{placed(along(1.55F, {}), wall), placed(along(0.75F, {}), {0.3F, 0.3F, 0.3F})});
        m_scene->setLights(std::vector<LightDesc>{
            {.position = light, .intensity = 6.0F, .range = 5.0F, .castShadows = true, .size = 0.02F, .key = 1}});
        Math::Frustum frustum;
        static_cast<void>(runFrame(frustum));
        const auto sumAt = [&](const Math::Vec3& world)
        {
            const auto at = pixelFrom(m_cameraRotation, world);
            const auto pixel = pixelAt(at[0], at[1]);
            return pixel[0] + pixel[1] + pixel[2];
        };
        // The box's shadow is 0.75 m across on the wall. Straight ahead the box hides its middle, so look beside it.
        const Math::Vec3 inShadow = wallAhead ? Math::Vec3{0.28F, 0.0F, 0.0F} : Math::Vec3{};
        const Math::Vec3 beside = wallAhead ? Math::Vec3{0.8F, 0.0F, 0.0F} : Math::Vec3{0.0F, 0.0F, 0.8F * ahead};
        EXPECT_LT(sumAt(along(1.5F, inShadow)), 8);
        EXPECT_GT(sumAt(along(1.5F, beside)), 60);
        EXPECT_EQ(m_scene->lightShadowStats().maps, 6U);
    }
}

// #302: a light's maps are drawn again only when it, or a caster they see, changes.
TEST_F(GpuSceneTest, LocalShadowsAreCached)
{
    m_withShadows = true;
    makeScene(3);
    m_cameraRotation = c_lookingDown;
    m_scene->setLighting({.sunIntensity = 0.0F, .skyColor = {}, .groundColor = {}});
    const InstanceDesc ground = placed({0.0F, -1.5F, 6.0F}, {8.0F, 0.1F, 8.0F});
    std::vector<InstanceDesc> instances{ground, placed({-1.0F, -0.7F, 6.0F}, {0.4F, 0.1F, 1.0F}),
                                        placed({1.0F, -0.7F, 6.0F}, {0.4F, 0.1F, 1.0F}, true)};
    m_scene->setInstances(instances);
    LightDesc light = spotAbove(2.5F, 0.02F);
    m_scene->setLights(std::vector<LightDesc>{light});
    Math::Frustum frustum;
    const auto drawn = [&]
    {
        static_cast<void>(runFrame(frustum));
        const LightShadowStats stats = m_scene->lightShadowStats();
        return std::pair{stats.staticDrawn, stats.mapsDrawn};
    };
    using Drawn = std::pair<std::uint32_t, std::uint32_t>;
    EXPECT_EQ(drawn(), (Drawn{1U, 1U})) << "drawn once";
    EXPECT_EQ(drawn(), (Drawn{0U, 0U})) << "nothing changed";

    light.color = {1.0F, 0.2F, 0.2F, 1.0F};
    light.intensity = 20.0F;
    m_scene->setLights(std::vector<LightDesc>{light});
    EXPECT_EQ(drawn(), (Drawn{0U, 0U})) << "its colour isn't in its map";

    instances[2] = placed({1.0F, -0.7F, 6.5F}, {0.4F, 0.1F, 1.0F}, true);
    m_scene->setInstances(instances);
    EXPECT_EQ(drawn(), (Drawn{0U, 1U})) << "a movable caster: the static ones come from the cache";
    EXPECT_EQ(drawn(), (Drawn{0U, 0U}));

    instances[2] = placed({30.0F, 0.0F, 6.0F}, {0.4F, 0.1F, 1.0F}, true); // out of the cone
    m_scene->setInstances(instances);
    EXPECT_EQ(drawn(), (Drawn{0U, 1U})) << "its shadow goes";
    instances[2] = placed({31.0F, 0.0F, 6.0F}, {0.4F, 0.1F, 1.0F}, true);
    m_scene->setInstances(instances);
    EXPECT_EQ(drawn(), (Drawn{0U, 0U})) << "moving where the light doesn't reach costs nothing";

    instances[1] = placed({-1.0F, -0.7F, 6.5F}, {0.4F, 0.1F, 1.0F});
    m_scene->setInstances(instances);
    EXPECT_EQ(drawn(), (Drawn{1U, 1U})) << "a static caster moved";
    light.position.x += 0.1F;
    m_scene->setLights(std::vector<LightDesc>{light});
    EXPECT_EQ(drawn(), (Drawn{1U, 1U})) << "the light moved";
}

// #302: a shadow's edge gets wider the farther what casts it is from the ground, for a lamp with a size and for a sun
// with one; with no size it stays sharp.
TEST_F(GpuSceneTest, PenumbraWidensWithDistance)
{
    m_withShadows = true;
    makeScene(2);
    m_cameraRotation = c_lookingDown;
    m_scene->setShadows({.cascades = {.count = 4, .resolution = 1024}});
    // A slab with its edge at x = 0, this high above the ground; how many pixels of the ground's row at z = 6 are
    // neither lit nor dark.
    const auto edgeWidth = [&](float height)
    {
        m_scene->setInstances(
            std::vector<InstanceDesc>{placed({0.0F, -1.5F, 6.0F}, {12.0F, 0.1F, 12.0F}),
                                      placed({-2.0F, c_groundTop + height, 6.0F}, {4.0F, 0.02F, 4.0F})});
        Math::Frustum frustum;
        static_cast<void>(runFrame(frustum));
        const std::uint32_t row = pixelOf({0.0F, c_groundTop, 6.0F})[1];
        const std::uint32_t from = pixelOf({-1.2F, c_groundTop, 6.0F})[0];
        const std::uint32_t to = pixelOf({1.2F, c_groundTop, 6.0F})[0];
        const int lit = pixelAt(to, row)[1];
        EXPECT_GT(lit, 40);
        std::uint32_t between = 0;
        for (std::uint32_t x = from; x <= to; ++x)
        {
            const int value = pixelAt(x, row)[1];
            between += value > lit / 5 && value < lit * 7 / 10 ? 1U : 0U;
        }
        return between;
    };
    m_scene->setLighting({.sunIntensity = 0.0F, .skyColor = {}, .groundColor = {}});
    const auto lamp = [&](float size)
    {
        LightDesc light = spotAbove(3.0F, size);
        light.intensity = 40.0F;
        m_scene->setLights(std::vector<LightDesc>{light});
    };
    lamp(0.5F);
    const std::uint32_t lampNear = edgeWidth(0.2F);
    const std::uint32_t lampFar = edgeWidth(1.3F);
    EXPECT_GE(lampFar, lampNear + 2U) << "lamp: " << lampNear << " pixels close up, " << lampFar << " far";
    lamp(0.0F);
    EXPECT_LE(edgeWidth(1.3F), 2U) << "a lamp with no size: a sharp edge";

    m_scene->setLights({});
    const auto sun = [&](float angle)
    {
        m_scene->setLighting(
            {.sunDirection = {0.0F, 1.0F, 0.0F}, .skyColor = {}, .groundColor = {}, .sunAngle = angle});
    };
    sun(0.5F);
    const std::uint32_t sunNear = edgeWidth(0.2F);
    const std::uint32_t sunFar = edgeWidth(1.3F);
    EXPECT_GE(sunFar, sunNear + 2U) << "sun: " << sunNear << " pixels close up, " << sunFar << " far";
    sun(0.0F);
    EXPECT_LE(edgeWidth(1.3F), 2U) << "the sun with no size: a sharp edge";
}

TEST_F(GpuSceneTest, ShadowGraphKeepsItsShape)
{
    m_withShadows = true;
    makeScene(2);
    m_cameraRotation = c_lookingDown;
    m_scene->setLighting({.sunDirection = {0.0F, 1.0F, 0.15F}});
    m_scene->setShadows({.cascades = {.count = 2, .resolution = 256}});
    m_scene->setInstances(
        std::vector{placed({0.0F, -1.5F, 6.0F}, {8.0F, 0.1F, 8.0F}), placed({0.0F, 0.0F, 6.0F}, {1.0F, 1.0F, 1.0F})});
    Math::Frustum frustum;

    // The first frame draws the static cache; the second uses it. The graph has the same passes both times (so the
    // Renderer's graph view doesn't jump), the second with the static ones kept but skipped.
    static_cast<void>(runFrame(frustum));
    const auto drawn = m_lastPasses;
    static_cast<void>(runFrame(frustum));
    const auto cached = m_lastPasses;
    ASSERT_EQ(drawn.size(), cached.size());
    std::uint32_t staticPasses = 0;
    for (std::size_t i = 0; i < drawn.size(); ++i)
    {
        EXPECT_EQ(drawn[i].first, cached[i].first);
        EXPECT_FALSE(drawn[i].second) << drawn[i].first << " runs on the first frame";
        const bool isStatic = drawn[i].first.find("Static shadow") != std::string::npos;
        staticPasses += isStatic ? 1U : 0U;
        // The instance upload is skipped too: nothing moved between the two frames.
        const bool isUpload = drawn[i].first == "Update instances";
        EXPECT_EQ(cached[i].second, isStatic || isUpload) << cached[i].first;
    }
    EXPECT_EQ(staticPasses, 2U * 3U) << "clear, cull and draw per cascade";
}

/// @brief #304: ray-traced shadows over a ground, looked at from above. Skipped where the GPU has no ray queries.
class RayShadowTest : public GpuSceneTest
{
protected:
    /// @brief A scene with every shadow path, rays on, the sun nearly overhead.
    void makeRayScene(std::uint32_t capacity)
    {
        if (!m_render->device().adapter().rayQueries)
        {
            GTEST_SKIP() << "this GPU has no ray queries";
        }
        m_withShadows = true;
        m_withDeferred = true;
        m_withRays = true;
        m_size = 512; // the denoiser's blurs reach a few pixels, which must be short next to the shadows
        makeScene(capacity);
        if (HasFatalFailure())
        {
            return;
        }
        ASSERT_TRUE(m_scene->rayShadowsSupported());
        m_cameraRotation = c_lookingDown;
        m_scene->setLighting({.sunDirection = {0.0F, 1.0F, 0.15F}});
        m_scene->setShadows({.cascades = {.count = 4, .resolution = 1024}});
        m_scene->setDeferred(true);
        m_scene->setRayShadows(true);
    }

    /// @brief Only the lamps light the scene.
    void sunOff()
    {
        m_scene->setLighting({.sunIntensity = 0.0F, .skyColor = {}, .groundColor = {}});
    }

    /// @brief Draws frames, for the denoiser to settle.
    void runFrames(std::uint32_t count)
    {
        Math::Frustum frustum;
        for (std::uint32_t i = 0; i < count; ++i)
        {
            static_cast<void>(runFrame(frustum));
        }
    }

    /// @brief R + G + B of the pixel a world point lands on.
    [[nodiscard]] int brightnessAt(const Math::Vec3& world) const
    {
        const auto at = pixelOf(world, m_size);
        const auto pixel = pixelAt(at[0], at[1]);
        return pixel[0] + pixel[1] + pixel[2];
    }

    /// @brief The ground the shadows fall on.
    static InstanceDesc ground()
    {
        return placed({0.0F, -1.5F, 6.0F}, {8.0F, 0.1F, 8.0F});
    }
};

// The sun's shadow comes from rays, dark where the box blocks it, and what the shadow maps draw agrees.
TEST_F(RayShadowTest, SunShadowFallsUnderTheBox)
{
    makeRayScene(2);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    m_scene->setInstances(std::vector{ground(), placed({0.0F, 0.0F, 6.0F}, {1.0F, 1.0F, 1.0F})});
    runFrames(8);
    EXPECT_EQ(m_scene->rayShadowLights(), 1U);
    const int shadowed = brightnessAt({0.0F, c_groundTop, 5.6F});
    const int lit = brightnessAt({2.5F, c_groundTop, 5.6F});
    EXPECT_LT(shadowed * 10, lit * 7);

    m_scene->setRayShadows(false);
    runFrames(1);
    EXPECT_EQ(m_scene->rayShadowLights(), 0U);
    EXPECT_NEAR(brightnessAt({0.0F, c_groundTop, 5.6F}), shadowed, 6);
    EXPECT_NEAR(brightnessAt({2.5F, c_groundTop, 5.6F}), lit, 6);
}

// A shadow follows its caster: no trail where it was, dark where it is.
TEST_F(RayShadowTest, MovingCasterLeavesNoTrail)
{
    makeRayScene(2);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    const auto boxAt = [](float x)
    {
        return placed({x, 0.0F, 6.0F}, {1.0F, 1.0F, 1.0F}, true);
    };
    m_scene->setInstances(std::vector{ground(), boxAt(-1.5F)});
    runFrames(8);
    const Math::Vec3 before{-1.5F, c_groundTop, 5.6F};
    const Math::Vec3 after{1.5F, c_groundTop, 5.6F};
    const int dark = brightnessAt(before);
    const int lit = brightnessAt(after);
    ASSERT_LT(dark * 10, lit * 7);
    m_scene->setInstances(std::vector{ground(), boxAt(1.5F)});
    runFrames(2);
    EXPECT_NEAR(brightnessAt(before), lit, 10) << "the old shadow is gone";
    EXPECT_NEAR(brightnessAt(after), dark, 10) << "the new one is there";
}

// Rays pass through the cut-out parts of an alpha-tested surface, and through blended ones.
TEST_F(RayShadowTest, CutOutAndBlendedSurfacesLetLightThrough)
{
    makeRayScene(2);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    const Result<std::uint32_t> plain = m_scene->addMaterial({}); // the ground's
    const Result<std::uint32_t> solid =
        m_scene->addMaterial({.baseColorFactor = {1.0F, 1.0F, 1.0F, 0.9F}, .alphaMask = true});
    const Result<std::uint32_t> cutOut =
        m_scene->addMaterial({.baseColorFactor = {1.0F, 1.0F, 1.0F, 0.1F}, .alphaMask = true});
    const Result<std::uint32_t> blended =
        m_scene->addMaterial({.baseColorFactor = {1.0F, 1.0F, 1.0F, 0.0F}, .blend = true});
    ASSERT_TRUE(plain && solid && cutOut && blended);
    InstanceDesc floor = ground();
    floor.material = *plain;
    const Math::Vec3 under{0.0F, c_groundTop, 5.6F};
    const Math::Vec3 beside{2.5F, c_groundTop, 5.6F};
    InstanceDesc box = placed({0.0F, 0.0F, 6.0F}, {1.0F, 1.0F, 1.0F});
    for (const auto& [material, shadows] : {std::pair{*solid, true}, {*cutOut, false}, {*blended, false}})
    {
        SCOPED_TRACE(material);
        box.material = material;
        m_scene->setInstances(std::vector{floor, box});
        runFrames(6);
        EXPECT_GT(brightnessAt(beside), 60) << "the ground is there";
        if (shadows)
        {
            EXPECT_LT(brightnessAt(under) * 10, brightnessAt(beside) * 7);
        }
        else
        {
            EXPECT_NEAR(brightnessAt(under), brightnessAt(beside), 12);
        }
    }
}

// A spot light's shadow is traced too, and only the four lights largest on screen are: the rest keep their maps.
TEST_F(RayShadowTest, LargestLampsAreTraced)
{
    makeRayScene(2);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    sunOff();
    m_scene->setInstances(std::vector{ground(), placed({1.0F, -0.7F, 6.0F}, {0.5F, 0.1F, 1.5F})});
    m_scene->setLights(std::vector<LightDesc>{spotAbove(2.5F, 0.02F)});
    runFrames(8);
    EXPECT_EQ(m_scene->rayShadowLights(), 1U) << "the sun is off";
    EXPECT_GT(brightnessAt({-1.55F, c_groundTop, 6.0F}), 60);
    EXPECT_LT(brightnessAt({1.55F, c_groundTop, 6.0F}), 8);

    std::vector<LightDesc> lamps;
    for (std::uint32_t i = 0; i < 7; ++i)
    {
        LightDesc lamp = spotAbove(2.5F, 0.02F);
        lamp.range = 4.0F + static_cast<float>(i);
        lamp.intensity = 2.0F;
        lamp.key = i + 1;
        lamps.push_back(lamp);
    }
    m_scene->setLights(lamps);
    runFrames(4);
    EXPECT_EQ(m_scene->rayShadowLights(), MEOW2_RAY_SHADOW_SLOTS - 1);
    EXPECT_EQ(m_scene->lightShadowStats().lights, 7U);
    EXPECT_LT(brightnessAt({1.55F, c_groundTop, 6.0F}), 12) << "every lamp's shadow, traced or mapped";
}

// A bigger sun gives a softer edge: between lit and dark there are in-between pixels.
TEST_F(RayShadowTest, LargeSunSoftensTheEdge)
{
    makeRayScene(2);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    m_scene->setInstances(std::vector{ground(), placed({0.0F, 0.5F, 6.0F}, {1.0F, 0.1F, 1.0F})});
    const auto between = [this]
    {
        const int dark = brightnessAt({0.0F, c_groundTop, 5.7F});
        const int lit = brightnessAt({2.5F, c_groundTop, 5.7F});
        int count = 0;
        for (int i = 0; i <= 60; ++i)
        {
            const int value = brightnessAt({static_cast<float>(i) * 0.025F, c_groundTop, 5.7F});
            count += value > dark + (lit - dark) / 5 && value < lit - (lit - dark) / 5 ? 1 : 0;
        }
        return count;
    };
    m_scene->setLighting({.sunDirection = {0.0F, 1.0F, 0.15F}, .sunAngle = 0.0F});
    runFrames(24);
    const int sharp = between();
    m_scene->setLighting({.sunDirection = {0.0F, 1.0F, 0.15F}, .sunAngle = 0.35F});
    runFrames(24);
    EXPECT_GT(between(), sharp + 3);
}

// Where rays can't be used (forward shading here), the picture is exactly the shadow maps'; asking for rays changes
// nothing.
TEST_F(RayShadowTest, FallsBackToShadowMaps)
{
    makeRayScene(2);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    m_scene->setInstances(std::vector{ground(), placed({0.0F, 0.0F, 6.0F}, {1.0F, 1.0F, 1.0F})});
    m_scene->setLights(std::vector<LightDesc>{spotAbove(2.5F, 0.2F)});
    m_scene->setDeferred(false);
    runFrames(2);
    EXPECT_EQ(m_scene->rayShadowLights(), 0U);
    const std::vector<std::uint8_t> asked = image();
    m_scene->setRayShadows(false);
    runFrames(1);
    EXPECT_EQ(image(), asked);
}

// Building the structures costs nothing while nothing changes, and the graph keeps its shape.
TEST_F(RayShadowTest, StillSceneRebuildsNothing)
{
    makeRayScene(2);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    m_scene->setInstances(std::vector{ground(), placed({0.0F, 0.0F, 6.0F}, {1.0F, 1.0F, 1.0F})});
    const auto built = [this]
    {
        const auto pass = std::ranges::find(m_lastPasses, "Build ray scene", &std::pair<std::string, bool>::first);
        EXPECT_NE(pass, m_lastPasses.end());
        return pass != m_lastPasses.end() && !pass->second;
    };
    runFrames(1);
    EXPECT_TRUE(built());
    const std::size_t passes = m_lastPasses.size();
    runFrames(1);
    EXPECT_FALSE(built());
    EXPECT_EQ(m_lastPasses.size(), passes);
    m_scene->updateInstance(1, placed({0.5F, 0.0F, 6.0F}, {1.0F, 1.0F, 1.0F}));
    runFrames(1);
    EXPECT_TRUE(built());
}

/// @brief #310: light probes. Rooms are built around the camera (at the origin, looking ahead and down), so it sees
///        their floor from inside. Skipped where the GPU can't trace rays.
class BouncedLightTest : public RayShadowTest
{
protected:
    /// @brief The inside of a room(): what's between its walls.
    static constexpr float c_left = -3.0F;
    static constexpr float c_right = 3.0F;
    static constexpr float c_ceiling = 1.55F;
    static constexpr float c_front = -1.0F;
    static constexpr float c_back = 8.0F;

    /// @brief A scene with bounced light on, ray-traced shadows off, and three rough materials: white, red, glowing.
    void makeProbeScene(std::uint32_t capacity)
    {
        makeRayScene(capacity);
        if (IsSkipped() || HasFatalFailure())
        {
            return;
        }
        if (!m_scene->bouncedLightSupported())
        {
            GTEST_SKIP() << "this GPU can't read storage textures";
        }
        m_scene->setRayShadows(false);
        m_scene->setBouncedLight(true);
        m_scene->setBouncedLightSettings({.software = m_voxels});
        ASSERT_EQ(m_scene->bouncedLightTracesVoxels(), m_voxels);
        const Result<std::uint32_t> white =
            m_scene->addMaterial({.baseColorFactor = {0.8F, 0.8F, 0.8F, 1.0F}, .metallic = 0.0F});
        const Result<std::uint32_t> red =
            m_scene->addMaterial({.baseColorFactor = {0.8F, 0.02F, 0.02F, 1.0F}, .metallic = 0.0F});
        const Result<std::uint32_t> glowing = m_scene->addMaterial({.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F},
                                                                    .metallic = 0.0F,
                                                                    .emissiveFactor = {3.0F, 3.0F, 3.0F, 1.0F}});
        ASSERT_TRUE(white && red && glowing);
        m_white = *white;
        m_red = *red;
        m_glowing = *glowing;
    }

    /// @brief Draws the bounced light alone.
    void showBounced()
    {
        const Result<DrawPipelines> views =
            m_scene->makeDrawPipelines({.options = {{"DEBUG_VIEW", "1"}}, .name = "Views"});
        ASSERT_TRUE(views) << views.error().message;
        m_scene->setPipelineOverride(*views);
        m_debugView = MEOW2_DEBUG_VIEW_BOUNCED;
    }

    /// @brief A bright, even sky and no sun.
    void skyOnly()
    {
        m_scene->setLighting(
            {.sunIntensity = 0.0F, .skyColor = {1.0F, 1.0F, 1.0F, 1.0F}, .groundColor = {1.0F, 1.0F, 1.0F, 1.0F}});
    }

    /// @brief A box from its corners.
    static InstanceDesc box(const Math::Vec3& low, const Math::Vec3& high, std::uint32_t material)
    {
        InstanceDesc instance = placed({(low.x + high.x) * 0.5F, (low.y + high.y) * 0.5F, (low.z + high.z) * 0.5F},
                                       {high.x - low.x, high.y - low.y, high.z - low.z});
        instance.material = material;
        return instance;
    }

    /// @brief Six walls without gaps: floor, ceiling, left, right, front, back.
    [[nodiscard]] std::vector<InstanceDesc> room(float thickness) const
    {
        const float t = thickness;
        const float floor = c_groundTop;
        return {box({c_left - t, floor - t, c_front - t}, {c_right + t, floor, c_back + t}, m_white),
                box({c_left - t, c_ceiling, c_front - t}, {c_right + t, c_ceiling + t, c_back + t}, m_white),
                box({c_left - t, floor, c_front - t}, {c_left, c_ceiling, c_back + t}, m_white),
                box({c_right, floor, c_front - t}, {c_right + t, c_ceiling, c_back + t}, m_white),
                box({c_left, floor, c_front - t}, {c_right, c_ceiling, c_front}, m_white),
                box({c_left, floor, c_back}, {c_right, c_ceiling, c_back + t}, m_white)};
    }

    /// @brief The average of R, G and B over the pixels around a world point.
    [[nodiscard]] std::array<float, 3> colorAt(const Math::Vec3& world) const
    {
        constexpr int c_reach = 2;
        const auto at = pixelOf(world, m_size);
        std::array<float, 3> sum{};
        for (int y = -c_reach; y <= c_reach; ++y)
        {
            for (int x = -c_reach; x <= c_reach; ++x)
            {
                const auto pixel = pixelAt(static_cast<std::uint32_t>(std::clamp(static_cast<int>(at[0]) + x, 0, 511)),
                                           static_cast<std::uint32_t>(std::clamp(static_cast<int>(at[1]) + y, 0, 511)));
                for (std::size_t i = 0; i < 3; ++i)
                {
                    sum[i] += static_cast<float>(pixel[i]) / 25.0F;
                }
            }
        }
        return sum;
    }

    /// @brief The bounced light at a world point, as a fraction of white: from the debug view of it alone.
    [[nodiscard]] float bouncedAt(const Math::Vec3& world) const
    {
        return colorAt(world)[1] / 255.0F; // the target holds linear colours
    }

    /// @brief The brightest and the average pixel (R + G + B) of the whole picture.
    [[nodiscard]] std::pair<int, float> brightest() const
    {
        const std::vector<std::uint8_t> pixels = image();
        int most = 0;
        double sum = 0.0;
        for (std::size_t i = 0; i < pixels.size(); i += 4)
        {
            const int value = pixels[i] + pixels[i + 1] + pixels[i + 2];
            most = std::max(most, value);
            sum += value;
        }
        return {most, static_cast<float>(sum / static_cast<double>(pixels.size() / 4))};
    }

    /// @brief room(), with a small, bright glowing box in it (the last instance).
    [[nodiscard]] std::vector<InstanceDesc> glowingBoxRoom()
    {
        if (m_bright == 0)
        {
            const Result<std::uint32_t> bright = m_scene->addMaterial({.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F},
                                                                       .metallic = 0.0F,
                                                                       .emissiveFactor = {12.0F, 12.0F, 12.0F, 1.0F}});
            EXPECT_TRUE(bright);
            m_bright = bright ? *bright : 0;
        }
        std::vector<InstanceDesc> instances = room(0.3F);
        instances.push_back(box({1.0F, c_groundTop + 0.6F, 5.0F}, {1.4F, c_groundTop + 1.0F, 5.4F}, m_bright));
        return instances;
    }

    /// @brief The average of the green channel over the whole picture.
    [[nodiscard]] double averageGreen() const
    {
        const std::vector<std::uint8_t> pixels = image();
        double sum = 0.0;
        for (std::size_t i = 1; i < pixels.size(); i += 4)
        {
            sum += pixels[i];
        }
        return sum / static_cast<double>(pixels.size() / 4);
    }

    /// @brief How much the picture changes from frame to frame: the green channel's standard deviation over 40
    ///        pictures 5 frames apart, per pixel, as a fraction of the average.
    /// @return That, and the average.
    [[nodiscard]] std::pair<double, double> flicker()
    {
        constexpr int c_samples = 40;
        const std::size_t count = std::size_t{m_size} * m_size;
        std::vector<double> sum(count);
        std::vector<double> squares(count);
        for (int sample = 0; sample < c_samples; ++sample)
        {
            runFrames(5);
            const std::vector<std::uint8_t> pixels = image();
            for (std::size_t i = 0; i < count; ++i)
            {
                const double green = pixels[i * 4 + 1];
                sum[i] += green;
                squares[i] += green * green;
            }
        }
        double variance = 0.0;
        double average = 0.0;
        for (std::size_t i = 0; i < count; ++i)
        {
            const double mean = sum[i] / c_samples;
            average += mean;
            variance += std::max(squares[i] / c_samples - mean * mean, 0.0);
        }
        average /= static_cast<double>(count);
        return {std::sqrt(variance / static_cast<double>(count)) / std::max(average, 1e-6), average};
    }

    void runClosedRoomIsDark();                     ///< The test of that name, with ray queries or through voxels.
    void runThinWallKeepsLightOut();                ///< The test of that name, with ray queries or through voxels.
    void runLowBlocksLeaveNoBlackPatches();         ///< The test of that name, with ray queries or through voxels.
    void runRedWallTintsTheFloor();                 ///< The test of that name, with ray queries or through voxels.
    void runGlowingMaterialLightsItsSurroundings(); ///< The test of that name, with ray queries or through voxels.
    void runSunThroughAnOpening();                  ///< The test of that name, with ray queries or through voxels.
    void runOffAddsNoPasses();                      ///< The test of that name, with ray queries or through voxels.
    void runSettledLightStaysStill();               ///< The test of that name, with ray queries or through voxels.
    void runFollowsChangesQuickly();                ///< The test of that name, with ray queries or through voxels.

    static constexpr std::uint32_t c_settled = 120; ///< Frames until the light stands still.
    std::uint32_t m_white = 0;                      ///< Rough white.
    std::uint32_t m_red = 0;                        ///< Rough red.
    std::uint32_t m_glowing = 0;                    ///< Black, glowing white.
    std::uint32_t m_bright = 0;                     ///< Black, glowing brightly; made by glowingBoxRoom().
    bool m_voxels = false;                          ///< Trace through voxels (BouncedLightSettings::software).
};

/// @brief The same tests with rays traced through voxels, the path of GPUs without ray tracing.
class VoxelBouncedLightTest : public BouncedLightTest
{
protected:
    VoxelBouncedLightTest()
    {
        m_voxels = true;
    }
};

// The sky doesn't light a closed room. Without bounced light it does.
void BouncedLightTest::runClosedRoomIsDark()
{
    makeProbeScene(6);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    skyOnly();
    m_scene->setInstances(room(0.5F));
    m_scene->setBouncedLight(false);
    runFrames(1);
    EXPECT_GT(brightest().second, 300.0F) << "the sky lights everything";
    m_scene->setBouncedLight(true);
    runFrames(c_settled);
    const auto [most, average] = brightest();
    EXPECT_LT(average, 6.0F);
    EXPECT_LT(most, 30);
}

TEST_F(BouncedLightTest, ClosedRoomIsDark)
{
    runClosedRoomIsDark();
}

TEST_F(VoxelBouncedLightTest, ClosedRoomIsDark)
{
    runClosedRoomIsDark();
}

// Nor do the sun and the sky shine through walls of 5 cm, much thinner than the probes are apart: not along them, not
// in the corners. Through voxels (25 cm across here), walls of 20 cm: thinner ones can let light through at a corner.
void BouncedLightTest::runThinWallKeepsLightOut()
{
    makeProbeScene(6);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    m_scene->setLighting({.sunDirection = {0.6F, 0.7F, 0.3F},
                          .skyColor = {1.0F, 1.0F, 1.0F, 1.0F},
                          .groundColor = {1.0F, 1.0F, 1.0F, 1.0F}});
    showBounced();
    // Probes stand on fixed points in the world, so where a room lies decides which of them are beside its walls.
    const std::array<Math::Vec3, 5> places{Math::Vec3{0.0F, 0.0F, 0.0F}, Math::Vec3{0.2F, 0.1F, 0.3F},
                                           Math::Vec3{0.35F, 0.25F, 0.15F}, Math::Vec3{0.5F, 0.4F, 0.6F},
                                           Math::Vec3{0.65F, 0.55F, 0.45F}};
    for (const float thickness : m_voxels ? std::vector{0.2F} : std::vector{0.05F, 0.2F})
    {
        for (const Math::Vec3& place : places)
        {
            SCOPED_TRACE(std::format("{} m thick, moved by {}, {}, {}", thickness, place.x, place.y, place.z));
            std::vector<InstanceDesc> walls = room(thickness);
            for (InstanceDesc& wall : walls)
            {
                wall.world._41 += place.x;
                wall.world._42 += place.y;
                wall.world._43 += place.z;
            }
            m_scene->setInstances(walls);
            m_cameraPosition = place;
            m_scene->setBouncedLight(false);
            runFrames(1); // forgets the last room
            m_scene->setBouncedLight(true);
            runFrames(c_settled);
            const std::vector<std::uint8_t> pixels = image();
            float worst = 0.0F;
            std::size_t worstAt = 0;
            double sum = 0.0;
            for (std::size_t i = 0; i < pixels.size(); i += 4)
            {
                const float value = static_cast<float>(pixels[i + 1]) / 255.0F;
                worstAt = value > worst ? i / 4 : worstAt;
                worst = std::max(worst, value);
                sum += value;
            }
            EXPECT_LT(sum / static_cast<double>(pixels.size() / 4), 0.01) << "of the 1.0 outside";
            EXPECT_LT(worst, 0.08F) << "at " << worstAt % m_size << ", " << worstAt / m_size;
        }
    }
}

TEST_F(BouncedLightTest, ThinWallKeepsLightOut)
{
    runThinWallKeepsLightOut();
}

TEST_F(VoxelBouncedLightTest, ThinWallKeepsLightOut)
{
    runThinWallKeepsLightOut();
}

// Under an open sky nothing beside low blocks is black (owner report): with the floor at height 0 a layer of probes
// stands exactly on it, inside the blocks or in the cracks between them.
void BouncedLightTest::runLowBlocksLeaveNoBlackPatches()
{
    makeProbeScene(8);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    skyOnly();
    std::vector<InstanceDesc> blocks{box({-30.0F, -1.0F, -30.0F}, {30.0F, 0.0F, 30.0F}, m_white)};
    for (const float height : {0.1F, 0.2F, 0.35F, 0.6F})
    {
        const float left = -2.6F + 1.3F * static_cast<float>(blocks.size() - 1); // 15 cm apart
        blocks.push_back(box({left, 0.0F, 2.2F}, {left + 1.15F, height, 3.6F}, m_white));
    }
    m_scene->setInstances(blocks);
    showBounced();
    m_cameraRotation = Math::fromEuler({Math::toRadians(50.0F), 0.0F, 0.0F}); // the horizon isn't in the picture
    for (const Math::Vec3& camera : {Math::Vec3{0.0F, 2.6F, 0.4F}, Math::Vec3{0.9F, 1.9F, 1.3F}})
    {
        SCOPED_TRACE(std::format("from {}, {}, {}", camera.x, camera.y, camera.z));
        m_cameraPosition = camera;
        runFrames(c_settled);
        const std::vector<std::uint8_t> pixels = image();
        std::size_t dark = 0;
        for (std::size_t i = 0; i < pixels.size(); i += 4)
        {
            dark += pixels[i + 1] < 25 ? 1 : 0; // a tenth of the sky's light
        }
        EXPECT_LT(dark, 40U) << "of " << pixels.size() / 4 << " pixels";
    }
}

TEST_F(BouncedLightTest, LowBlocksLeaveNoBlackPatches)
{
    runLowBlocksLeaveNoBlackPatches();
}

TEST_F(VoxelBouncedLightTest, LowBlocksLeaveNoBlackPatches)
{
    runLowBlocksLeaveNoBlackPatches();
}

// A lit red wall reddens the white floor beside it.
void BouncedLightTest::runRedWallTintsTheFloor()
{
    makeProbeScene(2);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    m_scene->setLighting({.sunDirection = {1.0F, 1.0F, 0.0F}, .skyColor = {}, .groundColor = {}});
    m_scene->setInstances(std::vector{box({-4.0F, -2.0F, 1.0F}, {6.0F, c_groundTop, 11.0F}, m_white),
                                      box({-2.5F, c_groundTop, 1.0F}, {-2.0F, 1.5F, 11.0F}, m_red)});
    showBounced();
    runFrames(c_settled);
    const std::array<float, 3> near = colorAt({-1.6F, c_groundTop, 6.0F});
    const std::array<float, 3> far = colorAt({2.5F, c_groundTop, 6.0F});
    EXPECT_GT(near[0], 60.0F) << "light from the wall";
    EXPECT_GT(near[0], near[1] * 2.0F) << "red";
    EXPECT_GT(near[0], far[0] * 1.3F) << "less farther away";
}

TEST_F(BouncedLightTest, RedWallTintsTheFloor)
{
    runRedWallTintsTheFloor();
}

TEST_F(VoxelBouncedLightTest, RedWallTintsTheFloor)
{
    runRedWallTintsTheFloor();
}

// A glowing box lights a dark room without a lamp, most close by.
void BouncedLightTest::runGlowingMaterialLightsItsSurroundings()
{
    makeProbeScene(7);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    sunOff();
    std::vector<InstanceDesc> instances = room(0.5F);
    m_scene->setInstances(instances);
    runFrames(c_settled);
    const int dark = brightnessAt({0.0F, c_groundTop, 5.0F});
    EXPECT_LT(dark, 6);
    instances.push_back(box({1.6F, c_groundTop, 4.5F}, {2.4F, -0.6F, 5.3F}, m_glowing));
    m_scene->setInstances(instances);
    runFrames(c_settled);
    const int near = brightnessAt({1.1F, c_groundTop, 4.9F});
    const int far = brightnessAt({-2.2F, c_groundTop, 4.9F});
    EXPECT_GT(near, 90);
    EXPECT_GT(far, 15);
    EXPECT_GT(near, far * 3 / 2);
}

TEST_F(BouncedLightTest, GlowingMaterialLightsItsSurroundings)
{
    runGlowingMaterialLightsItsSurroundings();
}

TEST_F(VoxelBouncedLightTest, GlowingMaterialLightsItsSurroundings)
{
    runGlowingMaterialLightsItsSurroundings();
}

// Sunlight through an opening lights the rest of the room, and is gone soon after the sun.
void BouncedLightTest::runSunThroughAnOpening()
{
    makeProbeScene(7);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    std::vector<InstanceDesc> instances = room(0.3F);
    // The right wall with a gap from z = 4 to 6.
    instances[3] = box({c_right, c_groundTop, c_front - 0.3F}, {c_right + 0.3F, c_ceiling, 4.0F}, m_white);
    instances.push_back(box({c_right, c_groundTop, 6.0F}, {c_right + 0.3F, c_ceiling, c_back + 0.3F}, m_white));
    m_scene->setInstances(instances);
    m_scene->setLighting({.sunDirection = {1.0F, 0.7F, 0.0F}, .skyColor = {}, .groundColor = {}});
    runFrames(c_settled);
    const Math::Vec3 shaded{-1.5F, c_groundTop, 5.0F};
    const int lit = brightnessAt(shaded);
    EXPECT_GT(lit, 40);
    EXPECT_GT(brightnessAt({1.5F, c_groundTop, 5.0F}), lit * 3 / 2) << "in the sun itself";
    m_scene->setBouncedLight(false);
    runFrames(1);
    EXPECT_LT(brightnessAt(shaded), 4) << "the sun doesn't reach it directly";

    m_scene->setBouncedLight(true);
    runFrames(c_settled);
    sunOff();
    runFrames(2 * c_settled);
    EXPECT_LT(brightnessAt(shaded), lit / 4);
}

TEST_F(BouncedLightTest, SunThroughAnOpening)
{
    runSunThroughAnOpening();
}

TEST_F(VoxelBouncedLightTest, SunThroughAnOpening)
{
    runSunThroughAnOpening();
}

// A spot light's light bounces too: off the wall it shines on, onto the floor outside its cone.
TEST_F(BouncedLightTest, LampBounces)
{
    makeProbeScene(6);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    sunOff();
    m_scene->setInstances(room(0.3F));
    m_scene->setLights(std::vector<LightDesc>{{.spot = true,
                                               .position = {0.5F, 0.0F, 5.0F},
                                               .direction = {-1.0F, 0.0F, 0.0F},
                                               .intensity = 60.0F,
                                               .range = 10.0F,
                                               .innerAngle = 0.15F,
                                               .outerAngle = 0.25F,
                                               .castShadows = true}});
    runFrames(c_settled);
    const int lit = brightnessAt({-1.8F, c_groundTop, 5.0F});
    EXPECT_GT(lit, 40);
    m_scene->setBouncedLight(false);
    runFrames(1);
    EXPECT_LT(brightnessAt({-1.8F, c_groundTop, 5.0F}), 4) << "outside the cone";
}

// Open ground sees the whole sky, so probes or not, it looks nearly the same (a probe's few texels blur some of the
// sunlit ground into the light from above, which makes it up to 10 of 255 brighter); with the real sky as well as with
// two colours.
TEST_F(BouncedLightTest, OpenGroundMatchesTheSky)
{
    makeProbeScene(1);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    m_scene->setInstances(std::vector{box({-60.0F, -2.0F, -60.0F}, {60.0F, c_groundTop, 60.0F}, m_white)});
    for (const bool sky : {false, true})
    {
        SCOPED_TRACE(sky);
        if (sky)
        {
            makeSky();
            if (HasFatalFailure())
            {
                return;
            }
        }
        m_scene->setBouncedLight(false);
        runFrames(2);
        std::vector<std::array<float, 3>> expected;
        const std::array<Math::Vec3, 3> points{Math::Vec3{0.0F, c_groundTop, 3.0F}, Math::Vec3{1.5F, c_groundTop, 5.0F},
                                               Math::Vec3{-2.0F, c_groundTop, 8.0F}};
        for (const Math::Vec3& point : points)
        {
            expected.push_back(colorAt(point));
        }
        m_scene->setBouncedLight(true);
        runFrames(c_settled);
        for (std::size_t i = 0; i < points.size(); ++i)
        {
            const std::array<float, 3> found = colorAt(points.at(i));
            for (std::size_t channel = 0; channel < 3; ++channel)
            {
                EXPECT_NEAR(found.at(channel), expected[i].at(channel), 12.0F) << "point " << i << ", " << channel;
            }
        }
    }
}

// Forward shading reads the same probes.
TEST_F(BouncedLightTest, ForwardMatchesDeferred)
{
    makeProbeScene(7);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    sunOff();
    std::vector<InstanceDesc> instances = room(0.3F);
    instances.push_back(box({1.6F, c_groundTop, 4.5F}, {2.4F, -0.6F, 5.3F}, m_glowing));
    m_scene->setInstances(instances);
    runFrames(c_settled);
    const std::vector<std::uint8_t> deferred = image();
    m_scene->setDeferred(false);
    runFrames(1);
    const std::vector<std::uint8_t> forward = image();
    int different = 0;
    for (std::size_t i = 0; i < forward.size(); ++i)
    {
        different += std::abs(forward[i] - deferred[i]) > 8 ? 1 : 0;
    }
    EXPECT_LT(different, 800) << "of " << forward.size() << ": edges";
}

// Probes stay where they are in the world while the camera turns and moves, so nothing flickers or starts over.
TEST_F(BouncedLightTest, CameraMovesKeepTheLight)
{
    makeProbeScene(7);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    sunOff();
    std::vector<InstanceDesc> instances = room(0.3F);
    instances.push_back(box({1.6F, c_groundTop, 4.5F}, {2.4F, -0.6F, 5.3F}, m_glowing));
    m_scene->setInstances(instances);
    runFrames(c_settled);
    const Math::Vec3 point{0.8F, c_groundTop, 4.9F};
    const int before = brightnessAt(point);
    ASSERT_GT(before, 40);
    // Three cells and back, a step at a time.
    for (int i = 0; i <= 18; ++i)
    {
        m_cameraPosition = {0.25F * static_cast<float>(i < 9 ? i : 18 - i), 0.0F, 0.0F};
        runFrames(1);
    }
    EXPECT_NEAR(brightnessAt(point), before, before / 8);
}

// The strength scales what surfaces and glowing things send on, not the sky.
TEST_F(BouncedLightTest, StrengthScalesTheBounce)
{
    makeProbeScene(7);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    sunOff();
    std::vector<InstanceDesc> instances = room(0.3F);
    instances.push_back(box({1.6F, c_groundTop, 4.5F}, {2.4F, -0.6F, 5.3F}, m_glowing));
    m_scene->setInstances(instances);
    showBounced();
    const Math::Vec3 point{-1.0F, c_groundTop, 4.9F};
    std::array<float, 3> light{};
    for (std::size_t i = 0; i < light.size(); ++i)
    {
        m_scene->setBouncedLight(false);
        runFrames(1); // forgets what was there
        m_scene->setBouncedLight(true, static_cast<float>(i));
        runFrames(c_settled);
        light.at(i) = bouncedAt(point);
    }
    EXPECT_LT(light[0], 0.002F);
    EXPECT_GT(light[1], 0.01F);
    EXPECT_NEAR(light[2] / light[1], 2.0F, 0.25F);
}

// Off, there's nothing of it: the same picture as a scene that never had it, and no passes.
void BouncedLightTest::runOffAddsNoPasses()
{
    makeProbeScene(7);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    m_scene->setInstances(room(0.3F));
    const auto probePasses = [this]
    {
        return std::ranges::count_if(m_lastPasses,
                                     [](const auto& pass) { return pass.first.find("robe") != std::string::npos; });
    };
    m_scene->setBouncedLight(false);
    runFrames(1);
    const std::vector<std::uint8_t> before = image();
    EXPECT_EQ(probePasses(), 0);
    m_scene->setBouncedLight(true);
    runFrames(3);
    EXPECT_EQ(probePasses(), 5);
    EXPECT_NE(image(), before);
    m_scene->setBouncedLight(false);
    runFrames(1);
    EXPECT_EQ(probePasses(), 0);
    EXPECT_EQ(image(), before);
}

TEST_F(BouncedLightTest, OffAddsNoPasses)
{
    runOffAddsNoPasses();
}

TEST_F(VoxelBouncedLightTest, OffAddsNoPasses)
{
    runOffAddsNoPasses();
}

// A small, bright glowing box in a closed room is the hardest case for probes: few of their rays find it, so each
// update's light differs a lot from the last. Averaged over many updates (and with the rays of successive updates
// filling each other's gaps) the light still stands still, at every quality.
void BouncedLightTest::runSettledLightStaysStill()
{
    makeProbeScene(8);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    showBounced();
    sunOff();
    m_scene->setInstances(glowingBoxRoom());
    for (const std::uint32_t rays : {64U, 128U, 256U})
    {
        SCOPED_TRACE(rays);
        m_scene->setBouncedLightSettings({.rays = rays, .software = m_voxels});
        m_scene->setBouncedLight(false);
        runFrames(1);
        m_scene->setBouncedLight(true);
        runFrames(600);
        const auto [noise, average] = flicker();
        EXPECT_GT(average, 40.0);
        EXPECT_LT(noise, rays == 64 ? 0.025 : 0.018) << "of the average, " << average;
    }
}

TEST_F(BouncedLightTest, SettledLightStaysStill)
{
    runSettledLightStaysStill();
}

TEST_F(VoxelBouncedLightTest, SettledLightStaysStill)
{
    runSettledLightStaysStill();
}

// Where something changes, the probes take in new light quickly for a while: a glowing box taken out of the room stops
// lighting it within a few frames, and lights it again as quickly when it's put back.
void BouncedLightTest::runFollowsChangesQuickly()
{
    makeProbeScene(8);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    showBounced();
    sunOff();
    const std::vector<InstanceDesc> lit = glowingBoxRoom();
    m_scene->setInstances(lit);
    runFrames(600);
    const double settled = averageGreen();
    ASSERT_GT(settled, 40.0);
    m_scene->setInstances(room(0.3F)); // the box was the last instance: nothing else is uploaded
    runFrames(20);
    EXPECT_LT(averageGreen(), settled * 0.5);
    runFrames(580);
    EXPECT_LT(averageGreen(), settled * 0.1) << "the room is dark without it";
    m_scene->setInstances(lit);
    runFrames(20);
    EXPECT_GT(averageGreen(), settled * 0.5);
}

TEST_F(BouncedLightTest, FollowsChangesQuickly)
{
    runFollowsChangesQuickly();
}

TEST_F(VoxelBouncedLightTest, FollowsChangesQuickly)
{
    runFollowsChangesQuickly();
}

// Voxels light a furnished room as rays do (owner reports of black spots on block edges, walls and a window's frame,
// and of hard-edged patches around a glowing panel close to a wall): the TestProject's GlobalIllumination scene, with
// walls thinner than a voxel, as it stands (its walls lie exactly between voxels) and moved off them.
TEST_F(BouncedLightTest, VoxelsLightARoomAsRaysDo)
{
    m_voxels = false;
    makeProbeScene(16);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    m_scene->setLighting({.sunDirection = {0.807F, 0.574F, -0.142F},
                          .skyColor = {0.5F, 0.6F, 0.8F, 1.0F},
                          .groundColor = {0.3F, 0.3F, 0.3F, 1.0F}});
    showBounced();
    const auto material = [this](float r, float g, float b, const Math::Color& glow)
    {
        const Result<std::uint32_t> made =
            m_scene->addMaterial({.baseColorFactor = {r, g, b, 1.0F}, .metallic = 0.0F, .emissiveFactor = glow});
        EXPECT_TRUE(made);
        return made ? *made : 0U;
    };
    const Math::Color noGlow{0.0F, 0.0F, 0.0F, 1.0F};
    const std::uint32_t white = material(0.75F, 0.73F, 0.7F, noGlow);
    const std::uint32_t red = material(0.65F, 0.06F, 0.05F, noGlow);
    const std::uint32_t green = material(0.1F, 0.45F, 0.12F, noGlow);
    const std::uint32_t panel = material(0.1F, 0.1F, 0.1F, {6.0F, 2.7F, 0.72F, 1.0F});
    struct Part
    {
        Math::Vec3 middle;
        Math::Vec3 size;
        std::uint32_t material;
    };
    const std::array<Part, 14> parts{
        Part{{0.0F, -0.45F, 0.0F}, {40.0F, 0.5F, 40.0F}, white}, // the ground outside
        Part{{0.0F, -0.1F, 0.0F}, {8.4F, 0.2F, 12.4F}, white},   // floor and ceiling
        Part{{0.0F, 4.1F, 0.0F}, {8.4F, 0.2F, 12.4F}, white},
        Part{{-4.1F, 2.0F, 0.0F}, {0.2F, 4.0F, 12.4F}, red}, // left, front and back walls
        Part{{0.0F, 2.0F, -6.1F}, {8.0F, 4.0F, 0.2F}, white},
        Part{{0.0F, 2.0F, 6.1F}, {8.0F, 4.0F, 0.2F}, white},
        Part{{4.1F, 0.5F, 0.0F}, {0.2F, 1.0F, 12.4F}, green}, // the right wall, around its window
        Part{{4.1F, 3.6F, 0.0F}, {0.2F, 0.8F, 12.4F}, green},
        Part{{4.1F, 2.1F, -3.85F}, {0.2F, 2.2F, 4.7F}, green},
        Part{{4.1F, 2.1F, 4.85F}, {0.2F, 2.2F, 2.7F}, green},
        Part{{-1.575F, 2.0F, 4.3F}, {0.05F, 4.0F, 3.4F}, white}, // a partition, and two blocks
        Part{{-2.9F, 1.1F, 5.945F}, {1.4F, 1.4F, 0.09F}, panel}, // 10 cm before the back wall
        Part{{1.75F, 1.1F, 3.75F}, {1.1F, 2.2F, 1.1F}, white},
        Part{{-0.05F, 0.45F, 1.15F}, {1.1F, 0.9F, 1.1F}, white}};
    struct View
    {
        Math::Vec3 from;
        Math::Vec3 to;
    };
    const std::array<View, 5> views{View{{3.3F, 2.2F, -1.2F}, {1.2F, 0.9F, 3.6F}},
                                    View{{0.5F, 3.0F, 5.5F}, {1.2F, 0.6F, 2.0F}},
                                    View{{0.5F, 2.0F, -2.5F}, {4.0F, 1.8F, -3.4F}},
                                    View{{-2.6F, 1.6F, 3.6F}, {-2.75F, 1.4F, 6.0F}}, // the glowing panel
                                    View{{-3.6F, 1.6F, 3.4F}, {-1.7F, 1.4F, 6.0F}}};
    for (const Math::Vec3& by : {Math::Vec3{0.0F, 0.0F, 0.0F}, Math::Vec3{0.11F, 0.07F, 0.17F}})
    {
        std::vector<InstanceDesc> instances;
        for (const Part& part : parts)
        {
            instances.push_back(placed({part.middle.x + by.x, part.middle.y + by.y, part.middle.z + by.z}, part.size));
            instances.back().material = part.material;
        }
        m_scene->setInstances(instances);
        for (std::size_t view = 0; view < views.size(); ++view)
        {
            SCOPED_TRACE(std::format("moved by {}, view {}", by.x, view));
            const Math::Vec3& from = views[view].from;
            const Math::Vec3& to = views[view].to;
            m_cameraPosition = {from.x + by.x, from.y + by.y, from.z + by.z};
            m_cameraRotation = Math::fromEuler({-std::atan2(to.y - from.y, std::hypot(to.x - from.x, to.z - from.z)),
                                                std::atan2(to.x - from.x, to.z - from.z), 0.0F});
            std::array<std::vector<std::uint8_t>, 2> pictures;
            for (const bool voxels : {false, true})
            {
                m_scene->setBouncedLightSettings({.software = voxels});
                ASSERT_EQ(m_scene->bouncedLightTracesVoxels(), voxels);
                m_scene->setBouncedLight(false);
                runFrames(1); // forgets what was there
                m_scene->setBouncedLight(true);
                runFrames(c_settled);
                pictures[voxels ? 1 : 0] = image();
            }
            // What each pixel shows, to compare only neighbours on the same surface.
            std::array<std::vector<std::uint8_t>, 2> surfaces;
            for (const std::uint32_t kind : {MEOW2_DEBUG_VIEW_BASE_COLOR, MEOW2_DEBUG_VIEW_GEOMETRY_NORMAL})
            {
                m_debugView = kind;
                runFrames(1);
                surfaces[kind == MEOW2_DEBUG_VIEW_GEOMETRY_NORMAL ? 1 : 0] = image();
            }
            m_debugView = MEOW2_DEBUG_VIEW_BOUNCED;
            const auto sameSurface = [&surfaces](std::size_t a, std::size_t b)
            {
                return std::ranges::all_of(
                    surfaces, [a, b](const std::vector<std::uint8_t>& picture)
                    { return std::equal(&picture[a * 4], &picture[a * 4] + 3, &picture[b * 4]); });
            };
            const auto at = [&pictures](std::size_t picture, std::size_t pixel)
            {
                const std::uint8_t* const color = &pictures[picture][pixel * 4];
                return static_cast<float>(color[0] + color[1] + color[2]);
            };
            int edges = 0; // steps of over 10 % on one surface, where the rays' light is smooth
            const std::size_t width = m_size;
            for (std::size_t y = 0; y + 1 < width; ++y)
            {
                for (std::size_t x = 0; x + 1 < width; ++x)
                {
                    const std::size_t pixel = y * width + x;
                    for (const std::size_t next : {pixel + 1, pixel + width})
                    {
                        const auto step = [&at, pixel, next](std::size_t picture)
                        {
                            return std::abs(at(picture, pixel) - at(picture, next)) /
                                   std::max(at(picture, pixel) + at(picture, next), 1.0F) * 2.0F;
                        };
                        edges += at(0, pixel) > 60.0F && step(0) < 0.03F && step(1) > 0.1F && sameSurface(pixel, next)
                                     ? 1
                                     : 0;
                    }
                }
            }
            int lit = 0;
            int dark = 0;
            int bright = 0;
            for (std::size_t i = 0; i < pictures[0].size(); i += 4)
            {
                const int rays = pictures[0][i] + pictures[0][i + 1] + pictures[0][i + 2];
                const int voxels = pictures[1][i] + pictures[1][i + 1] + pictures[1][i + 2];
                lit += rays > 45 ? 1 : 0;
                dark += rays > 45 && voxels * 5 < rays * 2 ? 1 : 0;
                bright += rays > 45 && voxels > rays * 2 ? 1 : 0;
            }
            EXPECT_GT(lit, 50'000) << "the rays light the room";
            EXPECT_LT(dark, 60) << "of " << lit << " pixels the rays light, under 40 % as bright with voxels";
            EXPECT_LT(bright, 60) << "of " << lit << " pixels the rays light, over twice as bright with voxels";
            EXPECT_LT(edges, 180) << "hard edges in the voxels' light where the rays' has none"; // some line the panel
        }
    }
}

// Tracing through voxels needs no ray-tracing structure: none is built, and the voxels follow the scene's changes.
TEST_F(VoxelBouncedLightTest, BuildsNoRayScene)
{
    makeProbeScene(8);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    m_scene->setInstances(room(0.3F));
    const auto count = [this](std::string_view part)
    {
        return std::ranges::count_if(m_lastPasses,
                                     [&](const auto& pass) { return pass.first.find(part) != std::string::npos; });
    };
    runFrames(1);
    EXPECT_EQ(count("ray scene") + count("ray instances"), 0);
    EXPECT_EQ(count("Voxelize"), 1) << "one level a frame";
    runFrames(8);
    EXPECT_EQ(count("Voxelize"), 0) << "every level made, and nothing changed";
    m_scene->setInstances(glowingBoxRoom());
    runFrames(1);
    EXPECT_EQ(count("Voxelize"), 1) << "made again where the scene changed";
}

// The G-buffer's motion vectors: how far a surface moved since the last frame, in normalised device coordinates.
// #323: temporal anti-aliasing shifts every frame differently; what stands still must still have no motion.
TEST_F(GpuSceneTest, JitterLeavesMotionVectorsAtZero)
{
    m_withDeferred = true;
    makeScene(1);
    m_scene->setDeferred(true);
    Math::Frustum frustum;
    m_scene->setInstances(std::vector{instanceAt({0.0F, 0.0F, 3.0F})});
    static_cast<void>(runFrame(frustum));
    const std::vector<std::uint8_t> still = image();
    constexpr float c_shift = 8.0F / c_size; // four pixels, to be seen
    m_jitter = {c_shift, -c_shift};
    static_cast<void>(runFrame(frustum));
    EXPECT_NEAR(motionAtCentre().x, 0.0F, 1e-4F);
    EXPECT_NEAR(motionAtCentre().y, 0.0F, 1e-4F);
    const std::vector<std::uint8_t> shifted = image();
    std::uint32_t wrong = 0;
    for (std::uint32_t y = 0; y + 4 < c_size; ++y)
    {
        for (std::uint32_t x = 0; x + 4 < c_size; ++x)
        {
            // Four pixels right and down: clip space's Y is up.
            const int before = still[(std::size_t{y} * c_size + x) * 4];
            const int after = shifted[(std::size_t{y + 4} * c_size + x + 4) * 4];
            wrong += std::abs(before - after) > 12 ? 1U : 0U;
        }
    }
    EXPECT_LT(wrong, c_size * c_size / 100) << "the picture is the same, four pixels on";
    EXPECT_NE(still, shifted);
    // And with the instance moving, its motion alone.
    m_jitter = {-c_shift, 0.0F};
    m_scene->setInstances(std::vector{instanceAt({0.25F, 0.1F, 3.0F})});
    static_cast<void>(runFrame(frustum));
    const Math::Mat4 projection = Math::cameraMatrices(Math::Transform{}, Math::CameraLens{}, 1.0F).projection;
    EXPECT_NEAR(motionAtCentre().x, projection._11 * 0.25F / 2.5F, 2e-3F);
    EXPECT_NEAR(motionAtCentre().y, projection._22 * 0.1F / 2.5F, 2e-3F);
}

TEST_F(GpuSceneTest, MotionVectorsFollowTheInstance)
{
    m_withDeferred = true;
    makeScene(1);
    m_scene->setDeferred(true);
    Math::Frustum frustum;
    m_scene->setInstances(std::vector{instanceAt({0.0F, 0.0F, 3.0F})});
    static_cast<void>(runFrame(frustum));
    EXPECT_NEAR(motionAtCentre().x, 0.0F, 1e-3F) << "the first frame has nothing to compare with";

    m_scene->setInstances(std::vector{instanceAt({0.25F, 0.1F, 3.0F})});
    static_cast<void>(runFrame(frustum));
    const Math::Mat4 projection = Math::cameraMatrices(Math::Transform{}, Math::CameraLens{}, 1.0F).projection;
    const Math::Vec2 moved = motionAtCentre(); // the cube's front face, 2.5 m ahead
    EXPECT_NEAR(moved.x, projection._11 * 0.25F / 2.5F, 2e-3F);
    EXPECT_NEAR(moved.y, projection._22 * 0.1F / 2.5F, 2e-3F);
}

namespace
{
/// @brief How bright each half of an image is: the sum of R + G + B over the left and the right half.
std::pair<std::uint64_t, std::uint64_t> halfBrightness(std::span<const std::uint8_t> pixels)
{
    std::uint64_t left = 0;
    std::uint64_t right = 0;
    for (std::uint32_t y = 0; y < c_size; ++y)
    {
        for (std::uint32_t x = 0; x < c_size; ++x)
        {
            const std::size_t at = (std::size_t{y} * c_size + x) * 4;
            const std::uint64_t value = std::uint64_t{pixels[at]} + pixels[at + 1] + pixels[at + 2];
            (x < c_size / 2 ? left : right) += value;
        }
    }
    return {left, right};
}

/// @brief Cubes far behind the camera (looking down +Z from the origin): in the scene, never drawn.
std::vector<InstanceDesc> behindTheCamera(std::uint32_t count)
{
    std::vector<InstanceDesc> instances;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        Math::Transform transform;
        transform.position =
            Math::Vec3{static_cast<float>(i % 32) * 2.0F - 32.0F, static_cast<float>(i / 32) * 2.0F - 32.0F, -10.0F};
        instances.push_back({.world = Math::toMat4(transform), .mesh = 0, .material = 1});
    }
    return instances;
}
} // namespace

TEST_F(GpuSceneTest, MovingOneInstanceUploadsOne)
{
    makeScene(1000);
    std::vector<InstanceDesc> instances = behindTheCamera(999);
    instances.insert(instances.begin(), instanceAt({-0.8F, 0.0F, 3.0F})); // slot 0, on the left
    m_scene->setInstances(instances);
    Math::Frustum frustum;
    EXPECT_EQ(runFrame(frustum), 1U);
    EXPECT_EQ(m_scene->instanceUploads(), 1000U) << "the first frame uploads every slot";
    const auto [leftBefore, rightBefore] = halfBrightness(image());
    EXPECT_GT(leftBefore, rightBefore);

    m_scene->setInstances(instances); // nothing changed
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(m_scene->instanceUploads(), 0U) << "an unchanged scene uploads nothing";

    instances[0] = instanceAt({0.8F, 0.0F, 3.0F}); // to the right
    m_scene->setInstances(instances);
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(m_scene->instanceUploads(), 1U) << "the one that moved";
    const auto [leftAfter, rightAfter] = halfBrightness(image());
    EXPECT_GT(rightAfter, leftAfter) << "drawn where it moved to";

    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(m_scene->instanceUploads(), 1U) << "sent once more, so its previous transform catches up";
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(m_scene->instanceUploads(), 0U) << "then settled";
}

TEST_F(GpuSceneTest, InstanceSlotsAreStable)
{
    makeScene(8);
    const Result<std::uint32_t> left = m_scene->addInstance(instanceAt({-0.8F, 0.0F, 3.0F}));
    const Result<std::uint32_t> right = m_scene->addInstance(instanceAt({0.8F, 0.0F, 3.0F}));
    const Result<std::uint32_t> hidden = m_scene->addInstance(behindTheCamera(1).front());
    ASSERT_TRUE(left && right && hidden);
    EXPECT_EQ(*left, 0U);
    EXPECT_EQ(*right, 1U);
    EXPECT_EQ(*hidden, 2U);
    Math::Frustum frustum;
    EXPECT_EQ(runFrame(frustum), 2U);

    m_scene->removeInstance(*left);
    EXPECT_EQ(m_scene->instanceCount(), 2U);
    EXPECT_EQ(runFrame(frustum), 1U) << "a free slot isn't drawn";
    const auto [leftHalf, rightHalf] = halfBrightness(image());
    EXPECT_EQ(leftHalf, 0U);
    EXPECT_GT(rightHalf, 0U);

    const Result<std::uint32_t> reused = m_scene->addInstance(instanceAt({0.0F, 0.8F, 3.0F}));
    ASSERT_TRUE(reused);
    EXPECT_EQ(*reused, 0U) << "the lowest free slot";
    EXPECT_EQ(runFrame(frustum), 2U);
    EXPECT_EQ(m_scene->instanceUploads(), 1U) << "only the new one: the others kept their slots";

    m_scene->updateInstance(*right, instanceAt({0.8F, -0.8F, 3.0F}));
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(m_scene->instanceUploads(), 1U);
    m_scene->removeInstance(*hidden);
    m_scene->removeInstance(*hidden); // again: ignored
    EXPECT_EQ(m_scene->instanceCount(), 2U);
}

TEST_F(GpuSceneTest, TwoViewsInOneFrame)
{
    makeScene(2);
    // One cube in front of the camera (+Z), one behind it (-Z), with different colours (materials past the end get a
    // colour from their index).
    m_scene->setInstances(std::vector{instanceAt({0.0F, 0.0F, 3.0F}, 1), instanceAt({0.0F, 0.0F, -3.0F}, 2)});
    const Result<ViewId> back = m_scene->addView();
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_NE(*back, c_mainView);
    EXPECT_EQ(m_scene->viewCount(), 2U);

    Result<std::unique_ptr<OffscreenTarget>> backTarget = OffscreenTarget::create(m_render->device(), c_size, c_size);
    ASSERT_TRUE(backTarget) << backTarget.error().message;
    Result<Rhi::TextureHandle> backDepth = m_render->device().createTexture(
        {.width = c_size, .height = c_size, .format = Rhi::RhiFormat::D32Float, .renderTarget = true, .name = "Depth"});
    ASSERT_TRUE(backDepth) << backDepth.error().message;

    Rhi::IRhiDevice& device = m_render->device();
    Result<Rhi::IRhiCommandList*> first = device.beginFrame();
    ASSERT_TRUE(first);
    const std::uint32_t slot = device.frameSlot();
    // Two cameras at the origin: one looking down +Z, one turned around.
    const auto viewFor = [&](const Math::Quat& rotation, ViewId view)
    {
        Math::Transform camera;
        camera.rotation = rotation;
        const Math::CameraMatrices matrices = Math::cameraMatrices(camera, Math::CameraLens{}, 1.0F);
        Shader::FrameConstants frame{};
        frame.view = matrices.view;
        frame.projection = matrices.projection;
        frame.viewProjection = matrices.viewProjection;
        m_scene->setView(slot, frame, Math::frustumFromCamera(matrices), view);
    };
    viewFor(Math::Transform{}.rotation, c_mainView);
    viewFor(Math::fromAxisAngle(Math::Vec3{0.0F, 1.0F, 0.0F}, Math::c_pi), *back);
    RenderGraph graph;
    static_cast<void>(m_scene->addPasses(graph, slot, nullptr, m_target->texture(), m_depth, m_clear));
    static_cast<void>(m_scene->addPasses(graph, slot, nullptr, (*backTarget)->texture(), *backDepth, m_clear, *back));
    graph.compile();
    Result<std::vector<Rhi::IRhiCommandList*>> lists = graph.execute(device, m_jobs);
    ASSERT_TRUE(lists) << lists.error().message;
    m_scene->endFrame(graph);
    Result<Rhi::IRhiCommandList*> last = device.commandList(0);
    ASSERT_TRUE(last);
    lists->push_back(*last);
    for (OffscreenTarget* target : {m_target.get(), backTarget->get()})
    {
        (*last)->barrier(target->texture(), Rhi::ResourceState::ColorTarget, Rhi::ResourceState::CopySource);
        target->copyToCpu(**last);
    }
    ASSERT_TRUE(device.endFrame(*lists));
    device.waitIdle();

    const auto centre = [](const OffscreenTarget& target)
    {
        std::array<std::uint8_t, 4> pixel{};
        std::memcpy(pixel.data(), target.pixels().data() + (std::size_t{c_size / 2} * c_size + c_size / 2) * 4, 4);
        return pixel;
    };
    const auto front = centre(*m_target);
    const auto behind = centre(**backTarget);
    EXPECT_GT(front[0] + front[1] + front[2], 0) << "the main view sees the cube in front";
    EXPECT_GT(behind[0] + behind[1] + behind[2], 0) << "the other view sees the cube behind";
    EXPECT_NE(front, behind) << "each view drew its own cube";

    m_scene->removeView(*back);
    EXPECT_EQ(m_scene->viewCount(), 1U);
    device.destroy(*backDepth);
}

// The editor draws its two viewports from one scene in one frame, with a debug view only in the first (#230): an
// override set for one view must not reach the other's passes, which record after both were added.
TEST_F(GpuSceneTest, OverridePerView)
{
    makeScene(4);
    const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
    ASSERT_TRUE(quad);
    const Result<std::uint32_t> glass =
        m_scene->addMaterial({.baseColorFactor = {1.0F, 0.0F, 0.0F, 0.5F}, .metallic = 0.0F, .blend = true});
    ASSERT_TRUE(glass);
    m_scene->setInstances(std::vector{instanceOf(at({0.0F, 0.0F, 3.0F}), *quad, *glass)});
    const Result<DrawPipelines> views = m_scene->makeDrawPipelines({.options = {{"DEBUG_VIEW", "1"}}, .name = "Views"});
    ASSERT_TRUE(views) << views.error().message;
    const Result<ViewId> second = m_scene->addView();
    ASSERT_TRUE(second) << second.error().message;
    Result<std::unique_ptr<OffscreenTarget>> secondTarget = OffscreenTarget::create(m_render->device(), c_size, c_size);
    ASSERT_TRUE(secondTarget) << secondTarget.error().message;
    Result<Rhi::TextureHandle> secondDepth = m_render->device().createTexture(
        {.width = c_size, .height = c_size, .format = Rhi::RhiFormat::D32Float, .renderTarget = true, .name = "Depth"});
    ASSERT_TRUE(secondDepth) << secondDepth.error().message;

    // One frame of both views, the same camera; the first with a debug view when asked. The second view's centre.
    const auto frame = [&](bool debugFirst)
    {
        Rhi::IRhiDevice& device = m_render->device();
        EXPECT_TRUE(device.beginFrame());
        const std::uint32_t slot = device.frameSlot();
        const Math::CameraMatrices matrices = Math::cameraMatrices(Math::Transform{}, Math::CameraLens{}, 1.0F);
        Shader::FrameConstants constants{};
        constants.view = matrices.view;
        constants.projection = matrices.projection;
        constants.viewProjection = matrices.viewProjection;
        RenderGraph graph;
        Shader::FrameConstants first = constants;
        first.debugView = debugFirst ? MEOW2_DEBUG_VIEW_BASE_COLOR : 0U;
        m_scene->setPipelineOverride(debugFirst ? std::optional{*views} : std::nullopt);
        m_scene->setView(slot, first, Math::frustumFromCamera(matrices));
        static_cast<void>(m_scene->addPasses(graph, slot, nullptr, m_target->texture(), m_depth, m_clear));
        m_scene->setPipelineOverride(std::nullopt); // the second view draws as usual
        m_scene->setView(slot, constants, Math::frustumFromCamera(matrices), *second);
        static_cast<void>(
            m_scene->addPasses(graph, slot, nullptr, (*secondTarget)->texture(), *secondDepth, m_clear, *second));
        graph.compile();
        Result<std::vector<Rhi::IRhiCommandList*>> lists = graph.execute(device, m_jobs);
        EXPECT_TRUE(lists);
        m_scene->endFrame(graph);
        Result<Rhi::IRhiCommandList*> last = device.commandList(0);
        EXPECT_TRUE(last);
        lists->push_back(*last);
        (*last)->barrier((*secondTarget)->texture(), Rhi::ResourceState::ColorTarget, Rhi::ResourceState::CopySource);
        (*secondTarget)->copyToCpu(**last);
        EXPECT_TRUE(device.endFrame(*lists));
        device.waitIdle();
        std::array<std::uint8_t, 4> pixel{};
        std::memcpy(pixel.data(),
                    (*secondTarget)->pixels().data() + (std::size_t{c_size / 2} * c_size + c_size / 2) * 4, 4);
        return pixel;
    };
    static_cast<void>(frame(false)); // settled
    const std::array<std::uint8_t, 4> normal = frame(false);
    const std::array<std::uint8_t, 4> withDebugFirst = frame(true);
    EXPECT_GT(normal[0], 30) << "the glass shows";
    EXPECT_EQ(withDebugFirst, normal) << "the first view's debug pipelines don't draw the second view's glass";
    m_render->device().destroy(*secondDepth);
}

TEST_F(GpuSceneTest, PreviousTransformFollows)
{
    makeScene(4);
    std::vector<InstanceDesc> instances{instanceAt({0.0F, 0.0F, 3.0F})};
    m_scene->setInstances(instances);
    Math::Frustum frustum;
    static_cast<void>(runFrame(frustum));

    // Reads slot 0's InstanceTransform back from the GPU.
    const auto readTransform = [this]
    {
        Rhi::IRhiDevice& device = m_render->device();
        Result<Rhi::BufferHandle> readback =
            device.createBuffer({.size = sizeof(Shader::InstanceTransform), .memory = Rhi::RhiMemory::Readback});
        EXPECT_TRUE(readback);
        EXPECT_TRUE(device.beginFrame());
        Result<Rhi::IRhiCommandList*> list = device.commandList(0); // endFrame() takes lists from commandList()
        EXPECT_TRUE(list);
        const Rhi::BufferHandle transforms = m_scene->instanceTransformBuffer();
        (*list)->barrier(transforms, Rhi::ResourceState::ShaderRead, Rhi::ResourceState::CopySource);
        (*list)->copyBuffer(transforms, *readback, sizeof(Shader::InstanceTransform));
        (*list)->barrier(transforms, Rhi::ResourceState::CopySource, Rhi::ResourceState::ShaderRead);
        (*list)->barrier(*readback, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::HostRead);
        EXPECT_TRUE(device.endFrame(std::vector<Rhi::IRhiCommandList*>{*list}));
        device.waitIdle();
        Shader::InstanceTransform transform{};
        std::memcpy(&transform, device.mappedMemory(*readback).data(), sizeof(transform));
        device.destroy(*readback);
        return transform;
    };
    Shader::InstanceTransform transform = readTransform();
    EXPECT_FLOAT_EQ(transform.world0.w, 0.0F) << "x translation, in the 3 x 4's first row";
    EXPECT_FLOAT_EQ(transform.world2.w, 3.0F) << "z translation";
    EXPECT_FLOAT_EQ(transform.previous2.w, 3.0F) << "a new instance hasn't moved";

    instances[0] = instanceAt({1.0F, 0.0F, 3.0F});
    m_scene->setInstances(instances);
    static_cast<void>(runFrame(frustum));
    transform = readTransform();
    EXPECT_FLOAT_EQ(transform.world0.w, 1.0F) << "where it is";
    EXPECT_FLOAT_EQ(transform.previous0.w, 0.0F) << "where it was last frame";

    static_cast<void>(runFrame(frustum));
    transform = readTransform();
    EXPECT_FLOAT_EQ(transform.previous0.w, 1.0F) << "a frame later it hasn't moved since";
}

TEST_F(GpuSceneTest, FreedSlotsAreReusedLowestFirst)
{
    makeScene(8);
    for (int i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(m_scene->addInstance(behindTheCamera(1).front()));
    }
    m_scene->removeInstance(3);
    m_scene->removeInstance(1);
    const Result<std::uint32_t> first = m_scene->addInstance(behindTheCamera(1).front());
    const Result<std::uint32_t> second = m_scene->addInstance(behindTheCamera(1).front());
    const Result<std::uint32_t> third = m_scene->addInstance(behindTheCamera(1).front());
    ASSERT_TRUE(first && second && third);
    EXPECT_EQ(*first, 1U) << "the lowest free slot first";
    EXPECT_EQ(*second, 3U);
    EXPECT_EQ(*third, 5U) << "then past the end";

    m_scene->removeInstance(5); // the last slot: dropped from the end, its stale heap entry skipped later
    m_scene->removeInstance(2);
    const Result<std::uint32_t> again = m_scene->addInstance(behindTheCamera(1).front());
    ASSERT_TRUE(again);
    EXPECT_EQ(*again, 2U);
    EXPECT_EQ(m_scene->instanceCount(), 5U);
}

// A model saved as a scene file (.m2scene) opens again with its meshes: the scene names meshes by the stable IDs in
// the model's .meta, and loadSceneModels() finds and uploads the model they belong to.
TEST_F(GpuSceneTest, SceneFileLoadsTheModelsItUses)
{
    makeScene(8);
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() /
                            std::format("meow2-scenefile-{}-{}", c_configName, static_cast<int>(Rhi::c_testBackend));
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    fs::create_directories(folder);
    ASSERT_TRUE(m_files.mountDirectory("project", folder, FileSystem::MountAccess::ReadWrite).has_value());

    // One triangle under a parent node, embedded as a data URI.
    const std::array<float, 9> positions{0.0F, 0.0F, 3.0F, 1.0F, 0.0F, 3.0F, 0.0F, 1.0F, 3.0F};
    const std::array<std::uint16_t, 3> indices{0, 1, 2};
    std::vector<std::byte> buffer = Assets::Testing::bytesOf<float>(positions);
    const std::vector<std::byte> indexBytes = Assets::Testing::bytesOf<std::uint16_t>(indices);
    buffer.insert(buffer.end(), indexBytes.begin(), indexBytes.end());
    const std::string gltf = std::format(
        R"({{"asset": {{"version": "2.0"}},
  "buffers": [{{"byteLength": 42, "uri": "data:application/octet-stream;base64,{}"}}],
  "bufferViews": [{{"buffer": 0, "byteOffset": 0, "byteLength": 36}}, {{"buffer": 0, "byteOffset": 36, "byteLength": 6}}],
  "accessors": [{{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 3], "max": [1, 1, 3]}},
                {{"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}}],
  "meshes": [{{"name": "Triangle", "primitives": [{{"attributes": {{"POSITION": 0}}, "indices": 1}}]}}],
  "nodes": [{{"name": "Root", "children": [1]}}, {{"name": "Child", "mesh": 0, "translation": [0.5, 0, 0]}}],
  "scenes": [{{"nodes": [0]}}], "scene": 0}})",
        Assets::Testing::base64(buffer));
    ASSERT_TRUE(m_files.writeText("project/Triangle.gltf", gltf).has_value());

    Scene::ComponentRegistry registry;
    Scene::registerSceneComponents(registry);
    registerRenderComponents(registry);

    // Save: import the model with stable mesh IDs, make its entities, write the scene.
    std::string text;
    std::vector<InstanceDesc> savedInstances;
    {
        const Result<AssetId> modelId = m_assets.importSource("project/Triangle.gltf");
        ASSERT_TRUE(modelId) << modelId.error().message;
        Result<Assets::ImportedModel> model = Assets::importGltf(m_files, "project/Triangle.gltf", m_log);
        ASSERT_TRUE(model) << model.error().message;
        const Result<std::vector<AssetId>> meshIds = m_assets.meshIds(*modelId, model->meshes.size());
        ASSERT_TRUE(meshIds) << meshIds.error().message;
        RenderMeshes meshes;
        ASSERT_TRUE(uploadModel(*m_scene, *model, m_ids, meshes, m_log, {}, *meshIds));
        Scene::Scene world{m_ids, Memory::globalTracker()};
        Scene::TransformHierarchy hierarchy{world, m_jobs};
        registry.registerAll(world);
        static_cast<void>(instantiateModel(world, hierarchy, *model, *meshIds));
        hierarchy.update();
        static_cast<void>(gatherInstances(world, meshes, savedInstances));
        Result<std::string> written = Assets::writeScene(world, registry);
        ASSERT_TRUE(written) << written.error().message;
        text = *written;
    }
    ASSERT_EQ(savedInstances.size(), 1U);

    // Open: a fresh asset manager that only scanned the folder, a fresh scene, and meshes nobody uploaded yet.
    Assets::AssetManager assets{m_files, m_ids, m_log};
    ASSERT_TRUE(assets.scan("project").has_value());
    Scene::Scene world{m_ids, Memory::globalTracker()};
    Scene::TransformHierarchy hierarchy{world, m_jobs};
    registry.registerAll(world);
    const Result<Assets::SceneReadReport> read = Assets::readScene(text, world, hierarchy, registry);
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_EQ(read->entities, 2U);
    RenderMeshes meshes;
    const Result<SceneModelsReport> loaded = loadSceneModels(*m_scene, world, assets, meshes, m_ids, m_log);
    ASSERT_TRUE(loaded) << loaded.error().message;
    EXPECT_EQ(loaded->models, 1U);
    EXPECT_TRUE(loaded->warnings.empty());
    hierarchy.update();
    std::vector<InstanceDesc> instances;
    static_cast<void>(gatherInstances(world, meshes, instances));
    ASSERT_EQ(instances.size(), 1U);
    EXPECT_FLOAT_EQ(instances[0].world._41, savedInstances[0].world._41) << "the same place as before saving";
    EXPECT_FLOAT_EQ(instances[0].world._41, -0.5F) << "glTF is right-handed: the importer negates X";

    // Loading again uploads nothing new; a mesh no model lists is reported, and a glowing ERROR sign
    // stands in for it: upright and of its own size, above where the entity is.
    const Result<SceneModelsReport> again = loadSceneModels(*m_scene, world, assets, meshes, m_ids, m_log);
    ASSERT_TRUE(again);
    EXPECT_EQ(again->models, 0U);
    const entt::entity stray = world.create("Stray");
    world.registry().emplace<MeshRenderer>(stray, MeshRenderer{.mesh = m_ids.next<IdKind::Asset>()});
    hierarchy.add(stray, {.position = {0.0F, -0.75F, 3.0F},
                          .rotation = Math::fromEuler(Math::Vec3{0.5F, 1.0F, 0.0F}),
                          .scale = {100.0F, 100.0F, 100.0F}});
    const entt::entity empty = world.create("No mesh chosen");
    world.registry().emplace<MeshRenderer>(empty);
    hierarchy.add(empty, {});
    const Result<SceneModelsReport> missing = loadSceneModels(*m_scene, world, assets, meshes, m_ids, m_log);
    ASSERT_TRUE(missing);
    EXPECT_EQ(missing->warnings.size(), 1U);
    hierarchy.update();
    static_cast<void>(gatherInstances(world, meshes, instances));
    ASSERT_EQ(instances.size(), 3U)
        << "the model, the sign's letters and its plate; nothing for the entity without a mesh";
    std::erase_if(instances,
                  [&meshes](const InstanceDesc& instance)
                  {
                      return std::ranges::none_of(meshes.missing(), [&instance](const GpuSubmesh& part)
                                                  { return part.mesh == instance.mesh; });
                  });
    ASSERT_EQ(instances.size(), 2U);
    EXPECT_FLOAT_EQ(instances[0].world._11, 1.0F) << "neither turned nor scaled";
    m_scene->setInstances(instances);
    Math::Frustum frustum{};
    ASSERT_EQ(runFrame(frustum), 2U);
    int letters = 0;
    for (std::uint32_t y = 0; y < c_size; ++y)
    {
        for (std::uint32_t x = 0; x < c_size; ++x)
        {
            const auto pixel = pixelAt(x, y);
            letters += pixel[0] > 150 && pixel[1] < 120 && pixel[2] > 150 ? 1 : 0;
        }
    }
    EXPECT_GT(letters, 5) << "pink squares";
    fs::remove_all(folder, ignored);
}

// T7 (#246): a material override on a slot draws that slot's part with the material file's values; the other slot keeps
// the mesh's own; editing the file updates the same GPU material in place.
TEST_F(GpuSceneTest, MaterialOverridesApply)
{
    makeScene(4);
    namespace fs = std::filesystem;
    // One folder per backend: the Vulkan and D3D12 suites run at the same time.
    const fs::path folder = fs::temp_directory_path() / std::format("meow2-material-override-{}-{}", c_configName,
                                                                    static_cast<int>(Rhi::c_testBackend));
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    fs::create_directories(folder);
    ASSERT_TRUE(m_files.mountDirectory("materials", folder, FileSystem::MountAccess::ReadWrite));
    Assets::MaterialFile blue = Assets::newMaterial();
    blue.values.baseColor = {0.0F, 0.0F, 1.0F, 1.0F};
    ASSERT_TRUE(m_files.writeText("materials/Blue.m2material", Assets::writeMaterial(blue)));
    const Result<AssetId> blueId = m_assets.importSource("materials/Blue.m2material");
    ASSERT_TRUE(blueId) << blueId.error().message;

    // One mesh with two red parts side by side, from two material slots, 3 units in front of the camera.
    Assets::ImportedModel model;
    for (int i = 0; i < 2; ++i)
    {
        Assets::ImportedMaterial red;
        red.baseColorFactor = {1.0F, 0.0F, 0.0F, 1.0F};
        red.metallicFactor = 0.0F;
        model.materials.push_back(red);
    }
    const auto quadAt = [](float left, std::int32_t material)
    {
        Assets::ImportedPrimitive quad;
        quad.positions = {
            {left, -1.0F, 0.0F}, {left, 1.0F, 0.0F}, {left + 2.0F, 1.0F, 0.0F}, {left + 2.0F, -1.0F, 0.0F}};
        quad.normals.assign(4, Math::Vec3{0.0F, 0.0F, -1.0F});
        quad.uvs = {{0.0F, 1.0F}, {0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}};
        quad.indices = {0, 1, 2, 0, 2, 3};
        quad.material = material;
        quad.bounds = {.center = {left + 1.0F, 0.0F, 0.0F}, .extents = {1.0F, 1.0F, 0.0F}};
        return quad;
    };
    model.meshes.push_back({.name = "Two quads", .primitives = {quadAt(-2.0F, 0), quadAt(0.0F, 1)}});
    Assets::ImportedNode node;
    node.local.position = Math::WorldPosition{0.0F, 0.0F, 3.0F};
    node.mesh = 0;
    model.nodes.push_back(node);
    RenderMeshes meshes;
    const Result<std::vector<AssetId>> meshIds = uploadModel(*m_scene, model, m_ids, meshes, m_log);
    ASSERT_TRUE(meshIds) << meshIds.error().message;
    const std::span<const GpuSubmesh> parts = meshes.find(meshIds->front());
    ASSERT_EQ(parts.size(), 2U);
    EXPECT_EQ(parts[0].slot, 0U);
    EXPECT_EQ(parts[1].slot, 1U);

    Scene::Scene world{m_ids, Memory::globalTracker()};
    Scene::TransformHierarchy hierarchy{world, m_jobs};
    const std::vector<entt::entity> entities = instantiateModel(world, hierarchy, model, *meshIds);
    hierarchy.update();
    world.registry().get<MeshRenderer>(entities.front()).materials = {AssetId{}, *blueId};

    MaterialLibrary library{{.gpu = *m_scene, .assets = m_assets, .jobs = &m_jobs, .log = m_log}};
    library.prepare(world);
    ASSERT_EQ(library.size(), 1U);
    const std::optional<std::uint32_t> blueGpu = library.find(*blueId);
    ASSERT_TRUE(blueGpu);
    std::vector<InstanceDesc> instances;
    static_cast<void>(gatherInstances(world, meshes, instances, nullptr, library.lookup()));
    ASSERT_EQ(instances.size(), 2U);
    EXPECT_EQ(instances[0].material, parts[0].material) << "slot 0 keeps the mesh's own";
    EXPECT_EQ(instances[1].material, *blueGpu) << "slot 1 is overridden";
    m_scene->setInstances(instances);
    Math::Frustum frustum{};
    ASSERT_EQ(runFrame(frustum), 2U);
    const auto left = pixelAt(c_size / 4, c_size / 2);
    const auto right = pixelAt(c_size * 3 / 4, c_size / 2);
    EXPECT_GT(left[0], left[2]) << "red on the left";
    EXPECT_GT(right[2], right[0]) << "blue on the right";

    // The file changes: the same GPU material shows the new colour.
    blue.values.baseColor = {0.0F, 1.0F, 0.0F, 1.0F};
    ASSERT_TRUE(m_files.writeText("materials/Blue.m2material", Assets::writeMaterial(blue)));
    library.materialChanged(*blueId);
    EXPECT_EQ(library.find(*blueId), blueGpu) << "updated in place";
    ASSERT_EQ(runFrame(frustum), 2U);
    const auto green = pixelAt(c_size * 3 / 4, c_size / 2);
    EXPECT_GT(green[1], green[0]);
    EXPECT_GT(green[1], green[2]);

    // It names a texture whose file is gone: no green left, a pink and black checker. Back again: the texture.
    const Assets::Image pixel{
        .width = 1, .height = 1, .pixels = {std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}}};
    const Result<std::vector<std::byte>> png = Assets::encodePng(pixel);
    ASSERT_TRUE(png);
    ASSERT_TRUE(m_files.writeFile("materials/Late.png", *png));
    const Result<AssetId> texture = m_assets.importSource("materials/Late.png");
    ASSERT_TRUE(texture) << texture.error().message;
    ASSERT_TRUE(m_files.removeFile("materials/Late.png"));
    blue.values.baseColorTexture = *texture;
    ASSERT_TRUE(m_files.writeText("materials/Blue.m2material", Assets::writeMaterial(blue)));
    library.materialChanged(*blueId);
    ASSERT_EQ(runFrame(frustum), 2U);
    EXPECT_LT(pixelAt(c_size * 3 / 4, c_size / 2)[1], 60) << "pink or black";
    ASSERT_TRUE(m_files.writeFile("materials/Late.png", *png));
    library.textureChanged(*texture);
    ASSERT_EQ(runFrame(frustum), 2U);
    const auto back = pixelAt(c_size * 3 / 4, c_size / 2);
    EXPECT_GT(back[1], back[0]);
    EXPECT_GT(back[1], 60);
    fs::remove_all(folder, ignored);
}
namespace
{
/// @brief The cube with one joint that moves all of it, and a morph target that doubles its width.
MeshData jointedCube()
{
    MeshData mesh = makeCube();
    for (const Shader::PackedVertex& vertex : mesh.vertices)
    {
        mesh.influences.push_back({.joints01 = 0, .joints23 = 0, .weights01 = 0xFFFFU, .weights23 = 0});
        const bool right = (vertex.xy & 0xFFFFU) > 0x8000U;
        if (mesh.morphs.empty())
        {
            mesh.morphs.emplace_back();
        }
        mesh.morphs[0].emplace_back().x = right ? 0.5F : -0.5F;
    }
    return mesh;
}

/// @brief How many pixels differ by more than a few steps in a channel.
std::size_t differentPixels(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b)
{
    std::size_t count = 0;
    for (std::size_t i = 0; i + 3 < a.size(); i += 4)
    {
        bool differs = false;
        for (std::size_t channel = 0; channel < 3; ++channel)
        {
            differs = differs || std::abs(int{a[i + channel]} - int{b[i + channel]}) > 6;
        }
        count += differs ? 1U : 0U;
    }
    return count;
}

/// @brief Bent meshes: what a pose draws must be what the same transform draws on a mesh that isn't bent.
class DeformedMeshTest : public RayShadowTest
{
protected:
    /// @brief Adds the jointed cube and a copy of it.
    void addJointed()
    {
        const Result<std::uint32_t> mesh = m_scene->addMesh(jointedCube());
        ASSERT_TRUE(mesh) << mesh.error().message;
        ASSERT_TRUE(m_scene->deformable(*mesh));
        const Result<std::uint32_t> copy = m_scene->acquireDeformedMesh(*mesh);
        ASSERT_TRUE(copy) << copy.error().message;
        m_copy = *copy;
    }

    /// @brief An instance of the copy, posed by one joint.
    InstanceDesc posed(const Math::Mat4& joint, float wide = 0.0F)
    {
        const DeformedPose pose =
            m_scene->setPose(m_copy, std::span<const Math::Mat4>{&joint, 1}, std::span<const float>{&wide, 1});
        InstanceDesc instance{};
        instance.world = pose.world;
        instance.mesh = m_copy;
        instance.material = 1;
        instance.movable = true;
        instance.pose = pose.version;
        return instance;
    }

    std::uint32_t m_copy = 0; ///< From acquireDeformedMesh().
};

/// @brief A turned, stretched cube ahead of the camera.
InstanceDesc turned(const Math::Vec3& position, const Math::Vec3& scale)
{
    Math::Transform transform;
    transform.position = position;
    transform.rotation = Math::fromEuler({0.4F, 0.6F, 0.3F});
    transform.scale = scale;
    InstanceDesc instance{};
    instance.world = Math::toMat4(transform);
    instance.material = 1;
    instance.movable = true;
    return instance;
}
} // namespace

// A joint's transform, a mirrored one too, and a morph draw what the same transform draws on the rigid cube, in every
// way there is to draw it.
TEST_F(DeformedMeshTest, LooksLikeTheRigidMesh)
{
    m_withDeferred = true;
    makeScene(1);
    addJointed();
    if (HasFatalFailure())
    {
        return;
    }
    Math::Frustum frustum;
    for (const bool deferred : {false, true})
    {
        m_scene->setDeferred(deferred);
        for (const bool meshlets : {false, true})
        {
            m_scene->setMeshlets(meshlets);
            for (const auto& [scale, wide] : {std::pair{Math::Vec3{1.0F, 1.0F, 1.0F}, 0.0F},
                                              {Math::Vec3{0.7F, 1.3F, 1.0F}, 0.0F},
                                              {Math::Vec3{-1.0F, 1.0F, 1.0F}, 0.0F},
                                              {Math::Vec3{0.6F, 1.0F, 1.0F}, 1.0F}})
            {
                SCOPED_TRACE(
                    std::format("deferred {} meshlets {} scale {} morph {}", deferred, meshlets, scale.x, wide));
                const Math::Vec3 place{0.3F, 0.2F, 3.0F};
                m_scene->setInstances(std::vector{turned(place, {scale.x * (1.0F + wide), scale.y, scale.z})});
                static_cast<void>(runFrame(frustum));
                const std::vector<std::uint8_t> rigid = image();
                m_scene->setInstances(std::vector{posed(turned(place, scale).world, wide)});
                static_cast<void>(runFrame(frustum));
                EXPECT_LE(differentPixels(rigid, image()), 12U) << "of 4096; edges may round differently";
            }
        }
    }
}

TEST_F(DeformedMeshTest, OnlyNewPosesAreBent)
{
    makeScene(1);
    addJointed();
    if (HasFatalFailure())
    {
        return;
    }
    Math::Frustum frustum;
    const Math::Mat4 joint = instanceAt({0.0F, 0.0F, 3.0F}).world;
    for (int frame = 0; frame < 4; ++frame)
    {
        m_scene->setInstances(std::vector{posed(joint)});
        static_cast<void>(runFrame(frustum));
        EXPECT_EQ(m_scene->deformedLastFrame(), frame < 2 ? 1U : 0U)
            << "frame " << frame << ": the second catches last frame's vertices up";
    }
    m_scene->setInstances(std::vector{posed(instanceAt({0.1F, 0.0F, 3.0F}).world)});
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(m_scene->deformedLastFrame(), 1U);
}

TEST_F(DeformedMeshTest, CopiesAreUsedAgain)
{
    makeScene(1);
    addJointed();
    if (HasFatalFailure())
    {
        return;
    }
    const Result<std::uint32_t> rigid = m_scene->acquireDeformedMesh(0);
    EXPECT_FALSE(rigid) << "the plain cube can't bend";
    const std::uint32_t first = m_copy;
    m_scene->releaseDeformedMesh(first);
    m_scene->releaseDeformedMesh(first); // twice does no harm
    const Result<std::uint32_t> again = m_scene->acquireDeformedMesh(first - 1);
    ASSERT_TRUE(again) << again.error().message;
    EXPECT_EQ(*again, first);
    const Result<std::uint32_t> second = m_scene->acquireDeformedMesh(first - 1);
    ASSERT_TRUE(second) << second.error().message;
    EXPECT_NE(*second, first);
}

// The motion vectors follow the pose, and stop with it.
TEST_F(DeformedMeshTest, MotionFollowsThePose)
{
    m_withDeferred = true;
    makeScene(1);
    addJointed();
    if (HasFatalFailure())
    {
        return;
    }
    m_scene->setDeferred(true);
    Math::Frustum frustum;
    const auto frameAt = [&](const Math::Vec3& position)
    {
        m_scene->setInstances(std::vector{posed(instanceAt(position).world)});
        static_cast<void>(runFrame(frustum));
        return motionAtCentre();
    };
    static_cast<void>(frameAt({0.0F, 0.0F, 3.0F}));
    EXPECT_NEAR(frameAt({0.0F, 0.0F, 3.0F}).x, 0.0F, 1e-3F);
    const Math::Mat4 projection = Math::cameraMatrices(Math::Transform{}, Math::CameraLens{}, 1.0F).projection;
    const Math::Vec2 moved = frameAt({0.25F, 0.1F, 3.0F});
    EXPECT_NEAR(moved.x, projection._11 * 0.25F / 2.5F, 2e-3F);
    EXPECT_NEAR(moved.y, projection._22 * 0.1F / 2.5F, 2e-3F);
    const Math::Vec2 still = frameAt({0.25F, 0.1F, 3.0F});
    EXPECT_NEAR(still.x, 0.0F, 1e-3F);
    EXPECT_NEAR(still.y, 0.0F, 1e-3F);
}

// Shadow maps and rays both see the mesh where it's bent to, and no longer where it was.
TEST_F(DeformedMeshTest, ShadowsFollowThePose)
{
    makeRayScene(2);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    addJointed();
    const Math::Vec3 left{-1.5F, c_groundTop, 5.6F};
    const Math::Vec3 right{1.5F, c_groundTop, 5.6F};
    for (const bool rays : {false, true})
    {
        SCOPED_TRACE(rays ? "rays" : "maps");
        m_scene->setRayShadows(rays);
        m_scene->setInstances(std::vector{ground(), posed(instanceAt({-1.5F, 0.0F, 6.0F}).world)});
        runFrames(8);
        const int dark = brightnessAt(left);
        const int lit = brightnessAt(right);
        ASSERT_LT(dark * 10, lit * 7);
        m_scene->setInstances(std::vector{ground(), posed(instanceAt({1.5F, 0.0F, 6.0F}).world)});
        runFrames(3);
        EXPECT_NEAR(brightnessAt(left), lit, 12);
        EXPECT_NEAR(brightnessAt(right), dark, 12);
    }
}

// After a backend switch the same pose is drawn, without being set again.
TEST_F(DeformedMeshTest, SurvivesANewDevice)
{
    makeScene(1);
    addJointed();
    if (HasFatalFailure())
    {
        return;
    }
    Math::Frustum frustum;
    m_scene->setInstances(std::vector{posed(turned({0.2F, 0.0F, 3.0F}, {1.0F, 1.0F, 1.0F}).world, 0.5F)});
    static_cast<void>(runFrame(frustum));
    const std::vector<std::uint8_t> before = image();
    m_render->device().waitIdle();
    m_target.reset();
    m_render->device().destroy(m_depth);
    m_depth = {};
    const Result<void> swapped = m_render->swapTo(Rhi::c_testBackend);
    ASSERT_TRUE(swapped) << swapped.error().message;
    makeTarget();
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(differentPixels(before, image()), 0U);
    EXPECT_GT(differentPixels(before, std::vector<std::uint8_t>(before.size())), 200U) << "something is drawn";
}

// The whole way from a file: a bar whose upper half an animation turns to the right.
TEST_F(DeformedMeshTest, AnimatedModelBends)
{
    namespace fs = std::filesystem;
    const fs::path folder =
        fs::temp_directory_path() / std::format("meow2-bar-{}-{}", c_configName, static_cast<int>(Rhi::c_testBackend));
    std::error_code ignored;
    fs::create_directories(folder, ignored);
    ASSERT_TRUE(m_files.mountDirectory("project", folder, FileSystem::MountAccess::ReadWrite).has_value());
    ASSERT_TRUE(m_files.writeText("project/Bar.gltf", Assets::Testing::skinnedBarGltf()).has_value());
    makeScene(4);
    const Result<Assets::ImportedModel> model = Assets::importGltf(m_files, "project/Bar.gltf", m_log);
    ASSERT_TRUE(model) << model.error().message;
    RenderMeshes meshes;
    const Result<std::vector<AssetId>> meshIds = uploadModel(*m_scene, *model, m_ids, meshes, m_log);
    ASSERT_TRUE(meshIds) << meshIds.error().message;
    const std::vector<AssetId> clips{m_ids.next<IdKind::Asset>(), m_ids.next<IdKind::Asset>()};

    Scene::Scene world{m_ids, Memory::globalTracker()};
    Scene::TransformHierarchy hierarchy{world, m_jobs};
    Animation::AnimationLibrary library;
    library.addModel(*model, *meshIds, clips);
    Animation::AnimationSystem animations{world, hierarchy, library, m_jobs};
    Game::MeshPoser poser{*m_scene, m_log};
    Math::Transform place;
    place.position = {0.0F, -1.0F, 4.0F};
    const entt::entity root = world.create();
    hierarchy.add(root, place);
    const std::vector<entt::entity> nodes = instantiateModel(world, hierarchy, *model, *meshIds, root);
    Animation::addModelAnimation(world, *model, nodes, root, clips);
    ASSERT_TRUE(world.registry().all_of<Animation::Animator>(root));
    world.registry().get<Animation::Animator>(root).loop = false;

    Math::Frustum frustum;
    const auto frame = [&](float seconds)
    {
        animations.update(seconds);
        hierarchy.update();
        poser.update(world, animations, library, meshes);
        std::vector<InstanceDesc> instances;
        const std::optional<Math::Aabb> box = gatherInstances(world, meshes, instances, nullptr, {}, poser.lookup());
        EXPECT_TRUE(box);
        EXPECT_EQ(instances.size(), 1U);
        m_scene->setInstances(instances);
        static_cast<void>(runFrame(frustum));
        return box.value_or(Math::Aabb{});
    };
    const auto lit = [this](const Math::Vec3& at)
    {
        const auto pixel = pixelOf(at, m_size, false);
        const auto colour = pixelAt(pixel[0], pixel[1]);
        return colour[0] + colour[1] + colour[2] > 30;
    };
    const Math::Aabb straight = frame(0.0F);
    EXPECT_NEAR(straight.center.x, 0.0F, 0.3F) << "the node's own 5 m to the side don't count for a skin";
    EXPECT_TRUE(lit({0.0F, 0.7F, 3.75F})) << "the top";
    EXPECT_FALSE(lit({0.8F, 0.0F, 3.75F}));

    const Math::Aabb bent = frame(1.0F);
    EXPECT_GT(bent.center.x + bent.extents.x, 0.9F);
    EXPECT_FALSE(lit({0.0F, 0.8F, 3.75F})) << "the top has turned away";
    EXPECT_TRUE(lit({0.8F, 0.0F, 3.75F})) << "to the right";

    // Without its entity the copy is given back, and the next model gets it.
    const std::uint32_t source = meshes.find((*meshIds)[0])[0].mesh;
    const std::optional<PosedPart> part = poser.find(nodes[0], source);
    ASSERT_TRUE(part);
    world.destroy(nodes[0]);
    poser.update(world, animations, library, meshes);
    EXPECT_FALSE(poser.find(nodes[0], source));
    const Result<std::uint32_t> next = m_scene->acquireDeformedMesh(source);
    ASSERT_TRUE(next);
    EXPECT_EQ(*next, part->mesh);
}

// given an animated bar, when it's near, far, or behind the camera, then it's posed every frame, less often, or now and
// then; between two poses its mesh moves on, and one that comes into view is right in that very frame
TEST_F(GpuSceneTest, AnimatesForWhoeverLooks)
{
    const std::filesystem::path folder = std::filesystem::path{::testing::TempDir()} / "meow2-audience";
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    ASSERT_TRUE(m_files.mountDirectory("audience", folder, FileSystem::MountAccess::ReadWrite).has_value());
    ASSERT_TRUE(m_files.writeText("audience/Bar.gltf", Assets::Testing::skinnedBarGltf()).has_value());
    makeScene(4);
    const Result<Assets::ImportedModel> model = Assets::importGltf(m_files, "audience/Bar.gltf", m_log);
    ASSERT_TRUE(model) << model.error().message;
    RenderMeshes meshes;
    const Result<std::vector<AssetId>> meshIds = uploadModel(*m_scene, *model, m_ids, meshes, m_log);
    ASSERT_TRUE(meshIds) << meshIds.error().message;
    const std::vector<AssetId> clips{m_ids.next<IdKind::Asset>(), m_ids.next<IdKind::Asset>()};
    Scene::Scene world{m_ids, Memory::globalTracker()};
    world.registerComponent<Scene::Light>();
    Scene::TransformHierarchy hierarchy{world, m_jobs};
    Animation::AnimationLibrary library;
    library.addModel(*model, *meshIds, clips);
    Animation::AnimationSystem animations{world, hierarchy, library, m_jobs};
    Game::MeshPoser poser{*m_scene, m_log};
    Game::AnimationAudience audience;
    const entt::entity root = world.create();
    const auto placedAt = [](float z)
    {
        Math::Transform place;
        place.position = {0.0F, -1.0F, z};
        return place;
    };
    hierarchy.add(root, placedAt(4.0F));
    const std::vector<entt::entity> nodes = instantiateModel(world, hierarchy, *model, *meshIds, root);
    Animation::addModelAnimation(world, *model, nodes, root, clips);
    auto& animator = world.registry().get<Animation::Animator>(root);

    Math::Frustum frustum;
    std::optional<Math::Vec3> sun;
    const std::vector<Game::Viewer> viewers{
        {.camera = Math::Transform{}, .lens = {}, .width = 1280.0F, .height = 720.0F}};
    std::uint32_t bent = 0;
    const auto frame = [&](float seconds, bool reduce = true)
    {
        animations.update(seconds);
        hierarchy.update();
        const std::span<const entt::entity> waiting =
            reduce ? audience.decide(world, hierarchy, animations, poser, viewers, sun, 0.016F)
                   : audience.showAll(world, animations);
        if (animations.catchUp(waiting) > 0)
        {
            hierarchy.update();
        }
        poser.update(world, animations, library, meshes);
        std::vector<InstanceDesc> instances;
        static_cast<void>(gatherInstances(world, meshes, instances, nullptr, {}, poser.lookup()));
        m_scene->setInstances(instances);
        static_cast<void>(runFrame(frustum));
        bent = m_scene->deformedLastFrame();
    };

    frame(0.0F);
    frame(0.01F);
    EXPECT_EQ(audience.stats().characters, 1U);
    EXPECT_EQ(audience.stats().reduced + audience.stats().unseen, 0U) << "it fills the view";
    EXPECT_FALSE(animations.turnOf(root));

    hierarchy.setLocal(root, placedAt(60.0F));
    frame(0.01F);
    EXPECT_EQ(audience.stats().reduced, 1U);
    for (int i = 0; i < 8; ++i)
    {
        frame(0.01F); // until its first pose at this rate
    }
    std::uint32_t poses = 0;
    std::uint32_t moved = 0;
    std::uint64_t last = animations.turnOf(root).value_or(Animation::PoseTurn{}).posedAt;
    for (int i = 0; i < 16; ++i)
    {
        frame(0.01F);
        const std::uint64_t now = animations.turnOf(root).value_or(Animation::PoseTurn{}).posedAt;
        poses += now != last ? 1U : 0U;
        last = now;
        moved += bent > 0 ? 1U : 0U;
    }
    EXPECT_EQ(poses, 2U) << "every 8th";
    EXPECT_GE(moved, 14U) << "but its mesh moves every frame";

    // Smaller still, its mesh keeps its shape from pose to pose, and is only moved along with it.
    hierarchy.setLocal(root, placedAt(400.0F));
    for (int i = 0; i < 17; ++i)
    {
        frame(0.01F);
    }
    entt::entity bar = entt::null;
    for (const auto [entity, skinned] : world.registry().view<Animation::SkinnedMesh>().each())
    {
        bar = entity;
    }
    const std::uint32_t part = meshes.find(world.registry().get<MeshRenderer>(bar).mesh).front().mesh;
    std::uint32_t shapes = 0;
    std::uint32_t followed = 0;
    PosedPart before = poser.find(bar, part).value_or(PosedPart{});
    for (int i = 0; i < 16; ++i)
    {
        hierarchy.setLocal(root, placedAt(400.0F - static_cast<float>(i + 1)));
        frame(0.01F);
        const PosedPart after = poser.find(bar, part).value_or(PosedPart{});
        const bool held = after.pose.version == before.pose.version;
        shapes += held ? 0U : 1U;
        followed += held && std::abs(before.pose.world._43 - after.pose.world._43 - 1.0F) < 0.01F ? 1U : 0U;
        before = after;
    }
    EXPECT_EQ(shapes, 2U) << "every 8th";
    EXPECT_EQ(followed, 14U) << "one metre a frame, as the character";

    // Carrying something, it doesn't glide away from it.
    const entt::entity held = world.create();
    hierarchy.add(held, {}, nodes.back());
    world.registry().emplace<MeshRenderer>(held, MeshRenderer{.mesh = meshIds->front()});
    frame(0.01F);
    EXPECT_EQ(audience.stats().reduced, 0U);
    EXPECT_FALSE(animations.turnOf(root));
    world.destroy(held);

    hierarchy.setLocal(root, placedAt(-20.0F));
    frame(0.01F);
    EXPECT_EQ(audience.stats().unseen, 1U);
    animator.time = 0.0F;
    for (int i = 0; i < 4; ++i)
    {
        frame(0.0F);
    }
    frame(0.4F);
    moved = 0;
    for (int i = 0; i < 6; ++i)
    {
        frame(0.02F);
        moved += bent > 0 ? 1U : 0U;
    }
    EXPECT_LE(moved, 2U) << "nobody sees it";

    // Its shadow falls into the view with a low sun behind the camera; or a lamp behind it throws one ahead.
    sun = Math::Vec3{0.0F, 0.1F, -0.995F};
    frame(0.0F);
    EXPECT_EQ(audience.stats().unseen, 0U);
    sun = Math::Vec3{0.0F, 0.1F, 0.995F};
    frame(0.0F);
    EXPECT_EQ(audience.stats().unseen, 1U);
    const entt::entity lamp = world.create();
    hierarchy.add(lamp, placedAt(-24.0F));
    world.registry().emplace<Scene::Light>(lamp, Scene::Light{.range = 40.0F, .castShadows = true});
    frame(0.0F);
    EXPECT_EQ(audience.stats().unseen, 0U);
    world.registry().get<Scene::Light>(lamp).castShadows = false;
    frame(0.0F);
    EXPECT_EQ(audience.stats().unseen, 1U);

    // Into view in one step, mid-animation: as if it had been posed all along.
    frame(0.2F);
    hierarchy.setLocal(root, placedAt(4.0F));
    frame(0.0F);
    EXPECT_FALSE(animations.turnOf(root));
    const std::vector<std::uint8_t> arrived = image();
    animations.update(0.0F);
    animations.play(root, animator.animation, {.restart = false});
    frame(0.0F, false);
    EXPECT_EQ(differentPixels(arrived, image()), 0U);

    animator.alwaysPosed = true;
    hierarchy.setLocal(root, placedAt(-20.0F));
    frame(0.01F);
    frame(0.01F);
    EXPECT_FALSE(animations.turnOf(root)) << "asked to be posed always";
}

namespace
{
/// @brief The sum of a pixel's colours.
int sumOf(const std::array<std::uint8_t, 4>& pixel)
{
    return pixel[0] + pixel[1] + pixel[2];
}
} // namespace

// #333, T2: under an even sky, the ground is darker where a box stands on it than out in the open; off, it isn't.
TEST_F(GpuSceneTest, OcclusionDarkensCorners)
{
    m_withDeferred = true;
    m_size = 256;
    makeScene(2);
    m_scene->setDeferred(true);
    m_cameraRotation = c_lookingDown;
    m_scene->setLighting({.sunIntensity = 0.0F, .skyColor = {0.4F, 0.4F, 0.4F}, .groundColor = {0.4F, 0.4F, 0.4F}});
    m_scene->setInstances(std::vector<InstanceDesc>{placed({0.0F, -1.5F, 6.0F}, {8.0F, 0.1F, 8.0F}),
                                                    placed({0.0F, c_groundTop + 0.5F, 5.0F}, {1.0F, 1.0F, 1.0F})});
    Math::Frustum frustum{};
    const auto near = pixelOf({0.0F, c_groundTop, 4.4F}, m_size);
    const auto open = pixelOf({2.0F, c_groundTop, 5.0F}, m_size);
    static_cast<void>(runFrame(frustum));
    ASSERT_TRUE(m_scene->drewDeferred());
    EXPECT_NEAR(sumOf(pixelAt(near[0], near[1])), sumOf(pixelAt(open[0], open[1])), 12)
        << "nothing darkens it; only the angle it's seen at differs";
    const int before = sumOf(pixelAt(open[0], open[1]));

    m_scene->setScreenSpace({.occlusion = true});
    static_cast<void>(runFrame(frustum));
    EXPECT_LT(sumOf(pixelAt(near[0], near[1])), before * 9 / 10) << "beside the box";
    EXPECT_NEAR(sumOf(pixelAt(open[0], open[1])), before, before / 25) << "in the open: flat ground hides nothing";

    const int realistic = sumOf(pixelAt(near[0], near[1]));
    m_scene->setScreenSpace({.occlusion = true, .occlusionStrength = 3.0F});
    static_cast<void>(runFrame(frustum));
    EXPECT_LT(sumOf(pixelAt(near[0], near[1])), realistic) << "stronger is darker";

    // Without a pattern left over: neighbours on open ground are alike.
    for (std::uint32_t i = 0; i < 8; ++i)
    {
        EXPECT_NEAR(sumOf(pixelAt(open[0] + i, open[1])), sumOf(pixelAt(open[0], open[1])), 6) << i;
    }
}

namespace
{
/// @brief A red glowing box standing on the ground, 5 m ahead, over a ground of a material.
std::vector<InstanceDesc> glowingBoxOn(std::uint32_t ground, std::uint32_t glowing)
{
    std::vector<InstanceDesc> instances{placed({0.0F, -1.5F, 6.0F}, {8.0F, 0.1F, 8.0F}),
                                        placed({0.0F, c_groundTop + 0.5F, 5.0F}, {1.0F, 1.0F, 1.0F})};
    instances[0].material = ground;
    instances[1].material = glowing;
    return instances;
}
} // namespace

// #333, T3 and T6: a polished floor shows the box standing on it, from the second frame on, also after a resize; a
// rough one doesn't.
TEST_F(GpuSceneTest, ReflectionsShowTheScene)
{
    m_withDeferred = true;
    m_size = 256;
    makeScene(2);
    if (!m_scene->screenReflectionsSupported())
    {
        GTEST_SKIP() << "this GPU's shaders can't read storage textures";
    }
    m_scene->setDeferred(true);
    m_cameraRotation = c_lookingDown;
    m_scene->setLighting({.sunIntensity = 0.0F, .skyColor = {}, .groundColor = {}});
    MaterialDesc mirror{.baseColorFactor = {1.0F, 1.0F, 1.0F, 1.0F}, .metallic = 1.0F, .roughness = 0.05F};
    const Result<std::uint32_t> ground = m_scene->addMaterial(mirror);
    const Result<std::uint32_t> glowing = m_scene->addMaterial(
        {.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F}, .metallic = 0.0F, .emissiveFactor = {0.8F, 0.0F, 0.0F, 1.0F}});
    ASSERT_TRUE(ground && glowing);
    m_scene->setInstances(glowingBoxOn(*ground, *glowing));
    Math::Frustum frustum{};
    const auto red = [this](const Math::Vec3& world)
    {
        const auto at = pixelOf(world, m_size);
        return int{pixelAt(at[0], at[1])[0]};
    };
    const Math::Vec3 before{0.0F, c_groundTop, 4.2F}; // between the camera and the box: mirrors its front
    const Math::Vec3 beside{2.5F, c_groundTop, 4.2F};
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(red(before), 0) << "a black sky, and no reflections";

    m_scene->setScreenSpace({.reflections = true});
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(red(before), 0) << "no picture to reflect yet";
    static_cast<void>(runFrame(frustum));
    const int box = red({0.0F, c_groundTop + 0.5F, 4.5F});
    EXPECT_GT(box, 100);
    EXPECT_NEAR(red(before), box, box / 4) << "the box in the mirror";
    EXPECT_LE(red(beside), 2) << "nothing red to see from there";

    mirror.roughness = 0.9F;
    ASSERT_TRUE(m_scene->setMaterial(*ground, mirror));
    static_cast<void>(runFrame(frustum));
    EXPECT_LE(red(before), 2) << "too rough";
    mirror.roughness = 0.05F;
    ASSERT_TRUE(m_scene->setMaterial(*ground, mirror));

    m_render->device().waitIdle();
    m_render->device().destroy(m_depth);
    m_target.reset();
    m_size = 200;
    makeTarget();
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(red(before), 0) << "the kept picture had another size";
    static_cast<void>(runFrame(frustum));
    EXPECT_NEAR(red(before), box, box / 4);

    m_scene->setScreenSpace({});
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(red(before), 0) << "off again";
}

// #334: a slightly rough floor blurs a reflection's outline as much as its inside, more the farther up the thing is
// that's mirrored; where it touches the floor it stays sharp (owner report: a crisp outline around a blurred cube).
TEST_F(GpuSceneTest, RoughReflectionsHaveSoftOutlines)
{
    m_withDeferred = true;
    m_size = 512;
    makeScene(3);
    if (!m_scene->screenReflectionsSupported())
    {
        GTEST_SKIP() << "this GPU's shaders can't read storage textures";
    }
    m_scene->setDeferred(true);
    m_cameraRotation = c_lookingDown;
    m_scene->setLighting({.sunIntensity = 0.0F, .skyColor = {}, .groundColor = {}});
    const Result<std::uint32_t> ground =
        m_scene->addMaterial({.baseColorFactor = {1.0F, 1.0F, 1.0F, 1.0F}, .metallic = 1.0F, .roughness = 0.28F});
    const Result<std::uint32_t> red = m_scene->addMaterial(
        {.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F}, .metallic = 0.0F, .emissiveFactor = {0.6F, 0.0F, 0.0F, 1.0F}});
    const Result<std::uint32_t> blue = m_scene->addMaterial(
        {.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F}, .metallic = 0.0F, .emissiveFactor = {0.0F, 0.0F, 0.6F, 1.0F}});
    ASSERT_TRUE(ground && red && blue);
    std::vector<InstanceDesc> instances = glowingBoxOn(*ground, *red);
    instances.push_back(placed({0.0F, 0.0F, 8.0F}, {12.0F, 6.0F, 0.1F})); // a wall behind the box
    instances.back().material = *blue;
    m_scene->setInstances(instances);
    m_scene->setScreenSpace({.reflections = true});
    Math::Frustum frustum{};
    static_cast<void>(runFrame(frustum));
    static_cast<void>(runFrame(frustum));

    // The floor that mirrors a height on the box's front, and how fast red ends beside it: the steepest step between
    // two pixels, as a share of the red inside.
    const auto across = [this](float height)
    {
        constexpr float c_eye = -c_groundTop;
        const float z = 4.5F * c_eye / (c_eye + height);
        const auto middle = pixelOf({0.0F, c_groundTop, z}, m_size);
        const auto outside = pixelOf({z / 4.5F, c_groundTop, z}, m_size); // the box ends halfway there
        const auto inside = pixelAt(middle[0], middle[1]);
        EXPECT_GT(int{inside[0]}, 100) << height;
        EXPECT_LT(int{inside[2]}, int{inside[0]} / 5) << "the wall behind the box stays out of its middle: " << height;
        EXPECT_LT(int{pixelAt(outside[0], outside[1])[0]}, int{inside[0]} / 5) << height;
        int steepest = 0;
        for (std::uint32_t x = middle[0]; x < outside[0]; ++x)
        {
            steepest = std::max(steepest, int{pixelAt(x, middle[1])[0]} - int{pixelAt(x + 1, middle[1])[0]});
        }
        return static_cast<float>(steepest) / static_cast<float>(inside[0]);
    };
    EXPECT_GT(across(0.05F), 0.4F) << "sharp where the box stands";
    EXPECT_LT(across(0.7F), 0.25F) << "soft far from the floor";
}

// #333, T4: a clear coat over something rough and black mirrors the scene, with the coat's own normal and roughness.
TEST_F(GpuSceneTest, CoatsReflectTheScene)
{
    m_withDeferred = true;
    m_size = 256;
    makeScene(2);
    if (!m_scene->screenReflectionsSupported())
    {
        GTEST_SKIP() << "this GPU's shaders can't read storage textures";
    }
    m_scene->setDeferred(true);
    m_cameraRotation = c_lookingDown;
    m_scene->setLighting({.sunIntensity = 0.0F, .skyColor = {}, .groundColor = {}});
    MaterialDesc desc{.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F}, .metallic = 0.0F, .roughness = 1.0F};
    const Result<std::uint32_t> ground = m_scene->addMaterial(desc);
    const Result<std::uint32_t> glowing = m_scene->addMaterial(
        {.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F}, .metallic = 0.0F, .emissiveFactor = {1.0F, 0.0F, 0.0F, 1.0F}});
    ASSERT_TRUE(ground && glowing);
    m_scene->setInstances(glowingBoxOn(*ground, *glowing));
    m_scene->setScreenSpace({.reflections = true});
    Math::Frustum frustum{};
    const auto at = pixelOf({0.0F, c_groundTop, 4.2F}, m_size);
    static_cast<void>(runFrame(frustum));
    static_cast<void>(runFrame(frustum));
    EXPECT_LE(int{pixelAt(at[0], at[1])[0]}, 1) << "rough and black";
    desc.clearCoat = 1.0F;
    desc.clearCoatRoughness = 0.02F;
    ASSERT_TRUE(m_scene->setMaterial(*ground, desc));
    static_cast<void>(runFrame(frustum));
    EXPECT_GT(int{pixelAt(at[0], at[1])[0]}, 10) << "the coat mirrors a few percent";
}

// #333, T5: off, the picture is exactly the same and no pass is added; forward shading ignores the settings.
TEST_F(GpuSceneTest, ScreenSpaceOffChangesNothing)
{
    m_withDeferred = true;
    makeScene(2);
    m_scene->setDeferred(true);
    m_cameraRotation = c_lookingDown;
    m_scene->setInstances(glowingBoxOn(1, 2));
    const auto passes = [this]
    {
        return std::ranges::count_if(m_lastPasses,
                                     [](const auto& pass)
                                     {
                                         return pass.first == "Ambient occlusion" || pass.first == "Smooth occlusion" ||
                                                pass.first == "Nearest depth" || pass.first == "Reflections" ||
                                                pass.first == "Blur reflections" || pass.first == "Keep picture";
                                     });
    };
    Math::Frustum frustum{};
    static_cast<void>(runFrame(frustum));
    const std::vector<std::uint8_t> before = image();
    EXPECT_EQ(passes(), 0);
    m_scene->setScreenSpace({.occlusion = true, .reflections = true});
    static_cast<void>(runFrame(frustum));
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(passes(), m_scene->screenReflectionsSupported() ? 6 : 2);
    EXPECT_NE(image(), before);
    m_scene->setDeferred(false);
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(passes(), 0);
    m_scene->setDeferred(true);
    m_scene->setScreenSpace({});
    static_cast<void>(runFrame(frustum));
    EXPECT_EQ(passes(), 0);
    EXPECT_EQ(image(), before);
}

// #333: a scene's settings, with nonsense brought into range; 2D scenes have none.
TEST_F(GpuSceneTest, ScreenSpaceSettingsAreSane)
{
    Scene::Environment environment;
    environment.ambientOcclusion = true;
    environment.screenReflections = true;
    environment.occlusionRadius = -1.0F;
    environment.occlusionStrength = std::numeric_limits<float>::quiet_NaN();
    environment.reflectionRoughness = 7.0F;
    const ScreenSpaceSettings settings = screenSpaceSettings(environment);
    EXPECT_TRUE(settings.occlusion && settings.reflections);
    EXPECT_GT(settings.occlusionRadius, 0.0F);
    EXPECT_FLOAT_EQ(settings.occlusionStrength, 1.0F);
    EXPECT_FLOAT_EQ(settings.reflectionRoughness, 1.0F);
    environment.mode = Scene::SceneMode::TwoD;
    EXPECT_FALSE(screenSpaceSettings(environment).occlusion);
    EXPECT_FALSE(screenSpaceSettings(environment).reflections);
}

namespace
{
/// @brief A dark, empty scene with fog in it: nothing shines but what a test adds.
class FogTest : public GpuSceneTest
{
protected:
    void SetUp() override
    {
        GpuSceneTest::SetUp();
        m_withDeferred = true;
        m_withShadows = true;
        makeScene(16);
        dark();
        const Result<std::uint32_t> quad = m_scene->addMesh(makeQuad());
        ASSERT_TRUE(quad);
        m_quad = *quad;
        m_glowing = material({.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F},
                              .metallic = 0.0F,
                              .emissiveFactor = {0.4F, 0.4F, 0.4F, 1.0F},
                              .specular = 0.0F});
    }

    /// @brief No sun and no sky.
    void dark()
    {
        m_scene->setLighting(
            {.sunIntensity = 0.0F, .skyColor = {0.0F, 0.0F, 0.0F, 1.0F}, .groundColor = {0.0F, 0.0F, 0.0F, 1.0F}});
    }

    /// @brief Adds a material.
    std::uint32_t material(const MaterialDesc& desc)
    {
        return m_scene->addMaterial(desc).value_or(0);
    }

    /// @brief A wall across the whole view, some metres ahead.
    [[nodiscard]] InstanceDesc wall(float distance, std::uint32_t of) const
    {
        Math::Transform transform = at({0.0F, 0.0F, distance});
        transform.scale = {4.0F * distance, 4.0F * distance, 1.0F};
        return instanceOf(transform, m_quad, of);
    }

    /// @brief Draws instances in fog that no earlier frame has left anything of.
    std::array<std::uint8_t, 4> draw(const FogSettings& fog, const std::vector<InstanceDesc>& instances = {},
                                     int frames = 1)
    {
        m_scene->setInstances(instances);
        Math::Frustum frustum{};
        m_scene->setFog({});
        (void)runFrame(frustum);
        m_scene->setFog(fog);
        for (int i = 0; i < frames; ++i)
        {
            (void)runFrame(frustum);
        }
        return pixelAt(c_size / 2, c_size / 2);
    }

    /// @brief How many passes of a name the last frame had.
    [[nodiscard]] std::ptrdiff_t passes(std::string_view name) const
    {
        return std::ranges::count(m_lastPasses, name, &std::pair<std::string, bool>::first);
    }

    /// @brief The largest difference between two pictures, in a channel.
    static int difference(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b)
    {
        int most = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
        {
            most = std::max(most, std::abs(int{a[i]} - int{b[i]}));
        }
        return most;
    }

    std::uint32_t m_quad = 0;    ///< makeQuad().
    std::uint32_t m_glowing = 0; ///< A grey glow, whatever the light.
};
} // namespace

// #337, T1: the farther something is, the less of it comes through, in both shading paths, with and without the grid.
TEST_F(FogTest, HidesWhatIsFar)
{
    for (const bool deferred : {false, true})
    {
        for (const bool shafts : {false, true})
        {
            SCOPED_TRACE(std::string{deferred ? "deferred" : "forward"} + (shafts ? ", grid" : ", formula"));
            m_scene->setDeferred(deferred);
            const FogSettings fog{.enabled = true, .density = 0.1F, .shafts = shafts};
            const int bare = brightness(draw({}, {wall(3.0F, m_glowing)}));
            const int near = brightness(draw(fog, {wall(3.0F, m_glowing)}));
            EXPECT_EQ(passes("Fog"), 1);
            EXPECT_EQ(passes("Light the fog"), shafts ? 1 : 0);
            const int far = brightness(draw(fog, {wall(20.0F, m_glowing)}));
            EXPECT_LT(near, bare - 10);
            EXPECT_LT(far, near - 60);
            EXPECT_GT(far, 0);
        }
    }
}

// #337, T2: fog lies up to a height and thins out above it: looking down one sees more of it than looking up.
TEST_F(FogTest, LiesLow)
{
    for (const bool shafts : {false, true})
    {
        SCOPED_TRACE(shafts ? "grid" : "formula");
        const FogSettings fog{.enabled = true,
                              .glow = {0.3F, 0.3F, 0.3F, 1.0F},
                              .density = 0.2F,
                              .height = -1.0F,
                              .falloff = 2.0F,
                              .shafts = shafts};
        (void)draw(fog);
        const int above = brightness(pixelAt(c_size / 2, 4));
        const int below = brightness(pixelAt(c_size / 2, c_size - 5));
        EXPECT_GT(below, above + 100);
    }
}

// #337, T3: a lamp's beam shows in the air, as brightly as its strength in fog says.
TEST_F(FogTest, LampShinesInIt)
{
    LightDesc lamp{.spot = true,
                   .position = {0.0F, 3.0F, 6.0F},
                   .direction = {0.0F, -1.0F, 0.0F},
                   .intensity = 1000.0F,
                   .range = 10.0F,
                   .innerAngle = 0.15F,
                   .outerAngle = 0.2F};
    const FogSettings fog{.enabled = true, .density = 0.05F, .distance = 16.0F};
    for (const float strength : {1.0F, 0.0F})
    {
        lamp.fogStrength = strength;
        m_scene->setLights(std::vector<LightDesc>{lamp});
        const int beam = brightness(draw(fog));
        const int beside = brightness(pixelAt(4, c_size / 2));
        EXPECT_LT(beside, 6);
        if (strength > 0.0F)
        {
            EXPECT_GT(beam, 60);
        }
        else
        {
            EXPECT_LT(beam, 6);
        }
    }
}

// #337, T4: what keeps the sun off the ground keeps it off the air too, so shadows show as shafts.
TEST_F(FogTest, ShadowsCutShafts)
{
    m_scene->setLighting({.sunDirection = {0.0F, 1.0F, 0.0F},
                          .sunIntensity = 6.0F,
                          .skyColor = {0.0F, 0.0F, 0.0F, 1.0F},
                          .groundColor = {0.0F, 0.0F, 0.0F, 1.0F}});
    m_scene->setShadows({.cascades = {.count = 4, .resolution = 1024}, .maxDistance = 40.0F});
    const FogSettings fog{.enabled = true, .density = 0.1F, .distance = 30.0F};
    const std::vector<InstanceDesc> roof{placed({10.0F, 6.0F, 10.0F}, {20.0F, 0.2F, 18.0F})}; // over the right half
    for (const int frames : {1, 12})
    {
        SCOPED_TRACE(frames);
        (void)draw(fog, roof, frames);
        const int open = brightness(pixelAt(c_size / 4, c_size / 2));
        const int covered = brightness(pixelAt(c_size * 3 / 4, c_size / 2));
        EXPECT_GT(open, 60);
        EXPECT_LT(covered * 10, open * 7);
    }
}

// #337, T5: where there's nothing to tell them apart (no lamps or shadows), the grid and the formula that goes on
// behind it show the same fog, for perspective and orthographic cameras.
TEST_F(FogTest, GridAndFormulaAgree)
{
    m_cameraPosition = {5.0F, 1.0F, -3.0F};
    m_cameraRotation = Math::lookRotation({0.3F, -0.2F, 1.0F});
    for (const bool orthographic : {false, true})
    {
        SCOPED_TRACE(orthographic ? "orthographic" : "perspective");
        m_lens.type = orthographic ? Math::ProjectionType::Orthographic : Math::ProjectionType::Perspective;
        m_scene->setLighting({.sunDirection = {0.2F, 0.3F, 0.9F}});
        FogSettings fog{.enabled = true, .density = 0.08F, .height = 0.0F, .falloff = 0.3F, .shafts = false};
        (void)draw(fog);
        const std::vector<std::uint8_t> formula = image();
        EXPECT_GT(brightness(pixelAt(c_size / 2, c_size / 2)), 60);
        for (const float distance : {8.0F, 64.0F})
        {
            fog.shafts = true;
            fog.distance = distance;
            (void)draw(fog);
            EXPECT_LE(difference(formula, image()), 6) << distance;
        }
    }
}

// #337, T6: what's drawn after the fog, blended surfaces and glass, sits in it like everything else.
TEST_F(FogTest, BlendedSurfacesFade)
{
    const FogSettings fog{.enabled = true, .glow = {0.3F, 0.2F, 0.1F, 1.0F}, .density = 0.1F};
    MaterialDesc desc{.baseColorFactor = {0.0F, 0.0F, 0.0F, 1.0F}, .metallic = 0.0F, .specular = 0.0F};
    const std::uint32_t solid = material(desc);
    desc.blend = true;
    const std::uint32_t blended = material(desc);
    const std::uint32_t glass = material({.metallic = 0.0F, .roughness = 0.0F, .specular = 0.0F, .transmission = 1.0F});
    for (const bool deferred : {false, true})
    {
        SCOPED_TRACE(deferred ? "deferred" : "forward");
        m_scene->setDeferred(deferred);
        const std::array<std::uint8_t, 4> expected = draw(fog, {wall(5.0F, solid)});
        ASSERT_GT(brightness(expected), 40);
        const std::array<std::uint8_t, 4> seen = draw(fog, {wall(9.0F, m_glowing), wall(5.0F, blended)});
        const std::array<std::uint8_t, 4> bare = draw(fog, {wall(9.0F, m_glowing)});
        const std::array<std::uint8_t, 4> through = draw(fog, {wall(9.0F, m_glowing), wall(5.0F, glass)});
        for (std::size_t i = 0; i < 3; ++i)
        {
            EXPECT_NEAR(seen[i], expected[i], 3);
            EXPECT_NEAR(through[i], bare[i], 4) << "clear glass changes nothing";
        }
    }
}

// #337, T7: off, or with no density, there's no pass and nothing of it is left.
TEST_F(FogTest, OffChangesNothing)
{
    Math::Frustum frustum{};
    m_scene->setInstances(std::vector<InstanceDesc>{wall(5.0F, m_glowing)});
    (void)runFrame(frustum);
    const std::vector<std::uint8_t> before = image();
    (void)draw({.enabled = true, .density = 0.2F}, {wall(5.0F, m_glowing)}, 3);
    EXPECT_GT(difference(before, image()), 20);
    m_scene->setFog({.enabled = true, .density = 0.0F});
    (void)runFrame(frustum);
    EXPECT_EQ(passes("Fog"), 0);
    EXPECT_EQ(image(), before);
}

// #337, T8: how much of the empty sky it covers is a setting, and so a space scene keeps its stars.
TEST_F(FogTest, SkyCoverage)
{
    m_clear = {0.0F, 0.0F, 1.0F, 1.0F};
    FogSettings fog{.enabled = true, .glow = {1.0F, 0.0F, 0.0F, 1.0F}, .density = 0.05F, .sky = 0.0F};
    const std::array<std::uint8_t, 4> bare = draw({});
    EXPECT_EQ(draw(fog), bare);
    fog.sky = 1.0F;
    const std::array<std::uint8_t, 4> covered = draw(fog);
    EXPECT_GT(covered[0], 200);
    EXPECT_LT(covered[2], 10);
}

// Whoever draws may leave the frame's size out (the golden tests do).
TEST_F(FogTest, NeedsNoViewportSize)
{
    const FogSettings fog{
        .enabled = true, .glow = {0.2F, 0.2F, 0.2F, 1.0F}, .density = 0.1F, .height = -0.5F, .falloff = 1.0F};
    (void)draw(fog, {wall(6.0F, m_glowing)});
    const std::vector<std::uint8_t> with = image();
    m_withViewport = false;
    (void)draw(fog, {wall(6.0F, m_glowing)});
    EXPECT_LE(difference(with, image()), 1);
}

// The average over frames follows the camera: after it has moved, the fog is what a fresh start shows.
TEST_F(FogTest, FollowsTheCamera)
{
    const FogSettings fog{
        .enabled = true, .glow = {0.3F, 0.3F, 0.3F, 1.0F}, .density = 0.2F, .height = -1.0F, .falloff = 1.0F};
    (void)draw(fog, {}, 4);
    Math::Frustum frustum{};
    for (int i = 1; i <= 8; ++i)
    {
        m_cameraPosition = {0.0F, 0.1F * static_cast<float>(i), 0.0F};
        m_cameraRotation = Math::fromAxisAngle({1.0F, 0.0F, 0.0F}, 0.02F * static_cast<float>(i));
        (void)runFrame(frustum);
    }
    const std::vector<std::uint8_t> moved = image();
    (void)draw(fog);
    EXPECT_LE(difference(moved, image()), 8);
}

// #337, T12: the sun outside a closed room doesn't light the air in it, though the grid's cells reach through its
// walls.
TEST_F(FogTest, WallsKeepTheSunOut)
{
    m_scene->setLighting({.sunDirection = {0.5F, 0.6F, 0.4F},
                          .sunIntensity = 100.0F,
                          .skyColor = {0.0F, 0.0F, 0.0F, 1.0F},
                          .groundColor = {0.0F, 0.0F, 0.0F, 1.0F}});
    m_scene->setShadows({.cascades = {.count = 4, .resolution = 2048}, .maxDistance = 40.0F});
    const std::vector<InstanceDesc> room{
        placed({-3.0F, 0.0F, 8.0F}, {0.3F, 6.3F, 24.0F}), placed({3.0F, 0.0F, 8.0F}, {0.3F, 6.3F, 24.0F}),
        placed({0.0F, -3.0F, 8.0F}, {6.3F, 0.3F, 24.0F}), placed({0.0F, 3.0F, 8.0F}, {6.3F, 0.3F, 24.0F}),
        placed({0.0F, 0.0F, -4.0F}, {6.3F, 6.3F, 0.3F}),  placed({0.0F, 0.0F, 20.0F}, {6.3F, 6.3F, 0.3F})};
    (void)draw({}, room);
    const std::vector<std::uint8_t> bare = image();
    (void)draw({.enabled = true, .density = 0.1F, .distance = 36.0F}, room, 16);
    EXPECT_LE(difference(bare, image()), 4);
}

// #337, T9: a scene's settings, with nonsense brought into range; 2D scenes have none.
TEST(FogSettingsTest, AreSane)
{
    Scene::Environment environment;
    EXPECT_FALSE(fogSettings(environment).enabled);
    environment.fog = true;
    environment.fogDensity = -1.0F;
    environment.fogAnisotropy = 1.0F; // a division by zero looking into the light
    environment.fogDistance = 0.0F;
    environment.fogFalloff = std::numeric_limits<float>::quiet_NaN();
    environment.fogSky = 3.0F;
    const FogSettings settings = fogSettings(environment);
    EXPECT_TRUE(settings.enabled && settings.shafts);
    EXPECT_FLOAT_EQ(settings.density, 0.0F);
    EXPECT_FLOAT_EQ(settings.anisotropy, 0.9F);
    EXPECT_FLOAT_EQ(settings.distance, 1.0F);
    EXPECT_FLOAT_EQ(settings.falloff, 0.0F);
    EXPECT_FLOAT_EQ(settings.sky, 1.0F);
    environment.mode = Scene::SceneMode::TwoD;
    EXPECT_FALSE(fogSettings(environment).enabled);
}
namespace
{
/// @brief A scene with nebulas (#360).
class NebulaTest : public GpuSceneTest
{
protected:
    static void SetUpTestSuite()
    {
        s_noise = std::make_unique<Effects::NebulaNoise>(nullptr);
    }

    static void TearDownTestSuite()
    {
        s_noise.reset();
    }

    void SetUp() override
    {
        GpuSceneTest::SetUp();
        makeScene(8);
        const Result<AssetId> shader = Uuid::parse("01a1b5e2-3c2d-8000-80a4-7b19d2e6c06e")
                                           .and_then([](const Uuid& u) { return AssetId::fromUuid(u); });
        ASSERT_TRUE(shader);
        m_pass = std::make_unique<NebulaPass>(*m_render, *m_library, *shader, OffscreenTarget::format(), m_log);
        m_scene->setNebulas(m_pass.get());
        m_scene->setLighting({.sunDirection = {0.4F, 0.8F, -0.6F},
                              .sunIntensity = 0.0F,
                              .skyColor = {0.0F, 0.0F, 0.0F, 1.0F},
                              .groundColor = {0.0F, 0.0F, 0.0F, 1.0F}});
        m_lens.farZ = 2000.0F;
    }

    void TearDown() override
    {
        m_scene->setNebulas(nullptr);
        m_pass.reset();
        GpuSceneTest::TearDown();
    }

    /// @brief A cloud without gaps that only takes light away.
    static Effects::Nebula dark(float size, float visibility)
    {
        return {.size = {size, size, size},
                .visibility = visibility,
                .coverage = 1.0F,
                .detail = 0.0F,
                .color = {0.0F, 0.0F, 0.0F, 1.0F},
                .colorDeep = {0.0F, 0.0F, 0.0F, 1.0F},
                .glowStrength = 0.0F,
                .sunlight = 0.0F};
    }

    static Effects::NebulaVolume at(const Effects::Nebula& nebula, const Math::Vec3& position)
    {
        Math::Transform transform;
        transform.position = position;
        Effects::NebulaVolume volume =
            Effects::placeNebula(nebula, Math::toMat4(transform), 0.0).value_or(Effects::NebulaVolume{});
        volume.key = 7;
        return volume;
    }

    /// @brief Draws until the average has settled.
    std::vector<std::uint8_t> draw(const std::vector<Effects::NebulaVolume>& volumes, int frames = 40)
    {
        m_pass->setVolumes(volumes, s_noise.get());
        Math::Frustum frustum{};
        for (int i = 0; i < frames; ++i)
        {
            (void)runFrame(frustum);
        }
        return image();
    }

    /// @brief The mean of a channel over the picture.
    static float mean(const std::vector<std::uint8_t>& picture, std::size_t channel)
    {
        float sum = 0.0F;
        for (std::size_t i = channel; i < picture.size(); i += 4)
        {
            sum += static_cast<float>(picture[i]);
        }
        return sum / static_cast<float>(picture.size() / 4);
    }

    std::unique_ptr<NebulaPass> m_pass;
    // GLOBAL: made once for the suite: it takes a good part of a second in Debug. Only read.
    static inline std::unique_ptr<const Effects::NebulaNoise> s_noise;
};
} // namespace

// #360 T5: a cloud covers what's behind it, not what's in front, and leaves the rest of the picture alone.
TEST_F(NebulaTest, CoversWhatIsBehind)
{
    m_clear = {1.0F, 1.0F, 1.0F, 1.0F};
    m_scene->setLighting({.sunDirection = {0.0F, 0.0F, -1.0F}});
    const auto pixel = [](const std::vector<std::uint8_t>& picture, std::uint32_t x, std::uint32_t y)
    {
        return static_cast<int>(picture[(std::size_t{y} * c_size + x) * 4 + 1]);
    };
    const std::vector clouds{at(dark(60.0F, 5.0F), {0.0F, 0.0F, 100.0F})};
    for (const bool front : {true, false})
    {
        m_scene->setInstances(std::vector<InstanceDesc>{front ? placed({0.0F, 0.0F, 5.0F}, {1.0F, 1.0F, 1.0F})
                                                              : placed({0.0F, 0.0F, 300.0F}, {60.0F, 60.0F, 60.0F})});
        const std::vector<std::uint8_t> bare = draw({}, 1);
        const std::vector<std::uint8_t> clouded = draw(clouds);
        const int before = pixel(bare, c_size / 2, c_size / 2);
        const int after = pixel(clouded, c_size / 2, c_size / 2);
        ASSERT_GT(before, 60);
        if (front)
        {
            EXPECT_NEAR(after, before, 2) << "a cube before the cloud";
        }
        else
        {
            EXPECT_LT(after, before / 3) << "a cube behind it";
        }
        EXPECT_NEAR(pixel(clouded, 2, 2), 255, 1) << "beside the cloud";
    }
}

// From inside there's cloud whichever way one looks, and it doesn't stop at the near plane.
TEST_F(NebulaTest, SurroundsACameraInside)
{
    Effects::Nebula glowing = dark(600.0F, 40.0F);
    glowing.glow = {1.0F, 0.0F, 0.0F, 1.0F};
    glowing.glowStrength = 1.0F;
    const std::vector clouds{at(glowing, {})};
    for (int turn = 0; turn < 4; ++turn)
    {
        m_cameraRotation = Math::fromEuler({0.3F, static_cast<float>(turn) * 1.5708F, 0.0F});
        const std::vector<std::uint8_t> picture = draw(clouds, 20);
        EXPECT_GT(mean(picture, 0), 40.0F) << turn;
        EXPECT_LT(mean(picture, 2), 2.0F) << turn;
    }
}

// The picture and the scripts agree about what's hidden: nebulaVisibility() is what one sees.
TEST_F(NebulaTest, LooksAsThickAsTheCpuSays)
{
    m_clear = {1.0F, 1.0F, 1.0F, 1.0F};
    Effects::Nebula cloud = dark(160.0F, 40.0F);
    cloud.coverage = 0.6F;
    cloud.puffSize = 80.0F;
    cloud.detail = 0.0F;
    const std::vector clouds{at(cloud, {0.0F, 0.0F, 150.0F})};
    const std::vector<std::uint8_t> picture = draw(clouds, 80);
    const float half = std::tan(m_lens.verticalFov * 0.5F);
    float error = 0.0F;
    float darkest = 1.0F;
    int count = 0;
    for (std::uint32_t y = 4; y < c_size; y += 8)
    {
        for (std::uint32_t x = 4; x < c_size; x += 8)
        {
            const auto across = [half](std::uint32_t i)
            {
                return ((static_cast<float>(i) + 0.5F) / static_cast<float>(c_size) * 2.0F - 1.0F) * half;
            };
            const Math::Vec3 end{across(x) * 300.0F, -across(y) * 300.0F, 300.0F};
            const float expected = Effects::nebulaVisibility(*s_noise, clouds, {}, end);
            const float seen = static_cast<float>(picture[(std::size_t{y} * c_size + x) * 4 + 1]) / 255.0F;
            error += std::abs(expected - seen);
            darkest = std::min(darkest, expected);
            ++count;
        }
    }
    EXPECT_LT(darkest, 0.3F);
    EXPECT_LT(error / static_cast<float>(count), 0.06F);
}

// A flash inside lights the cloud around it, and is gone with its light.
TEST_F(NebulaTest, FlashesLightIt)
{
    Effects::Nebula cloud = dark(200.0F, 60.0F);
    cloud.color = {1.0F, 1.0F, 1.0F, 1.0F};
    cloud.colorDeep = {1.0F, 1.0F, 1.0F, 1.0F};
    const std::vector clouds{at(cloud, {0.0F, 0.0F, 150.0F})};
    const float before = mean(draw(clouds), 1);
    m_scene->setLights(
        std::vector<LightDesc>{{.position = {0.0F, 0.0F, 120.0F}, .intensity = 20'000.0F, .range = 150.0F, .key = 5}});
    const float lit = mean(draw(clouds), 1);
    m_scene->setLights({});
    const float after = mean(draw(clouds), 1);
    EXPECT_LT(before, 2.0F);
    EXPECT_GT(lit, before + 15.0F);
    EXPECT_LT(after, 3.0F);
}

// A see-through surface inside the cloud is dimmed by what's in front of it, one before the cloud isn't.
TEST_F(NebulaTest, DimsSeeThroughSurfaces)
{
    const Result<std::uint32_t> glow = m_scene->addMaterial(
        {.baseColorFactor = {0.0F, 0.0F, 0.0F, 0.5F}, .emissiveFactor = {0.0F, 1.0F, 0.0F, 1.0F}, .blend = true});
    ASSERT_TRUE(glow);
    const std::vector clouds{at(dark(100.0F, 8.0F), {0.0F, 0.0F, 100.0F})};
    const auto green = [this, &glow](float distance, const std::vector<Effects::NebulaVolume>& volumes)
    {
        InstanceDesc pane = placed({0.0F, 0.0F, distance}, {40.0F, 40.0F, 0.1F});
        pane.material = *glow;
        m_scene->setInstances(std::vector<InstanceDesc>{pane});
        const std::vector<std::uint8_t> picture = draw(volumes);
        return static_cast<int>(picture[(std::size_t{c_size / 2} * c_size + c_size / 2) * 4 + 1]);
    };
    const int bare = green(100.0F, {});
    ASSERT_GT(bare, 80);
    EXPECT_NEAR(green(30.0F, clouds), green(30.0F, {}), 4);
    EXPECT_LT(green(100.0F, clouds), bare / 3) << "in its middle";
    EXPECT_LT(green(180.0F, clouds), bare / 6) << "behind it";
}

// #372: the editor's two viewports are views of one frame. When both are the first to see a nebula, the noise texture's
// copy, recorded by the first view's pass, must still have its buffer after the second view added its own.
TEST_F(NebulaTest, TwoViewsSeeTheFirstNebula)
{
    m_clear = {1.0F, 1.0F, 1.0F, 1.0F};
    const Result<ViewId> second = m_scene->addView();
    ASSERT_TRUE(second) << second.error().message;
    Rhi::IRhiDevice& device = m_render->device();
    Result<std::unique_ptr<OffscreenTarget>> target = OffscreenTarget::create(device, c_size, c_size);
    ASSERT_TRUE(target) << target.error().message;
    Result<Rhi::TextureHandle> depth = device.createTexture(
        {.width = c_size, .height = c_size, .format = Rhi::RhiFormat::D32Float, .renderTarget = true, .name = "Depth"});
    ASSERT_TRUE(depth) << depth.error().message;

    m_pass->setVolumes(std::vector{at(dark(100.0F, 20.0F), {0.0F, 0.0F, 100.0F})}, s_noise.get());
    ASSERT_TRUE(device.beginFrame());
    const std::uint32_t slot = device.frameSlot();
    const Math::CameraMatrices matrices = Math::cameraMatrices(Math::Transform{}, m_lens, 1.0F);
    Shader::FrameConstants frame{};
    frame.view = matrices.view;
    frame.projection = matrices.projection;
    frame.viewProjection = matrices.viewProjection;
    for (const ViewId view : {c_mainView, *second})
    {
        m_scene->setView(slot, frame, Math::frustumFromCamera(matrices), view);
    }
    RenderGraph graph;
    static_cast<void>(m_scene->addPasses(graph, slot, nullptr, m_target->texture(), m_depth, m_clear));
    static_cast<void>(m_scene->addPasses(graph, slot, nullptr, (*target)->texture(), *depth, m_clear, *second));
    graph.compile();
    Result<std::vector<Rhi::IRhiCommandList*>> lists = graph.execute(device, m_jobs);
    ASSERT_TRUE(lists) << lists.error().message;
    m_scene->endFrame(graph);
    Result<Rhi::IRhiCommandList*> last = device.commandList(0);
    ASSERT_TRUE(last);
    lists->push_back(*last);
    for (OffscreenTarget* picture : {m_target.get(), target->get()})
    {
        (*last)->barrier(picture->texture(), Rhi::ResourceState::ColorTarget, Rhi::ResourceState::CopySource);
        picture->copyToCpu(**last);
    }
    ASSERT_TRUE(device.endFrame(*lists));
    device.waitIdle();

    for (const OffscreenTarget* picture : {m_target.get(), target->get()})
    {
        std::vector<std::uint8_t> pixels(picture->pixels().size());
        std::memcpy(pixels.data(), picture->pixels().data(), pixels.size());
        EXPECT_LT(mean(pixels, 1), 240.0F) << "the cloud darkens the white background in both views";
    }
    m_scene->removeView(*second);
    device.destroy(*depth);
}

// A device made anew draws the same cloud.
TEST_F(NebulaTest, SurvivesASwitchOfDevices)
{
    m_clear = {1.0F, 1.0F, 1.0F, 1.0F};
    const std::vector clouds{at(dark(100.0F, 20.0F), {0.0F, 0.0F, 100.0F})};
    const std::vector<std::uint8_t> before = draw(clouds);
    ASSERT_LT(mean(before, 1), 240.0F);
    m_render->device().waitIdle();
    m_render->device().destroy(m_depth);
    m_target.reset();
    ASSERT_TRUE(m_render->swapTo(Rhi::c_testBackend));
    makeTarget();
    const std::vector<std::uint8_t> after = draw(clouds);
    EXPECT_NEAR(mean(before, 1), mean(after, 1), 1.0F);
}

// Drawn into several samples per pixel (#376) the cloud is the same, and a device made anew builds everything again.
TEST_F(NebulaTest, DrawsIntoSeveralSamples)
{
    if (m_render->device().adapter().maxSamples < 4)
    {
        GTEST_SKIP() << "This GPU has no targets with 4 samples";
    }
    m_clear = {1.0F, 1.0F, 1.0F, 1.0F};
    const std::vector clouds{at(dark(100.0F, 20.0F), {0.0F, 0.0F, 100.0F})};
    const float plain = mean(draw(clouds), 1);
    ASSERT_LT(plain, 240.0F);
    m_scene->setSamples(4);
    EXPECT_NEAR(mean(draw(clouds), 1), plain, 1.5F);
    EXPECT_EQ(m_scene->drawnSamples(), 4U) << m_scene->samplesError();
    m_render->device().waitIdle();
    m_render->device().destroy(m_depth);
    m_target.reset();
    ASSERT_TRUE(m_render->swapTo(Rhi::c_testBackend));
    makeTarget();
    EXPECT_NEAR(mean(draw(clouds), 1), plain, 1.5F);
    EXPECT_EQ(m_scene->drawnSamples(), 4U) << m_scene->samplesError();
}

// ---- swarms (#366): meshes placed by a project's compute shader -----------------------------------------------------

namespace
{
/// @brief A scene with a compute program that puts four cubes at x = -3, -1, 1 and 3, `row` high and 8 m away, and
///        leaves the fourth out when `three` is set.
class SwarmTest : public RayShadowTest
{
protected:
    static constexpr std::string_view c_program = R"(
[[buffer]]
name = "cubes"
stride = 32
count = 4
[[value]]
name = "row"
[[value]]
name = "three"
type = "int"
[[step]]
entry = "csPlace"
over = "cubes"
[draw]
buffer = "cubes"
)";
    static constexpr std::string_view c_shader = R"(
[numthreads(4, 1, 1)]
void csPlace(uint3 id : SV_DispatchThreadID)
{
    Instance cube;
    cube.position = inputs().origin + float3(id.x * 2.0 - 3.0, inputs().row, 0.0);
    cube.scale = id.x == 3 && inputs().three != 0 ? 0.0 : 1.0;
    cube.rotation = float4(0, 0, 0, 1);
    cubes.write(id.x, cube);
}
)";

    void makeSwarm(std::uint32_t capacity, const Math::Vec3& origin = {0.0F, 0.0F, 8.0F})
    {
        makeScene(capacity);
        addSwarm(origin);
    }

    void addSwarm(const Math::Vec3& origin)
    {
        m_project = std::make_unique<ComputeTestProject>(m_files, m_assets, m_jobs, m_log);
        m_compute = std::make_unique<ComputePass>(*m_render, m_log);
        m_scene->setSwarmSource(m_compute.get());
        m_runs = {
            {.key = 1, .source = m_project->compile("Cubes", c_program, c_shader), .origin = origin, .values = {}}};
        ASSERT_NE(m_runs[0].source.program, nullptr);
        Math::Transform half;
        half.scale = {0.5F, 0.5F, 0.5F}; // the mesh's own size comes before each element's
        m_swarm = {.key = 1,
                   .count = 4,
                   .material = 1,
                   .local = Math::toMat4(half),
                   .bounds = {.center = origin, .radius = 4.0F}};
        set(0.0F);
    }

    void set(float row, int three = 0)
    {
        m_runs[0].values =
            Effects::packComputeValues(*m_runs[0].source.program, {},
                                       {{"row", {static_cast<double>(row)}}, {"three", {static_cast<double>(three)}}});
    }

    /// @brief A frame with the swarm, a little later.
    std::uint32_t swarmFrame(std::size_t swarms = 1)
    {
        m_runs[0].time += 0.01;
        m_scene->setSwarms(std::span{&m_swarm, swarms});
        Math::Frustum frustum{};
        return runFrame(frustum);
    }

    /// @brief Whether there's a cube at a place of the picture.
    [[nodiscard]] bool cubeAt(const Math::Vec3& world) const
    {
        const auto at = pixelOf(world, m_size, false);
        const auto pixel = pixelAt(at[0], at[1]);
        return pixel[0] + pixel[1] + pixel[2] > 0;
    }

    std::unique_ptr<ComputeTestProject> m_project;
    SwarmDesc m_swarm;
};
} // namespace

// T10: cubes show where the buffer says, in both draw paths, and nowhere else.
TEST_F(SwarmTest, SwarmIsDrawnWhereTheBufferSays)
{
    makeSwarm(1024);
    m_scene->setInstances({});
    m_scene->setMeshlets(false);
    EXPECT_EQ(swarmFrame(), 4U);
    for (const float x : {-3.0F, -1.0F, 1.0F, 3.0F})
    {
        EXPECT_TRUE(cubeAt({x, 0.0F, 7.75F})) << x;
        EXPECT_FALSE(cubeAt({x + 0.6F, 0.0F, 7.75F})) << "half a metre wide, at " << x;
    }
    const std::vector<std::uint8_t> placed = image();
    set(2.0F, 1);
    EXPECT_EQ(swarmFrame(), 3U) << "one has no size";
    EXPECT_TRUE(cubeAt({-3.0F, 2.0F, 7.75F}));
    EXPECT_FALSE(cubeAt({-3.0F, 0.0F, 7.75F}));
    EXPECT_FALSE(cubeAt({3.0F, 2.0F, 7.75F}));

    if (m_scene->meshletsAvailable())
    {
        m_scene->setMeshlets(true);
        set(0.0F);
        EXPECT_GT(swarmFrame(), 0U);
        EXPECT_EQ(differentPixels(placed, image()), 0U) << "the same picture through mesh shaders";
        m_scene->setMeshlets(false);
    }
    // The program is gone, and then the swarm: nothing is left behind.
    m_runs.clear();
    m_scene->setSwarms(std::span{&m_swarm, 1});
    Math::Frustum frustum{};
    EXPECT_EQ(runFrame(frustum), 0U);
    m_scene->setSwarms({});
    EXPECT_EQ(runFrame(frustum), 0U);
}

// T11: instances that come and go below a swarm neither show in it nor disturb it, and a full scene leaves it out.
TEST_F(SwarmTest, SwarmStaysAsInstancesComeAndGo)
{
    makeSwarm(700);
    std::vector<InstanceDesc> instances(10, instanceAt({0.0F, 3.0F, 8.0F}));
    m_scene->setInstances(instances);
    EXPECT_EQ(swarmFrame(), 14U);
    std::optional<std::uint32_t> first;
    for (std::uint32_t slot = 0; slot < 700 && !first; ++slot)
    {
        if (m_scene->swarmAt(slot))
        {
            first = slot;
        }
    }
    ASSERT_TRUE(first);
    EXPECT_GE(*first, 10U);
    EXPECT_EQ(m_scene->swarmAt(*first + 3), 0U);
    EXPECT_FALSE(m_scene->swarmAt(*first + 4));
    instances.resize(3);
    m_scene->setInstances(instances);
    EXPECT_EQ(swarmFrame(), 7U) << "the seven that went aren't drawn from their old slots";
    instances.resize(100, instanceAt({0.0F, 3.0F, 8.0F}));
    m_scene->setInstances(instances);
    EXPECT_EQ(swarmFrame(), 104U);
    EXPECT_EQ(m_scene->swarmAt(*first), 0U) << "in the same slots";
    instances.resize(690, instanceAt({0.0F, 3.0F, 8.0F}));
    m_scene->setInstances(instances);
    EXPECT_EQ(swarmFrame(), 694U) << "moved up against them";
    instances.resize(699, instanceAt({0.0F, 3.0F, 8.0F}));
    m_scene->setInstances(instances);
    EXPECT_EQ(swarmFrame(), 699U) << "no room";
    instances.resize(2);
    m_scene->setInstances(instances);
    EXPECT_EQ(swarmFrame(), 6U) << "and back";
}

// Swarms cast shadows that follow them, through the sun's maps and through rays.
TEST_F(SwarmTest, SwarmCastsShadows)
{
    makeRayScene(1024);
    if (IsSkipped() || HasFatalFailure())
    {
        return;
    }
    addSwarm({0.0F, 0.0F, 6.0F});
    m_scene->setInstances(std::vector{ground()});
    for (const bool rays : {false, true})
    {
        m_scene->setRayShadows(rays);
        set(0.0F);
        for (int i = 0; i < 12; ++i)
        {
            static_cast<void>(swarmFrame());
        }
        // The sun is a little in front of overhead, so the shadow falls just behind each cube.
        const int shadow = brightnessAt({-1.0F, -1.4F, 5.8F});
        const int lit = brightnessAt({0.0F, -1.4F, 5.8F});
        EXPECT_LT(shadow * 2, lit) << (rays ? "rays" : "maps");
    }
}
} // namespace Meow2::Renderer
