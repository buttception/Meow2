/// @file
/// @brief RHI tests that run real shaders on a real GPU with no window: resources, the heap, pipelines and the pipeline
///        cache (`MEOW2_GPU_TESTS=ON`). Results are read back and checked pixel by pixel.

#include "Graphics/Rhi/RhiTestBackend.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Shader/ShaderAsset.h>
#include <Meow2/Assets/Shader/ShaderHotReload.h>
#include <Meow2/Assets/Texture/CookedTexture.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Platform.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Rhi/IRhiDevice.h>
#include <Meow2/Graphics/Shader/BindlessLayout.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Packing.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Meow2::Rhi
{
namespace
{
namespace fs = std::filesystem;

constexpr std::string_view c_triangleShader = "01a1b5e2-3c10-8000-80a4-7b19d2e6c051";
constexpr std::string_view c_textureShader = "01a1b5e2-3c11-8000-80a4-7b19d2e6c052";
constexpr std::string_view c_probeShader = "01a1b158-0216-8000-808e-12fd3223a2ac";
constexpr std::string_view c_statesShader = "01a1b5e2-3c13-8000-80a4-7b19d2e6c054";  // RhiStates.hlsl
constexpr std::string_view c_storageShader = "01a1b5e2-3c15-8000-80a4-7b19d2e6c056"; // RhiStorage.hlsl
constexpr std::string_view c_raysShader = "01a1b5e2-3c22-8000-80a4-7b19d2e6c063";    // RhiRays.hlsl
constexpr std::uint32_t c_targetSize = 64;

/// @brief What BindlessTriangle.hlsl reads from the heap.
struct TriangleVertex
{
    Math::Vec4 position;
    Math::Vec4 color;
};

/// @brief One RGBA8 pixel.
struct Pixel
{
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
};

AssetId assetId(std::string_view text)
{
    const Result<Uuid> uuid = Uuid::parse(text);
    EXPECT_TRUE(uuid);
    const Result<AssetId> id = AssetId::fromUuid(*uuid);
    EXPECT_TRUE(id);
    return *id;
}

/// @brief A headless device with validation, and the cooked shaders of the repository.
class RhiDrawTest : public ::testing::Test
{
protected:
    RhiDrawTest()
        : m_logSystem({.appName = "Test", .directory = {}, .console = true})
        , m_log(m_logSystem.createLogger("RHI"))
        , m_files(m_log)
        , m_assets(m_files, m_ids, m_log)
    {
    }

    void SetUp() override
    {
        ASSERT_TRUE(m_files.mountDirectory("cooked", MEOW2_COOKED_DIR).has_value());
        Result<std::unique_ptr<IRhiDevice>> device = createRhiDevice(
            {.backend = c_testBackend, .appName = "Meow2 tests", .validation = true, .presentation = false}, m_log);
        ASSERT_TRUE(device) << device.error().message;
        m_device = std::move(*device);
        ASSERT_TRUE(m_device->validationActive());
    }

    /// @brief The bytecode of an entry point of a shader's default variant.
    std::vector<std::byte> bytecode(std::string_view shader, std::string_view entry)
    {
        Result<Assets::AssetHandle<Assets::ShaderAsset>> handle = m_assets.load<Assets::ShaderAsset>(assetId(shader));
        EXPECT_TRUE(handle) << handle.error().message;
        const std::shared_ptr<const Assets::ShaderAsset> asset = handle->get();
        const Result<Assets::ShaderVariantKey> key = Assets::variantKey(asset->meta(), {});
        EXPECT_TRUE(key);
        const Result<std::span<const std::byte>> code = asset->bytecode(*key, entry, c_testTarget);
        EXPECT_TRUE(code) << code.error().message;
        return {code->begin(), code->end()};
    }

    PipelineHandle graphicsPipeline(std::string_view shader)
    {
        const std::vector<std::byte> vertex = bytecode(shader, "vsMain");
        const std::vector<std::byte> pixel = bytecode(shader, "psMain");
        Result<PipelineHandle> pipeline = m_device->createGraphicsPipeline(
            {.vertexCode = vertex, .pixelCode = pixel, .colorFormat = RhiFormat::Rgba8Unorm, .name = "Test pipeline"});
        EXPECT_TRUE(pipeline) << pipeline.error().message;
        return *pipeline;
    }

    BufferHandle makeBuffer(std::uint64_t size, RhiMemory memory)
    {
        Result<BufferHandle> buffer = m_device->createBuffer({.size = size, .memory = memory});
        EXPECT_TRUE(buffer) << buffer.error().message;
        return *buffer;
    }

    TextureHandle makeTarget()
    {
        Result<TextureHandle> texture = m_device->createTexture(
            {.width = c_targetSize, .height = c_targetSize, .format = RhiFormat::Rgba8Unorm, .renderTarget = true});
        EXPECT_TRUE(texture) << texture.error().message;
        return *texture;
    }

    /// @brief Runs one frame and waits for the GPU.
    template <class Record>
    void runFrame(Record record)
    {
        Result<IRhiCommandList*> list = m_device->beginFrame();
        ASSERT_TRUE(list) << list.error().message;
        record(**list);
        const Result<void> ended = m_device->endFrame();
        ASSERT_TRUE(ended) << ended.error().message;
        m_device->waitIdle();
    }

    /// @brief Draws into a target, then copies it to a readback buffer.
    template <class Draw>
    void renderToReadback(TextureHandle target, BufferHandle readback, Draw draw)
    {
        runFrame(
            [&](IRhiCommandList& list)
            {
                list.barrier(target, ResourceState::Undefined, ResourceState::ColorTarget);
                list.beginRendering(RenderTargets{.color = target, .clearColor = Math::Color{.a = 1.0F}});
                draw(list);
                list.endRendering();
                list.barrier(target, ResourceState::ColorTarget, ResourceState::CopySource);
                list.copyTextureToBuffer(target, readback);
                list.barrier(readback, ResourceState::CopyTarget, ResourceState::HostRead);
            });
    }

    Pixel pixelAt(BufferHandle readback, std::uint32_t x, std::uint32_t y)
    {
        Pixel pixel;
        const std::span<std::byte> memory = m_device->mappedMemory(readback);
        std::memcpy(&pixel, memory.data() + (static_cast<std::size_t>(y) * c_targetSize + x) * sizeof(Pixel),
                    sizeof(Pixel));
        return pixel;
    }

    Log::LogSystem m_logSystem;
    Log::Logger m_log;
    Events::EventBus m_events{Memory::globalTracker()};
    FileSystem::FileSystem m_files;
    UuidGenerator m_ids;
    Assets::AssetManager m_assets;
    std::unique_ptr<IRhiDevice> m_device;
};
} // namespace

TEST_F(RhiDrawTest, BuffersMapAndCopy)
{
    constexpr std::array<std::uint32_t, 4> c_values{1, 22, 333, 4444};
    const BufferHandle upload = makeBuffer(sizeof(c_values), RhiMemory::Upload);
    const BufferHandle gpu = makeBuffer(sizeof(c_values), RhiMemory::GpuOnly);
    const BufferHandle readback = makeBuffer(sizeof(c_values), RhiMemory::Readback);
    EXPECT_TRUE(m_device->mappedMemory(gpu).empty());
    EXPECT_NE(m_device->bindlessIndex(gpu), c_invalidBindlessIndex);

    std::memcpy(m_device->mappedMemory(upload).data(), c_values.data(), sizeof(c_values));
    runFrame(
        [&](IRhiCommandList& list)
        {
            list.copyBuffer(upload, gpu, sizeof(c_values));
            list.barrier(gpu, ResourceState::CopyTarget, ResourceState::CopySource);
            list.copyBuffer(gpu, readback, sizeof(c_values));
            list.barrier(readback, ResourceState::CopyTarget, ResourceState::HostRead);
        });

    std::array<std::uint32_t, 4> result{};
    std::memcpy(result.data(), m_device->mappedMemory(readback).data(), sizeof(result));
    EXPECT_EQ(result, c_values);

    m_device->destroy(upload);
    m_device->destroy(gpu);
    m_device->destroy(readback);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiDrawTest, DestroyWaitsForTheGpu)
{
    const PipelineHandle pipeline = graphicsPipeline(c_triangleShader);
    const TextureHandle target = makeTarget();
    const BufferHandle vertices = makeBuffer(sizeof(TriangleVertex) * 3, RhiMemory::Upload);
    const std::uint32_t slot = m_device->bindlessIndex(vertices);

    // Destroyed while the frame that uses it is still recording: the GPU object must outlive that frame.
    Result<IRhiCommandList*> list = m_device->beginFrame();
    ASSERT_TRUE(list);
    (*list)->barrier(target, ResourceState::Undefined, ResourceState::ColorTarget);
    (*list)->beginRendering(RenderTargets{.color = target, .clearColor = Math::Color{}});
    (*list)->setPipeline(pipeline);
    (*list)->setPushConstants({.userData = slot});
    (*list)->draw(3);
    (*list)->endRendering();
    m_device->destroy(vertices);
    EXPECT_EQ(m_device->bindlessIndex(vertices), c_invalidBindlessIndex); // the handle is stale at once
    ASSERT_TRUE(m_device->endFrame());

    // The slot isn't reused until the GPU has finished with it.
    const BufferHandle meanwhile = makeBuffer(16, RhiMemory::GpuOnly);
    EXPECT_NE(m_device->bindlessIndex(meanwhile), slot);

    m_device->waitIdle();
    const BufferHandle after = makeBuffer(16, RhiMemory::GpuOnly);
    EXPECT_EQ(m_device->bindlessIndex(after), slot);

    m_device->destroy(meanwhile);
    m_device->destroy(after);
    m_device->destroy(target);
    m_device->destroy(pipeline);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiDrawTest, ComputeWritesThroughTheHeap)
{
    constexpr std::uint32_t c_count = 64; // the probe's thread group size
    const std::vector<std::byte> code = bytecode(c_probeShader, "csMain");
    Result<PipelineHandle> pipeline = m_device->createComputePipeline({.code = code, .name = "Probe"});
    ASSERT_TRUE(pipeline) << pipeline.error().message;

    const BufferHandle instances = makeBuffer(sizeof(Shader::InstanceData) * c_count, RhiMemory::Upload);
    const BufferHandle output = makeBuffer(sizeof(std::uint32_t) * c_count, RhiMemory::GpuOnly);
    const BufferHandle readback = makeBuffer(sizeof(std::uint32_t) * c_count, RhiMemory::Readback);
    std::vector<Shader::InstanceData> data(c_count);
    for (std::uint32_t i = 0; i < c_count; ++i)
    {
        data[i].material = i * 3;
    }
    std::memcpy(m_device->mappedMemory(instances).data(), data.data(), sizeof(Shader::InstanceData) * c_count);

    runFrame(
        [&](IRhiCommandList& list)
        {
            list.setPipeline(*pipeline);
            list.setPushConstants({.instanceBuffer = m_device->bindlessIndex(instances),
                                   .userData = m_device->bindlessStorageIndex(output)});
            list.dispatch(1);
            list.barrier(output, ResourceState::ShaderWrite, ResourceState::CopySource);
            list.copyBuffer(output, readback, sizeof(std::uint32_t) * c_count);
            list.barrier(readback, ResourceState::CopyTarget, ResourceState::HostRead);
        });

    std::vector<std::uint32_t> result(c_count);
    std::memcpy(result.data(), m_device->mappedMemory(readback).data(), sizeof(std::uint32_t) * c_count);
    for (std::uint32_t i = 0; i < c_count; ++i)
    {
        EXPECT_EQ(result[i], i * 3) << "at " << i;
    }

    m_device->destroy(*pipeline);
    m_device->destroy(instances);
    m_device->destroy(output);
    m_device->destroy(readback);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiDrawTest, TriangleDrawsThroughTheHeap)
{
    const PipelineHandle pipeline = graphicsPipeline(c_triangleShader);
    const TextureHandle target = makeTarget();
    const BufferHandle readback = makeBuffer(sizeof(Pixel) * c_targetSize * c_targetSize, RhiMemory::Readback);
    const BufferHandle vertices = makeBuffer(sizeof(TriangleVertex) * 3, RhiMemory::Upload);
    // Pointing up in clip space, all red.
    const std::array<TriangleVertex, 3> triangle{TriangleVertex{{0.0F, 0.5F, 0.5F, 1.0F}, {1.0F, 0.0F, 0.0F, 1.0F}},
                                                 TriangleVertex{{0.5F, -0.5F, 0.5F, 1.0F}, {1.0F, 0.0F, 0.0F, 1.0F}},
                                                 TriangleVertex{{-0.5F, -0.5F, 0.5F, 1.0F}, {1.0F, 0.0F, 0.0F, 1.0F}}};
    std::memcpy(m_device->mappedMemory(vertices).data(), triangle.data(), sizeof(triangle));

    renderToReadback(target, readback,
                     [&](IRhiCommandList& list)
                     {
                         list.setPipeline(pipeline);
                         list.setPushConstants({.userData = m_device->bindlessIndex(vertices)});
                         list.draw(3);
                     });

    // The tip is at the top of the image: if Y weren't flipped, (19, 44) would miss and (19, 19) would hit.
    EXPECT_EQ(pixelAt(readback, 32, 18).r, 255) << "just below the tip";
    EXPECT_EQ(pixelAt(readback, 32, 12).r, 0) << "above the tip";
    EXPECT_EQ(pixelAt(readback, 19, 44).r, 255) << "the wide end's left corner";
    EXPECT_EQ(pixelAt(readback, 19, 19).r, 0) << "outside, beside the tip";
    EXPECT_EQ(pixelAt(readback, 2, 2).r, 0) << "the clear colour";

    m_device->destroy(pipeline);
    m_device->destroy(target);
    m_device->destroy(readback);
    m_device->destroy(vertices);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiDrawTest, TextureSamplesThroughTheHeap)
{
    constexpr Pixel c_color{.r = 200, .g = 100, .b = 50, .a = 255};
    constexpr std::uint32_t c_size = 4;
    Result<TextureHandle> texture =
        m_device->createTexture({.width = c_size, .height = c_size, .format = RhiFormat::Rgba8Unorm});
    ASSERT_TRUE(texture) << texture.error().message;
    Result<SamplerHandle> sampler = m_device->createSampler(
        {.filter = SamplerFilter::Nearest, .addressU = SamplerAddress::Clamp, .addressV = SamplerAddress::Clamp});
    ASSERT_TRUE(sampler) << sampler.error().message;
    EXPECT_NE(m_device->bindlessIndex(*sampler), c_defaultSamplerIndex);

    const BufferHandle upload = makeBuffer(sizeof(Pixel) * c_size * c_size, RhiMemory::Upload);
    const std::vector<Pixel> pixels(c_size * c_size, c_color);
    std::memcpy(m_device->mappedMemory(upload).data(), pixels.data(), sizeof(Pixel) * pixels.size());
    runFrame(
        [&](IRhiCommandList& list)
        {
            list.barrier(*texture, ResourceState::Undefined, ResourceState::CopyTarget);
            list.copyBufferToTexture(upload, *texture);
            list.barrier(*texture, ResourceState::CopyTarget, ResourceState::ShaderRead);
        });

    const PipelineHandle pipeline = graphicsPipeline(c_textureShader);
    const TextureHandle target = makeTarget();
    const BufferHandle readback = makeBuffer(sizeof(Pixel) * c_targetSize * c_targetSize, RhiMemory::Readback);
    renderToReadback(target, readback,
                     [&](IRhiCommandList& list)
                     {
                         list.setPipeline(pipeline);
                         list.setPushConstants({.instance = m_device->bindlessIndex(*sampler),
                                                .userData = m_device->bindlessIndex(*texture)});
                         list.draw(3);
                     });

    const Pixel center = pixelAt(readback, 32, 32);
    EXPECT_EQ(center.r, c_color.r);
    EXPECT_EQ(center.g, c_color.g);
    EXPECT_EQ(center.b, c_color.b);

    m_device->destroy(*texture);
    m_device->destroy(*sampler);
    m_device->destroy(upload);
    m_device->destroy(pipeline);
    m_device->destroy(target);
    m_device->destroy(readback);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiDrawTest, CopiesEveryMipLevel)
{
    // Two textures of two levels each, red on level 0 and green on level 1, uploaded from one buffer at offsets. Drawn
    // across the 64-pixel target, the 256-pixel texture is minified past level 1 (nearest mip: level 1, green) and the
    // 16-pixel one magnified (level 0, red).
    constexpr Pixel c_red{.r = 255, .g = 0, .b = 0, .a = 255};
    constexpr Pixel c_green{.r = 0, .g = 255, .b = 0, .a = 255};
    struct Case
    {
        std::uint32_t size;
        Pixel expected;
    };
    const Result<SamplerHandle> sampler = m_device->createSampler({.filter = SamplerFilter::Nearest});
    ASSERT_TRUE(sampler) << sampler.error().message;
    const PipelineHandle pipeline = graphicsPipeline(c_textureShader);
    for (const Case& test : {Case{256, c_green}, Case{16, c_red}})
    {
        Result<TextureHandle> texture = m_device->createTexture(
            {.width = test.size, .height = test.size, .format = RhiFormat::Rgba8Unorm, .mipLevels = 2});
        ASSERT_TRUE(texture) << texture.error().message;
        const std::size_t level0 = std::size_t{test.size} * test.size;
        const std::size_t level1 = level0 / 4;
        std::vector<Pixel> pixels(level0, c_red);
        pixels.insert(pixels.end(), level1, c_green);
        const BufferHandle upload = makeBuffer(sizeof(Pixel) * pixels.size(), RhiMemory::Upload);
        std::memcpy(m_device->mappedMemory(upload).data(), pixels.data(), sizeof(Pixel) * pixels.size());
        runFrame(
            [&](IRhiCommandList& list)
            {
                list.barrier(*texture, ResourceState::Undefined, ResourceState::CopyTarget);
                list.copyBufferToTexture(upload, *texture, 0, 0);
                list.copyBufferToTexture(upload, *texture, 1, sizeof(Pixel) * level0);
                list.barrier(*texture, ResourceState::CopyTarget, ResourceState::ShaderRead);
            });

        const TextureHandle target = makeTarget();
        const BufferHandle readback = makeBuffer(sizeof(Pixel) * c_targetSize * c_targetSize, RhiMemory::Readback);
        renderToReadback(target, readback,
                         [&](IRhiCommandList& list)
                         {
                             list.setPipeline(pipeline);
                             list.setPushConstants({.instance = m_device->bindlessIndex(*sampler),
                                                    .userData = m_device->bindlessIndex(*texture)});
                             list.draw(3);
                         });
        const Pixel center = pixelAt(readback, 32, 32);
        EXPECT_EQ(center.r, test.expected.r) << test.size << " pixels";
        EXPECT_EQ(center.g, test.expected.g) << test.size << " pixels";
        m_device->destroy(*texture);
        m_device->destroy(upload);
        m_device->destroy(target);
        m_device->destroy(readback);
    }
    m_device->destroy(pipeline);
    m_device->destroy(*sampler);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiDrawTest, SamplesBlockCompressedMips)
{
    // As CopiesEveryMipLevel, with BC7 blocks cooked by DirectXTex: red on level 0, green on level 1. The 4-pixel
    // texture's level 1 is 2 × 2, less than one block: its copy covers a whole block.
    constexpr Pixel c_red{.r = 255, .g = 0, .b = 0, .a = 255};
    constexpr Pixel c_green{.r = 0, .g = 255, .b = 0, .a = 255};
    const auto flat = [](std::uint32_t size, Pixel colour)
    {
        Assets::Image image{.width = size, .height = size, .pixels = {}};
        for (std::uint32_t i = 0; i < size * size; ++i)
        {
            image.pixels.insert(image.pixels.end(),
                                {std::byte{colour.r}, std::byte{colour.g}, std::byte{colour.b}, std::byte{colour.a}});
        }
        return image;
    };
    struct Case
    {
        std::uint32_t size;
        Pixel expected;
    };
    const Result<SamplerHandle> sampler = m_device->createSampler({.filter = SamplerFilter::Nearest});
    ASSERT_TRUE(sampler) << sampler.error().message;
    const PipelineHandle pipeline = graphicsPipeline(c_textureShader);
    for (const Case& test : {Case{256, c_green}, Case{16, c_red}, Case{4, c_red}})
    {
        const Result<Assets::CookedTexture> level0 =
            Assets::cookTexture(flat(test.size, c_red), Assets::TextureKind::Data, true);
        const Result<Assets::CookedTexture> level1 =
            Assets::cookTexture(flat(test.size / 2, c_green), Assets::TextureKind::Data, true);
        ASSERT_TRUE(level0) << level0.error().message;
        ASSERT_TRUE(level1) << level1.error().message;
        // A 2-pixel image isn't whole blocks, so it cooks as RGBA8: its level is compressed as a small mip instead.
        const std::vector<std::byte>& level1Bytes =
            level1->format == Assets::CookedFormat::Bc7Unorm ? level1->mips[0].bytes : level0->mips[1].bytes;
        const std::vector<std::byte>& level0Bytes = level0->mips[0].bytes;
        ASSERT_EQ(level0->format, Assets::CookedFormat::Bc7Unorm);
        Result<TextureHandle> texture = m_device->createTexture(
            {.width = test.size, .height = test.size, .format = RhiFormat::Bc7Unorm, .mipLevels = 2});
        ASSERT_TRUE(texture) << texture.error().message;
        const BufferHandle upload = makeBuffer(level0Bytes.size() + level1Bytes.size(), RhiMemory::Upload);
        std::memcpy(m_device->mappedMemory(upload).data(), level0Bytes.data(), level0Bytes.size());
        std::memcpy(m_device->mappedMemory(upload).data() + level0Bytes.size(), level1Bytes.data(), level1Bytes.size());
        runFrame(
            [&](IRhiCommandList& list)
            {
                list.barrier(*texture, ResourceState::Undefined, ResourceState::CopyTarget);
                list.copyBufferToTexture(upload, *texture, 0, 0);
                list.copyBufferToTexture(upload, *texture, 1, level0Bytes.size());
                list.barrier(*texture, ResourceState::CopyTarget, ResourceState::ShaderRead);
            });

        const TextureHandle target = makeTarget();
        const BufferHandle readback = makeBuffer(sizeof(Pixel) * c_targetSize * c_targetSize, RhiMemory::Readback);
        renderToReadback(target, readback,
                         [&](IRhiCommandList& list)
                         {
                             list.setPipeline(pipeline);
                             list.setPushConstants({.instance = m_device->bindlessIndex(*sampler),
                                                    .userData = m_device->bindlessIndex(*texture)});
                             list.draw(3);
                         });
        const Pixel center = pixelAt(readback, 32, 32);
        EXPECT_NEAR(center.r, test.expected.r, 2) << test.size << " pixels";
        EXPECT_NEAR(center.g, test.expected.g, 2) << test.size << " pixels";
        m_device->destroy(*texture);
        m_device->destroy(upload);
        m_device->destroy(target);
        m_device->destroy(readback);
    }
    m_device->destroy(pipeline);
    m_device->destroy(*sampler);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiDrawTest, WritesEachMipThroughItsStorageView)
{
    // A 256-pixel, two-level float texture: compute writes red into level 0 and green into level 1, each through
    // its own storage slot. Level 0 is copied back; drawing the texture minified past level 1 shows level 1.
    constexpr std::uint32_t c_size = 256;
    Result<TextureHandle> texture = m_device->createTexture({.width = c_size,
                                                             .height = c_size,
                                                             .format = RhiFormat::Rgba16Float,
                                                             .mipLevels = 2,
                                                             .storage = true,
                                                             .name = "Storage mips"});
    ASSERT_TRUE(texture) << texture.error().message;
    const std::uint32_t level0 = m_device->bindlessStorageIndex(*texture, 0);
    const std::uint32_t level1 = m_device->bindlessStorageIndex(*texture, 1);
    EXPECT_NE(level0, c_invalidBindlessIndex);
    EXPECT_NE(level1, c_invalidBindlessIndex);
    EXPECT_NE(level0, level1) << "one slot per level";
    EXPECT_EQ(m_device->bindlessStorageIndex(*texture, 2), c_invalidBindlessIndex) << "past the last level";

    const std::vector<std::byte> code = bytecode(c_storageShader, "csFill");
    Result<PipelineHandle> fill = m_device->createComputePipeline({.code = code, .entry = "csFill", .name = "Fill"});
    ASSERT_TRUE(fill) << fill.error().message;
    constexpr std::uint32_t c_group = 8; // RhiStorage.hlsl's thread group
    const BufferHandle readback = makeBuffer(std::uint64_t{c_size} * c_size * 8, RhiMemory::Readback);
    runFrame(
        [&](IRhiCommandList& list)
        {
            list.barrier(*texture, ResourceState::Undefined, ResourceState::ShaderWrite);
            list.setPipeline(*fill);
            list.setPushConstants({.instance = 0xFF0000FFU, .userData = level0}); // red
            list.dispatch(c_size / c_group, c_size / c_group);
            list.setPushConstants({.instance = 0xFF00FF00U, .userData = level1}); // green
            list.dispatch(c_size / 2 / c_group, c_size / 2 / c_group);
            list.barrier(*texture, ResourceState::ShaderWrite, ResourceState::CopySource);
            list.copyTextureToBuffer(*texture, readback);
            list.barrier(*texture, ResourceState::CopySource, ResourceState::ShaderRead);
            list.barrier(readback, ResourceState::CopyTarget, ResourceState::HostRead);
        });
    std::array<std::uint16_t, 4> texel{};
    std::memcpy(texel.data(), m_device->mappedMemory(readback).data() + (std::size_t{c_size} * 10 + 10) * 8, 8);
    EXPECT_FLOAT_EQ(Math::fromHalf(texel[0]), 1.0F) << "level 0 is red";
    EXPECT_FLOAT_EQ(Math::fromHalf(texel[1]), 0.0F);

    const Result<SamplerHandle> sampler = m_device->createSampler({.filter = SamplerFilter::Nearest});
    ASSERT_TRUE(sampler) << sampler.error().message;
    const PipelineHandle draw = graphicsPipeline(c_textureShader);
    const TextureHandle target = makeTarget();
    const BufferHandle pixels = makeBuffer(sizeof(Pixel) * c_targetSize * c_targetSize, RhiMemory::Readback);
    renderToReadback(target, pixels,
                     [&](IRhiCommandList& list)
                     {
                         list.setPipeline(draw);
                         list.setPushConstants({.instance = m_device->bindlessIndex(*sampler),
                                                .userData = m_device->bindlessIndex(*texture)});
                         list.draw(3);
                     });
    const Pixel center = pixelAt(pixels, 32, 32);
    EXPECT_EQ(center.r, 0) << "minified past level 1: green";
    EXPECT_EQ(center.g, 255);

    for (const BufferHandle buffer : {readback, pixels})
    {
        m_device->destroy(buffer);
    }
    m_device->destroy(*texture);
    m_device->destroy(*sampler);
    m_device->destroy(*fill);
    m_device->destroy(draw);
    m_device->destroy(target);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

// #360 T1: every slice of every mip level arrives, and comes back.
TEST_F(RhiDrawTest, CopiesA3DTexture)
{
    constexpr std::uint32_t c_wide = 8;
    constexpr std::uint32_t c_high = 4;
    constexpr std::uint32_t c_deep = 6;
    Result<TextureHandle> texture = m_device->createTexture({.width = c_wide,
                                                             .height = c_high,
                                                             .slices = c_deep,
                                                             .format = RhiFormat::Rgba8Unorm,
                                                             .mipLevels = 2,
                                                             .name = "3D"});
    ASSERT_TRUE(texture) << texture.error().message;
    EXPECT_EQ(m_device->textureInfo(*texture).slices, c_deep);
    constexpr std::size_t c_level0 = std::size_t{4} * c_wide * c_high * c_deep;
    constexpr std::size_t c_level1 = std::size_t{4} * (c_wide / 2) * (c_high / 2) * (c_deep / 2);
    const BufferHandle upload = makeBuffer(c_level0 + c_level1, RhiMemory::Upload);
    const std::span<std::byte> bytes = m_device->mappedMemory(upload);
    for (std::size_t i = 0; i < c_level0 + c_level1; ++i)
    {
        bytes[i] = i < c_level0 ? static_cast<std::byte>(i * 7 % 251) : std::byte{200};
    }
    const std::vector<std::byte> sent(bytes.begin(), bytes.begin() + c_level0);
    const BufferHandle readback = makeBuffer(c_level0, RhiMemory::Readback);
    const BufferHandle sampled = makeBuffer(32, RhiMemory::GpuOnly);
    const BufferHandle values = makeBuffer(32, RhiMemory::Readback);
    const std::vector<std::byte> code = bytecode(c_storageShader, "csSample3D");
    Result<PipelineHandle> sample =
        m_device->createComputePipeline({.code = code, .entry = "csSample3D", .name = "Sample 3D"});
    ASSERT_TRUE(sample) << sample.error().message;
    runFrame(
        [&](IRhiCommandList& list)
        {
            list.barrier(*texture, ResourceState::Undefined, ResourceState::CopyTarget);
            list.copyBufferToTexture(upload, *texture, 0, 0);
            list.copyBufferToTexture(upload, *texture, 1, c_level0);
            list.barrier(*texture, ResourceState::CopyTarget, ResourceState::CopySource);
            list.copyTextureToBuffer(*texture, readback);
            list.barrier(readback, ResourceState::CopyTarget, ResourceState::HostRead);
            list.barrier(*texture, ResourceState::CopySource, ResourceState::ShaderRead);
            list.barrier(sampled, ResourceState::Undefined, ResourceState::ShaderWrite);
            list.setPipeline(*sample);
            list.setPushConstants({.instanceBuffer = m_device->bindlessStorageIndex(sampled),
                                   .instance = c_defaultSamplerIndex,
                                   .userData = m_device->bindlessIndex(*texture)});
            list.dispatch(1, 1);
            list.barrier(sampled, ResourceState::ShaderWrite, ResourceState::CopySource);
            list.copyBuffer(sampled, values, 32);
            list.barrier(values, ResourceState::CopyTarget, ResourceState::HostRead);
        });
    const std::span<const std::byte> back = m_device->mappedMemory(readback);
    EXPECT_TRUE(std::equal(sent.begin(), sent.end(), back.begin()));
    std::array<float, 8> seen{};
    std::memcpy(seen.data(), m_device->mappedMemory(values).data(), sizeof(seen));
    EXPECT_NEAR(seen[4], 200.0F / 255.0F, 0.01F) << "the second level, all its slices";
    for (const BufferHandle buffer : {upload, readback, sampled, values})
    {
        m_device->destroy(buffer);
    }
    m_device->destroy(*texture);
    m_device->destroy(*sample);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

// #360 T2: compute writes a 3D texture, and sampling between two slices mixes them.
TEST_F(RhiDrawTest, WritesAndSamplesA3DTexture)
{
    constexpr std::uint32_t c_size = 16;
    Result<TextureHandle> texture = m_device->createTexture({.width = c_size,
                                                             .height = c_size,
                                                             .slices = c_size * 2,
                                                             .format = RhiFormat::Rgba8Unorm,
                                                             .mipLevels = 2,
                                                             .storage = true,
                                                             .name = "3D storage"});
    ASSERT_TRUE(texture) << texture.error().message;
    const std::vector<std::byte> fillCode = bytecode(c_storageShader, "csFill3D");
    const std::vector<std::byte> sampleCode = bytecode(c_storageShader, "csSample3D");
    Result<PipelineHandle> fill =
        m_device->createComputePipeline({.code = fillCode, .entry = "csFill3D", .name = "Fill 3D"});
    Result<PipelineHandle> sample =
        m_device->createComputePipeline({.code = sampleCode, .entry = "csSample3D", .name = "Sample 3D"});
    ASSERT_TRUE(fill) << fill.error().message;
    ASSERT_TRUE(sample) << sample.error().message;
    const BufferHandle sampled = makeBuffer(32, RhiMemory::GpuOnly);
    const BufferHandle values = makeBuffer(32, RhiMemory::Readback);
    runFrame(
        [&](IRhiCommandList& list)
        {
            list.barrier(*texture, ResourceState::Undefined, ResourceState::ShaderWrite);
            list.setPipeline(*fill);
            list.setPushConstants({.userData = m_device->bindlessStorageIndex(*texture, 0)});
            list.dispatch(c_size / 4, c_size / 4, c_size * 2 / 4);
            list.setPushConstants({.userData = m_device->bindlessStorageIndex(*texture, 1)});
            list.dispatch(c_size / 8, c_size / 8, c_size * 2 / 8);
            list.barrier(*texture, ResourceState::ShaderWrite, ResourceState::ShaderRead);
            list.barrier(sampled, ResourceState::Undefined, ResourceState::ShaderWrite);
            list.setPipeline(*sample);
            list.setPushConstants({.instanceBuffer = m_device->bindlessStorageIndex(sampled),
                                   .instance = c_defaultSamplerIndex,
                                   .userData = m_device->bindlessIndex(*texture)});
            list.dispatch(1, 1);
            list.barrier(sampled, ResourceState::ShaderWrite, ResourceState::CopySource);
            list.copyBuffer(sampled, values, 32);
            list.barrier(values, ResourceState::CopyTarget, ResourceState::HostRead);
        });
    std::array<float, 8> seen{};
    std::memcpy(seen.data(), m_device->mappedMemory(values).data(), sizeof(seen));
    // The middle lies between texels 7 and 8 across, and 15 and 16 deep; half that on the second level.
    EXPECT_NEAR(seen[0] * 255.0F, 7.5F, 0.1F);
    EXPECT_NEAR(seen[2] * 255.0F, 15.5F, 0.1F) << "mixed from two slices";
    EXPECT_NEAR(seen[3], 1.0F, 0.01F);
    EXPECT_NEAR(seen[4] * 255.0F, 3.5F, 0.1F);
    EXPECT_NEAR(seen[6] * 255.0F, 7.5F, 0.1F);
    m_device->destroy(sampled);
    m_device->destroy(values);
    m_device->destroy(*texture);
    m_device->destroy(*fill);
    m_device->destroy(*sample);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiDrawTest, MarkersAndMemoryStats)
{
    const GpuMemoryStats before = m_device->memoryStats();
    const auto tag = static_cast<std::size_t>(Memory::MemTag::Physics);
    const BufferHandle buffer =
        *m_device->createBuffer({.size = 4096, .tag = Memory::MemTag::Physics, .name = "Tagged"});
    const GpuMemoryStats during = m_device->memoryStats();
    EXPECT_GE(during.bytesByTag[tag], before.bytesByTag[tag] + 4096);
    EXPECT_GT(during.usedBytes, 0U);

    runFrame(
        [&](IRhiCommandList& list)
        {
            const ScopedMarker outer{list, "Outer"};
            const ScopedMarker inner{list, "Inner"};
            list.barrier(buffer, ResourceState::Undefined, ResourceState::ShaderWrite);
        });

    m_device->destroy(buffer);
    m_device->waitIdle();
    EXPECT_EQ(m_device->memoryStats().bytesByTag[tag], before.bytesByTag[tag]);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

// #320 T3: passes are timed by their markers while that's on, and not otherwise.
TEST_F(RhiDrawTest, TimesPasses)
{
    // Work the GPU's clock can measure: one small clear can start and end on the same tick.
    constexpr std::uint32_t c_size = 1024;
    constexpr int c_clears = 32;
    Result<TextureHandle> texture = m_device->createTexture(
        {.width = c_size, .height = c_size, .format = RhiFormat::Rgba8Unorm, .renderTarget = true});
    ASSERT_TRUE(texture) << texture.error().message;
    const TextureHandle target = *texture;
    const auto frame = [&]
    {
        runFrame(
            [&](IRhiCommandList& list)
            {
                {
                    const ScopedMarker first{list, "First"};
                    const ScopedMarker part{list, "Part"};
                    list.barrier(target, ResourceState::Undefined, ResourceState::ColorTarget);
                    for (int i = 0; i < c_clears; ++i)
                    {
                        // A colour of its own each time, so no clear can be skipped or done the fast way.
                        const Math::Color color{.r = 0.3F, .g = static_cast<float>(i) / c_clears, .b = 0.7F, .a = 1.0F};
                        list.beginRendering(RenderTargets{.color = target, .clearColor = color});
                        list.endRendering();
                    }
                }
                const ScopedMarker second{list, "Second"};
                list.barrier(target, ResourceState::ColorTarget, ResourceState::CopySource);
            });
    };
    const auto frames = [&]
    {
        for (std::uint32_t i = 0; i <= c_maxFramesInFlight; ++i) // until the first one's slot comes round again
        {
            frame();
        }
    };
    frames();
    EXPECT_TRUE(m_device->frameTimings().passes.empty()) << "off at first";
    EXPECT_FLOAT_EQ(m_device->frameTimings().gpuMilliseconds, 0.0F);

    m_device->setGpuTiming(true);
    const auto start = std::chrono::steady_clock::now();
    frames();
    const float elapsed = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
    const FrameTimings timings = m_device->frameTimings();
    ASSERT_EQ(timings.passes.size(), 3U);
    EXPECT_EQ(timings.passes[0].name, "First");
    EXPECT_EQ(timings.passes[0].depth, 0U);
    EXPECT_EQ(timings.passes[1].name, "Part");
    EXPECT_EQ(timings.passes[1].depth, 1U);
    EXPECT_EQ(timings.passes[2].name, "Second");
    EXPECT_EQ(timings.passes[2].depth, 0U);
    EXPECT_GT(timings.gpuMilliseconds, 0.0F);
    EXPECT_LT(timings.gpuMilliseconds, elapsed) << "in milliseconds";
    EXPECT_LE(timings.gpuMilliseconds, timings.passes[0].milliseconds + timings.passes[2].milliseconds + 0.0001F)
        << "parts aren't counted again";
    EXPECT_GE(timings.waitMilliseconds, 0.0F);
    EXPECT_LT(timings.waitMilliseconds, elapsed);

    m_device->setGpuTiming(false);
    frames();
    EXPECT_TRUE(m_device->frameTimings().passes.empty());
    m_device->destroy(target);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiDrawTest, ListsRecordedOnJobsSubmitInOrder)
{
    constexpr std::uint32_t c_lists = 8;
    m_device.reset();
    Result<std::unique_ptr<IRhiDevice>> device = createRhiDevice({.backend = c_testBackend,
                                                                  .appName = "Meow2 tests",
                                                                  .validation = true,
                                                                  .presentation = false,
                                                                  .recordingThreads = c_lists},
                                                                 m_log);
    ASSERT_TRUE(device) << device.error().message;
    m_device = std::move(*device);

    const PipelineHandle pipeline = graphicsPipeline(c_triangleShader);
    const TextureHandle target = makeTarget();
    const BufferHandle readback = makeBuffer(sizeof(Pixel) * c_targetSize * c_targetSize, RhiMemory::Readback);
    // One full-screen triangle per list, each a different shade of red.
    std::vector<BufferHandle> vertices;
    for (std::uint32_t i = 0; i < c_lists; ++i)
    {
        vertices.push_back(makeBuffer(sizeof(TriangleVertex) * 3, RhiMemory::Upload));
        const float red = static_cast<float>(i + 1) / static_cast<float>(c_lists);
        const std::array<TriangleVertex, 3> triangle{
            TriangleVertex{{-1.0F, 3.0F, 0.5F, 1.0F}, {red, 0.0F, 0.0F, 1.0F}},
            TriangleVertex{{3.0F, -1.0F, 0.5F, 1.0F}, {red, 0.0F, 0.0F, 1.0F}},
            TriangleVertex{{-1.0F, -1.0F, 0.5F, 1.0F}, {red, 0.0F, 0.0F, 1.0F}}};
        std::memcpy(m_device->mappedMemory(vertices[i]).data(), triangle.data(), sizeof(triangle));
    }

    Result<IRhiCommandList*> first = m_device->beginFrame();
    ASSERT_TRUE(first);
    (*first)->barrier(target, ResourceState::Undefined, ResourceState::ColorTarget);

    Jobs::JobSystem jobs{{.threadCount = c_lists}, m_log};
    std::vector<IRhiCommandList*> lists(c_lists);
    Jobs::Job job = jobs.parallelFor(c_lists, 1,
                                     [&](std::uint32_t begin, std::uint32_t end, std::uint32_t threadIndex)
                                     {
                                         for (std::uint32_t i = begin; i < end; ++i)
                                         {
                                             Result<IRhiCommandList*> list = m_device->commandList(threadIndex);
                                             ASSERT_TRUE(list) << list.error().message;
                                             lists[i] = *list;
                                             const ScopedMarker marker{**list, "Job"};
                                             (*list)->beginRendering(RenderTargets{.color = target});
                                             (*list)->setPipeline(pipeline);
                                             Shader::PushConstants push{};
                                             push.userData = m_device->bindlessIndex(vertices[i]);
                                             (*list)->setPushConstants(push);
                                             (*list)->draw(3);
                                             (*list)->endRendering();
                                         }
                                     });
    jobs.wait(job);

    Result<IRhiCommandList*> last = m_device->commandList(0);
    ASSERT_TRUE(last);
    lists.push_back(*last);
    (*last)->barrier(target, ResourceState::ColorTarget, ResourceState::CopySource);
    (*last)->copyTextureToBuffer(target, readback);
    (*last)->barrier(readback, ResourceState::CopyTarget, ResourceState::HostRead);
    ASSERT_TRUE(m_device->endFrame(lists));
    m_device->waitIdle();

    EXPECT_EQ(pixelAt(readback, 32, 32).r, 255) << "the last list in the order, whichever job finished last";

    for (const BufferHandle buffer : vertices)
    {
        m_device->destroy(buffer);
    }
    m_device->destroy(pipeline);
    m_device->destroy(target);
    m_device->destroy(readback);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiDrawTest, PipelineCacheRoundTrips)
{
    const PipelineHandle pipeline = graphicsPipeline(c_triangleShader);
    m_device->destroy(pipeline);
    const std::vector<std::byte> cache = m_device->pipelineCacheData();
    EXPECT_GT(cache.size(), 32U);

    const std::vector<std::byte> foreign(256, std::byte{0xAB});
    for (const std::span<const std::byte> data :
         {std::span<const std::byte>{cache}, std::span<const std::byte>{foreign}})
    {
        m_device.reset(); // one Vulkan device at a time; the same on D3D12, for symmetry
        Result<std::unique_ptr<IRhiDevice>> device = createRhiDevice({.backend = c_testBackend,
                                                                      .appName = "Meow2 tests",
                                                                      .validation = true,
                                                                      .presentation = false,
                                                                      .pipelineCache = data},
                                                                     m_log);
        ASSERT_TRUE(device) << device.error().message;
        m_device = std::move(*device);
        m_device->destroy(graphicsPipeline(c_triangleShader));
        EXPECT_EQ(m_device->validationErrorCount(), 0U);
    }
}

namespace
{
/// @brief A colour for RhiStates.hlsl, packed into PushConstants::userData.
std::uint32_t packColor(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a)
{
    return std::uint32_t{r} | (std::uint32_t{g} << 8U) | (std::uint32_t{b} << 16U) | (std::uint32_t{a} << 24U);
}

/// @brief A fixture with the states pipeline.
class RhiStatesTest : public RhiDrawTest
{
protected:
    PipelineHandle makePipeline(BlendMode blend, CullMode cull = CullMode::None, std::uint8_t colorWrite = c_writeAll)
    {
        const std::vector<std::byte> vertex = bytecode(c_statesShader, "vsMain");
        const std::vector<std::byte> pixel = bytecode(c_statesShader, "psMain");
        Result<PipelineHandle> pipeline = m_device->createGraphicsPipeline({.vertexCode = vertex,
                                                                            .pixelCode = pixel,
                                                                            .colorFormat = RhiFormat::Rgba8Unorm,
                                                                            .cull = cull,
                                                                            .blend = blend,
                                                                            .colorWrite = colorWrite,
                                                                            .name = "States"});
        EXPECT_TRUE(pipeline) << pipeline.error().message;
        return *pipeline;
    }

    /// @brief Draws the full-screen triangle into a cleared black target and reads it back.
    BufferHandle drawStates(PipelineHandle pipeline, std::uint32_t color, std::optional<ScissorRect> scissor)
    {
        const TextureHandle target = makeTarget();
        const BufferHandle readback = makeBuffer(sizeof(Pixel) * c_targetSize * c_targetSize, RhiMemory::Readback);
        renderToReadback(target, readback,
                         [&](IRhiCommandList& list)
                         {
                             if (scissor)
                             {
                                 list.setScissor(*scissor);
                             }
                             Shader::PushConstants push{};
                             push.userData = color;
                             list.setPipeline(pipeline);
                             list.setPushConstants(push);
                             list.draw(3);
                         });
        m_device->destroy(target);
        return readback;
    }
};
} // namespace

// #364 T11: a pipeline that writes one channel leaves the others, also when one with the same shaders that writes them
// all is already in the cache.
TEST_F(RhiStatesTest, ColorWriteLeavesOtherChannels)
{
    const PipelineHandle all = makePipeline(BlendMode::None);
    const PipelineHandle green = makePipeline(BlendMode::None, CullMode::None, c_writeGreen);
    const BufferHandle readback = drawStates(green, packColor(200, 100, 50, 255), std::nullopt);
    EXPECT_EQ(pixelAt(readback, 4, 4).r, 0);
    EXPECT_EQ(pixelAt(readback, 4, 4).g, 100);
    EXPECT_EQ(pixelAt(readback, 4, 4).b, 0);
    m_device->destroy(readback);
    m_device->destroy(green);
    m_device->destroy(all);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiStatesTest, ScissorClipsDrawing)
{
    const PipelineHandle pipeline = makePipeline(BlendMode::None);
    constexpr std::uint32_t c_half = c_targetSize / 2;
    const BufferHandle readback =
        drawStates(pipeline, packColor(255, 0, 0, 255), ScissorRect{.x = 0, .y = 0, .width = c_half, .height = c_half});

    EXPECT_EQ(pixelAt(readback, 1, 1).r, 255) << "inside the scissor, top left";
    EXPECT_EQ(pixelAt(readback, c_half - 1, c_half - 1).r, 255);
    EXPECT_EQ(pixelAt(readback, c_half + 1, 1).r, 0) << "right of the scissor";
    EXPECT_EQ(pixelAt(readback, 1, c_half + 1).r, 0) << "below the scissor: top-left origin on both backends";
    m_device->destroy(readback);
    m_device->destroy(pipeline);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiStatesTest, AlphaBlendMixesWithTheTarget)
{
    const PipelineHandle pipeline = makePipeline(BlendMode::Alpha);
    // Half-transparent white over the black clear colour: half grey.
    const BufferHandle readback = drawStates(pipeline, packColor(255, 255, 255, 128), std::nullopt);

    const Pixel pixel = pixelAt(readback, c_targetSize / 2, c_targetSize / 2);
    EXPECT_NEAR(pixel.r, 128, 2);
    EXPECT_NEAR(pixel.g, 128, 2);
    m_device->destroy(readback);
    m_device->destroy(pipeline);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiStatesTest, FrontCullingSkipsFrontFaces)
{
    // The full-screen triangle runs clockwise on screen: a front face, as in D3D, on both backends.
    const PipelineHandle front = makePipeline(BlendMode::None, CullMode::Front);
    const BufferHandle culled = drawStates(front, packColor(255, 0, 0, 255), std::nullopt);
    EXPECT_EQ(pixelAt(culled, c_targetSize / 2, c_targetSize / 2).r, 0) << "front face culled";

    const PipelineHandle back = makePipeline(BlendMode::None, CullMode::Back);
    const BufferHandle drawn = drawStates(back, packColor(255, 0, 0, 255), std::nullopt);
    EXPECT_EQ(pixelAt(drawn, c_targetSize / 2, c_targetSize / 2).r, 255) << "back culling keeps it";
    for (const BufferHandle buffer : {culled, drawn})
    {
        m_device->destroy(buffer);
    }
    m_device->destroy(front);
    m_device->destroy(back);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiStatesTest, WithoutBlendingAlphaOverwrites)
{
    const PipelineHandle pipeline = makePipeline(BlendMode::None);
    const BufferHandle readback = drawStates(pipeline, packColor(255, 255, 255, 128), std::nullopt);

    EXPECT_EQ(pixelAt(readback, c_targetSize / 2, c_targetSize / 2).r, 255);
    m_device->destroy(readback);
    m_device->destroy(pipeline);
}

TEST_F(RhiStatesTest, LinesDrawOnePixelWide)
{
    const std::vector<std::byte> vertex = bytecode(c_statesShader, "vsLine");
    const std::vector<std::byte> pixel = bytecode(c_statesShader, "psMain");
    Result<PipelineHandle> pipeline = m_device->createGraphicsPipeline({.vertexCode = vertex,
                                                                        .vertexEntry = "vsLine",
                                                                        .pixelCode = pixel,
                                                                        .colorFormat = RhiFormat::Rgba8Unorm,
                                                                        .topology = PrimitiveTopology::Lines,
                                                                        .name = "Lines"});
    ASSERT_TRUE(pipeline) << pipeline.error().message;
    const TextureHandle target = makeTarget();
    const BufferHandle readback = makeBuffer(sizeof(Pixel) * c_targetSize * c_targetSize, RhiMemory::Readback);
    renderToReadback(target, readback,
                     [&](IRhiCommandList& list)
                     {
                         Shader::PushConstants push{};
                         push.userData = packColor(255, 0, 0, 255);
                         list.setPipeline(*pipeline);
                         list.setPushConstants(push);
                         list.draw(2);
                     });

    EXPECT_EQ(pixelAt(readback, c_targetSize / 2, 31).r, 255) << "on the line";
    EXPECT_EQ(pixelAt(readback, c_targetSize / 2, 29).r, 0) << "two rows above: one pixel wide";
    EXPECT_EQ(pixelAt(readback, c_targetSize / 2, 33).r, 0) << "two rows below";
    EXPECT_EQ(pixelAt(readback, 2, 31).r, 0) << "before its start";

    m_device->destroy(*pipeline);
    m_device->destroy(target);
    m_device->destroy(readback);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(RhiStatesTest, DrawsToFourTargets)
{
    const std::vector<std::byte> vertex = bytecode(c_statesShader, "vsMain");
    const std::vector<std::byte> pixel = bytecode(c_statesShader, "psFourTargets");
    Result<PipelineHandle> pipeline = m_device->createGraphicsPipeline(
        {.vertexCode = vertex,
         .pixelCode = pixel,
         .pixelEntry = "psFourTargets",
         .colorFormat = RhiFormat::Rgba8Unorm,
         .extraColorFormats = {RhiFormat::Rgba8Unorm, RhiFormat::Rgba8Unorm, RhiFormat::Rgba8Unorm},
         .name = "Four targets"});
    ASSERT_TRUE(pipeline) << pipeline.error().message;
    std::array<TextureHandle, 4> targets{};
    std::array<BufferHandle, 4> readbacks{};
    for (std::size_t i = 0; i < targets.size(); ++i)
    {
        targets[i] = makeTarget();
        readbacks[i] = makeBuffer(sizeof(Pixel) * c_targetSize * c_targetSize, RhiMemory::Readback);
    }
    runFrame(
        [&](IRhiCommandList& list)
        {
            for (const TextureHandle target : targets)
            {
                list.barrier(target, ResourceState::Undefined, ResourceState::ColorTarget);
            }
            list.beginRendering(RenderTargets{.color = targets[0],
                                              .extraColors = {targets[1], targets[2], targets[3]},
                                              .clearColor = Math::Color{.a = 1.0F}});
            list.setPipeline(*pipeline);
            list.draw(3);
            list.endRendering();
            for (std::size_t i = 0; i < targets.size(); ++i)
            {
                list.barrier(targets[i], ResourceState::ColorTarget, ResourceState::CopySource);
                list.copyTextureToBuffer(targets[i], readbacks[i]);
                list.barrier(readbacks[i], ResourceState::CopyTarget, ResourceState::HostRead);
            }
        });

    constexpr std::array<std::array<int, 3>, 4> c_expected{{{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}}};
    for (std::size_t i = 0; i < targets.size(); ++i)
    {
        const Pixel written = pixelAt(readbacks[i], c_targetSize / 2, c_targetSize / 2);
        EXPECT_EQ(written.r, c_expected[i][0]) << "target " << i;
        EXPECT_EQ(written.g, c_expected[i][1]) << "target " << i;
        EXPECT_EQ(written.b, c_expected[i][2]) << "target " << i;
        m_device->destroy(targets[i]);
        m_device->destroy(readbacks[i]);
    }
    m_device->destroy(*pipeline);
}

TEST_F(RhiStatesTest, MultisampledEdgeIsAveraged)
{
    constexpr std::uint32_t c_samples = 4;
    if (m_device->adapter().maxSamples < c_samples)
    {
        GTEST_SKIP() << "This GPU has no targets with " << c_samples << " samples";
    }
    const std::vector<std::byte> slope = bytecode(c_statesShader, "vsSlope");
    const std::vector<std::byte> fullscreen = bytecode(c_statesShader, "vsMain");
    const std::vector<std::byte> white = bytecode(c_statesShader, "psMain");
    const std::vector<std::byte> average = bytecode(c_statesShader, "psAverage");
    const auto pipeline = [&](const std::vector<std::byte>& vertex, const char* vertexEntry,
                              const std::vector<std::byte>& pixel, const char* pixelEntry, std::uint32_t samples)
    {
        return m_device->createGraphicsPipeline({.vertexCode = vertex,
                                                 .vertexEntry = vertexEntry,
                                                 .pixelCode = pixel,
                                                 .pixelEntry = pixelEntry,
                                                 .colorFormat = RhiFormat::Rgba8Unorm,
                                                 .cull = CullMode::None,
                                                 .samples = samples,
                                                 .name = pixelEntry});
    };
    Result<PipelineHandle> draw = pipeline(slope, "vsSlope", white, "psMain", c_samples);
    Result<PipelineHandle> plain = pipeline(slope, "vsSlope", white, "psMain", 1);
    Result<PipelineHandle> resolve = pipeline(fullscreen, "vsMain", average, "psAverage", 1);
    ASSERT_TRUE(draw) << draw.error().message;
    ASSERT_TRUE(plain) << plain.error().message;
    ASSERT_TRUE(resolve) << resolve.error().message;
    Result<TextureHandle> multisampled = m_device->createTexture({.width = c_targetSize,
                                                                  .height = c_targetSize,
                                                                  .format = RhiFormat::Rgba8Unorm,
                                                                  .samples = c_samples,
                                                                  .renderTarget = true,
                                                                  .name = "Multi-sampled"});
    ASSERT_TRUE(multisampled) << multisampled.error().message;
    EXPECT_EQ(m_device->textureInfo(*multisampled).samples, c_samples);
    const std::array<TextureHandle, 2> targets{makeTarget(), makeTarget()};
    std::array<BufferHandle, 2> readbacks{};
    for (BufferHandle& readback : readbacks)
    {
        readback = makeBuffer(4 * c_targetSize * c_targetSize, RhiMemory::Readback);
    }
    const Shader::PushConstants push{
        .frameBuffer = 0, .instanceBuffer = 0, .instance = 0, .userData = m_device->bindlessIndex(*multisampled)};
    runFrame(
        [&](IRhiCommandList& list)
        {
            const auto render = [&list, &push](TextureHandle target, PipelineHandle with)
            {
                list.barrier(target, ResourceState::Undefined, ResourceState::ColorTarget);
                list.beginRendering(RenderTargets{.color = target, .clearColor = Math::Color{.a = 1.0F}});
                list.setPipeline(with);
                list.setPushConstants(push);
                list.draw(3);
                list.endRendering();
            };
            render(*multisampled, *draw);
            list.barrier(*multisampled, ResourceState::ColorTarget, ResourceState::ShaderRead);
            render(targets[0], *resolve);
            render(targets[1], *plain);
            for (std::size_t i = 0; i < targets.size(); ++i)
            {
                list.barrier(targets[i], ResourceState::ColorTarget, ResourceState::CopySource);
                list.copyTextureToBuffer(targets[i], readbacks[i]);
                list.barrier(readbacks[i], ResourceState::CopyTarget, ResourceState::HostRead);
            }
        });
    std::array<int, 2> between{};
    for (std::size_t i = 0; i < targets.size(); ++i)
    {
        const int inside = pixelAt(readbacks[i], 2, c_targetSize / 2).g;
        EXPECT_GT(inside, 200) << i;
        EXPECT_EQ(pixelAt(readbacks[i], c_targetSize - 2, c_targetSize / 2).g, 0) << i;
        for (std::uint32_t y = 0; y < c_targetSize; ++y)
        {
            for (std::uint32_t x = 0; x < c_targetSize; ++x)
            {
                const int value = pixelAt(readbacks[i], x, y).g;
                between[i] += value > inside / 8 && value < inside * 7 / 8 ? 1 : 0;
            }
        }
        m_device->destroy(targets[i]);
        m_device->destroy(readbacks[i]);
    }
    EXPECT_GT(between[0], static_cast<int>(c_targetSize / 4)) << "in-between pixels along the edge";
    EXPECT_EQ(between[1], 0) << "one sample per pixel has none";
    m_device->destroy(*multisampled);
    m_device->destroy(*draw);
    m_device->destroy(*plain);
    m_device->destroy(*resolve);
}

TEST_F(RhiStatesTest, DrawsDepthOnly)
{
    // No colour target at all: a pass and a pipeline that only write depth, as shadow maps are drawn.
    const std::vector<std::byte> vertex = bytecode(c_statesShader, "vsMain");
    const std::vector<std::byte> pixel = bytecode(c_statesShader, "psDepthOnly");
    Result<PipelineHandle> pipeline = m_device->createGraphicsPipeline({.vertexCode = vertex,
                                                                        .pixelCode = pixel,
                                                                        .pixelEntry = "psDepthOnly",
                                                                        .colorFormat = RhiFormat::Unknown,
                                                                        .depthFormat = RhiFormat::D32Float,
                                                                        .name = "Depth only"});
    ASSERT_TRUE(pipeline) << pipeline.error().message;
    Result<TextureHandle> depth = m_device->createTexture({.width = c_targetSize,
                                                           .height = c_targetSize,
                                                           .format = RhiFormat::D32Float,
                                                           .renderTarget = true,
                                                           .name = "Depth only"});
    ASSERT_TRUE(depth) << depth.error().message;
    const BufferHandle readback = makeBuffer(4 * c_targetSize * c_targetSize, RhiMemory::Readback);
    runFrame(
        [&](IRhiCommandList& list)
        {
            list.barrier(*depth, ResourceState::Undefined, ResourceState::DepthTarget);
            list.beginRendering(RenderTargets{.depth = *depth, .clearDepth = 0.0F});
            list.setPipeline(*pipeline);
            list.draw(3); // the full-screen triangle, at depth 0.5
            list.endRendering();
            list.barrier(*depth, ResourceState::DepthTarget, ResourceState::CopySource);
            list.copyTextureToBuffer(*depth, readback);
            list.barrier(readback, ResourceState::CopyTarget, ResourceState::HostRead);
        });
    float value = 0.0F;
    std::memcpy(&value,
                m_device->mappedMemory(readback).data() +
                    (std::size_t{c_targetSize / 2} * c_targetSize + c_targetSize / 2) * 4,
                sizeof(value));
    EXPECT_FLOAT_EQ(value, 0.5F) << "the triangle's depth, written with no colour target";
    m_device->destroy(*pipeline);
    m_device->destroy(*depth);
    m_device->destroy(readback);
}

/// @brief A PipelineLibrary over a private copy of the cooked triangle, so a test can damage it.
class PipelineLibraryTest : public RhiDrawTest
{
protected:
    void SetUp() override
    {
        RhiDrawTest::SetUp();
        // One folder per configuration, backend and test: ctest runs the Vulkan and D3D12 executables (and each test
        // in its own process) in parallel, and a shared folder made one test delete another's while it was in use.
        m_folder =
            fs::temp_directory_path() / std::format("meow2-pipelines-{}-{}-{}", c_configName,
                                                    c_testBackend == RhiBackend::D3D12 ? "d3d12" : "vulkan",
                                                    ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(m_folder);
        fs::create_directories(m_folder / "shaders");
        const std::string file =
            Assets::cookedShaderPath(assetId(c_triangleShader)).substr(std::string{"cooked/"}.size());
        fs::copy_file(fs::path{MEOW2_COOKED_DIR} / file, m_folder / file);
        ASSERT_TRUE(m_files.unmount("cooked"));
        ASSERT_TRUE(m_files.mountDirectory("cooked", m_folder).has_value());
        // The library builds through a RenderDevice, which takes over the fixture's device.
        m_render = std::make_unique<Renderer::RenderDevice>(
            RhiDeviceDesc{
                .backend = c_testBackend, .appName = "Meow2 tests", .validation = true, .presentation = false},
            m_log, std::move(m_device));
    }

    void TearDown() override
    {
        m_library.reset();
        m_render->device().waitIdle();
    }

    [[nodiscard]] IRhiDevice& device()
    {
        return m_render->device();
    }

    /// @brief Replaces the cooked shader with one that has no bytecode, and reloads it.
    void damageShader()
    {
        const AssetId id = assetId(c_triangleShader);
        const std::string path = Assets::cookedShaderPath(id);
        Result<std::vector<std::byte>> bytes = m_files.readFile(path);
        ASSERT_TRUE(bytes);
        Result<Assets::CookedShader> cooked = Assets::deserializeShader(*bytes);
        ASSERT_TRUE(cooked);
        cooked->blobs.clear();
        const std::vector<std::byte> damaged = Assets::serializeShader(*cooked);
        std::ofstream file{m_folder / path.substr(std::string{"cooked/"}.size()), std::ios::binary};
        file.write(reinterpret_cast<const char*>(damaged.data()), static_cast<std::streamsize>(damaged.size()));
        file.close();
        ASSERT_TRUE(m_assets.reload<Assets::ShaderAsset>(id));
    }

    void makeLibrary()
    {
        m_library.emplace(Renderer::PipelineLibraryDeps{*m_render, m_assets, m_events, m_log});
    }

    fs::path m_folder;
    std::unique_ptr<Renderer::RenderDevice> m_render;
    std::optional<Renderer::PipelineLibrary> m_library;
};

TEST_F(PipelineLibraryTest, BuildsFromAShaderAsset)
{
    makeLibrary();
    const Result<Renderer::PipelineId> id = m_library->add(Renderer::GraphicsPipelineRequest{
        .shader = assetId(c_triangleShader), .colorFormat = RhiFormat::Rgba8Unorm, .name = "Triangle"});
    ASSERT_TRUE(id) << id.error().message;
    EXPECT_TRUE(m_library->get(*id).isSet());
    EXPECT_EQ(device().validationErrorCount(), 0U);
}

TEST_F(PipelineLibraryTest, ReloadRebuilds)
{
    makeLibrary();
    const AssetId shader = assetId(c_triangleShader);
    const Result<Renderer::PipelineId> id = m_library->add(
        Renderer::GraphicsPipelineRequest{.shader = shader, .colorFormat = RhiFormat::Rgba8Unorm, .name = "Triangle"});
    ASSERT_TRUE(id) << id.error().message;
    const PipelineHandle before = m_library->get(*id);

    m_events.publish(Assets::ShaderReloaded{shader});

    EXPECT_NE(m_library->get(*id), before);
    EXPECT_EQ(device().validationErrorCount(), 0U);
}

TEST_F(PipelineLibraryTest, FailedRebuildKeepsTheOldPipeline)
{
    makeLibrary();
    const AssetId shader = assetId(c_triangleShader);
    const Result<Renderer::PipelineId> id = m_library->add(
        Renderer::GraphicsPipelineRequest{.shader = shader, .colorFormat = RhiFormat::Rgba8Unorm, .name = "Triangle"});
    ASSERT_TRUE(id) << id.error().message;
    const PipelineHandle before = m_library->get(*id);

    damageShader();
    m_library->rebuild(shader);

    EXPECT_EQ(m_library->get(*id), before);
    EXPECT_EQ(device().validationErrorCount(), 0U);
}

TEST_F(PipelineLibraryTest, UnknownShaderIsAnError)
{
    makeLibrary();
    const Result<Renderer::PipelineId> id = m_library->add(Renderer::GraphicsPipelineRequest{
        .shader = m_ids.next<AssetId::c_kind>(), .colorFormat = RhiFormat::Rgba8Unorm});
    EXPECT_FALSE(id);
}

namespace
{
constexpr std::string_view c_meshShader = "01a1b5e2-3c19-8000-80a4-7b19d2e6c05a"; // RhiMesh.hlsl

/// @brief Mesh pipelines from RhiMesh.hlsl, on GPUs that have mesh shaders.
class MeshShaderTest : public RhiDrawTest
{
protected:
    /// @brief A mesh pipeline: `meshEntry`, with `taskEntry` in front of it unless empty.
    PipelineHandle makeMeshPipeline(std::string_view taskEntry, std::string_view meshEntry)
    {
        const std::vector<std::byte> task =
            taskEntry.empty() ? std::vector<std::byte>{} : bytecode(c_meshShader, taskEntry);
        const std::vector<std::byte> mesh = bytecode(c_meshShader, meshEntry);
        const std::vector<std::byte> pixel = bytecode(c_meshShader, "psMain");
        Result<PipelineHandle> pipeline = m_device->createGraphicsPipeline({.vertexEntry = {},
                                                                            .taskCode = task,
                                                                            .taskEntry = std::string{taskEntry},
                                                                            .meshCode = mesh,
                                                                            .meshEntry = std::string{meshEntry},
                                                                            .pixelCode = pixel,
                                                                            .colorFormat = RhiFormat::Rgba8Unorm,
                                                                            .name = "Mesh"});
        EXPECT_TRUE(pipeline) << pipeline.error().message;
        return *pipeline;
    }

    /// @brief Which of the four columns are drawn (red), checked in the middle of each.
    std::array<bool, 4> columns(BufferHandle readback)
    {
        std::array<bool, 4> drawn{};
        for (std::uint32_t column = 0; column < 4; ++column)
        {
            drawn[column] = pixelAt(readback, column * c_targetSize / 4 + c_targetSize / 8, c_targetSize / 2).r == 255;
        }
        return drawn;
    }
};
} // namespace

TEST_F(MeshShaderTest, DrawsATriangle)
{
    if (!m_device->adapter().meshShaders)
    {
        GTEST_SKIP() << "this GPU has no mesh shaders";
    }
    const PipelineHandle pipeline = makeMeshPipeline({}, "msMain");
    const TextureHandle target = makeTarget();
    const BufferHandle readback = makeBuffer(sizeof(Pixel) * c_targetSize * c_targetSize, RhiMemory::Readback);
    renderToReadback(target, readback,
                     [&](IRhiCommandList& list)
                     {
                         list.setPipeline(pipeline);
                         list.setPushConstants({.userData = 0xFF0000FFU}); // opaque red
                         list.dispatchMesh(2);
                     });

    EXPECT_EQ(columns(readback), (std::array<bool, 4>{true, true, false, false})) << "two groups, two columns";

    m_device->destroy(pipeline);
    m_device->destroy(target);
    m_device->destroy(readback);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

TEST_F(MeshShaderTest, DispatchesFromABuffer)
{
    if (!m_device->adapter().meshShaders)
    {
        GTEST_SKIP() << "this GPU has no mesh shaders";
    }
    const PipelineHandle pipeline = makeMeshPipeline("asMain", "msFromTask");
    const std::vector<std::byte> argsCode = bytecode(c_meshShader, "csArgs");
    Result<PipelineHandle> args =
        m_device->createComputePipeline({.code = argsCode, .entry = "csArgs", .name = "Args"});
    ASSERT_TRUE(args) << args.error().message;
    const TextureHandle target = makeTarget();
    const BufferHandle arguments = makeBuffer(16, RhiMemory::GpuOnly);
    const BufferHandle readback = makeBuffer(sizeof(Pixel) * c_targetSize * c_targetSize, RhiMemory::Readback);

    runFrame(
        [&](IRhiCommandList& list)
        {
            // The GPU writes (3, 1, 1): three task groups, each launching the mesh group of its column.
            list.setPipeline(*args);
            list.setPushConstants({.instance = m_device->bindlessStorageIndex(arguments)});
            list.dispatch(1);
            list.barrier(arguments, ResourceState::ShaderWrite, ResourceState::IndirectArgs);
            list.barrier(target, ResourceState::Undefined, ResourceState::ColorTarget);
            list.beginRendering(RenderTargets{.color = target, .clearColor = Math::Color{.a = 1.0F}});
            list.setPipeline(pipeline);
            list.setPushConstants({.userData = 0xFF0000FFU});
            list.dispatchMeshIndirect(arguments);
            list.endRendering();
            list.barrier(target, ResourceState::ColorTarget, ResourceState::CopySource);
            list.copyTextureToBuffer(target, readback);
            list.barrier(readback, ResourceState::CopyTarget, ResourceState::HostRead);
        });

    EXPECT_EQ(columns(readback), (std::array<bool, 4>{true, true, true, false})) << "three groups from the buffer";

    m_device->destroy(pipeline);
    m_device->destroy(*args);
    m_device->destroy(target);
    m_device->destroy(arguments);
    m_device->destroy(readback);
    EXPECT_EQ(m_device->validationErrorCount(), 0U);
}

namespace
{
/// @brief One square (two triangles) in an acceleration structure, instances of it in a scene, and rays at them.
class RayQueryTest : public RhiDrawTest
{
protected:
    static constexpr std::uint32_t c_grid = 8; ///< Rays per side (RhiRays.hlsl).

    void SetUp() override
    {
        RhiDrawTest::SetUp();
        if (!m_device->adapter().rayQueries)
        {
            GTEST_SKIP() << "this GPU has no ray queries";
        }
        // A square over x, y in 0..1, at z = 0.
        constexpr std::array<float, 12> c_positions{0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
        constexpr std::array<std::uint32_t, 6> c_indices{0, 1, 2, 0, 2, 3};
        m_positions = makeBuffer(sizeof(c_positions), RhiMemory::Upload);
        m_indices = makeBuffer(sizeof(c_indices), RhiMemory::Upload);
        std::memcpy(m_device->mappedMemory(m_positions).data(), c_positions.data(), sizeof(c_positions));
        std::memcpy(m_device->mappedMemory(m_indices).data(), c_indices.data(), sizeof(c_indices));
        m_mesh = makeStructure({.vertexCount = 4, .indexCount = 6, .name = "Square"});
        m_scene = makeStructure({.kind = AccelerationStructureKind::Scene, .maxInstances = 4, .name = "Scene"});
        m_results = makeBuffer(sizeof(std::uint32_t) * c_grid * c_grid, RhiMemory::GpuOnly);
        m_readback = makeBuffer(sizeof(std::uint32_t) * c_grid * c_grid, RhiMemory::Readback);
        const std::vector<std::byte> code = bytecode(c_raysShader, "csTrace");
        Result<PipelineHandle> trace =
            m_device->createComputePipeline({.code = code, .entry = "csTrace", .name = "Trace"});
        ASSERT_TRUE(trace) << trace.error().message;
        m_trace = *trace;
        runFrame(
            [this](IRhiCommandList& list)
            {
                const BufferHandle mesh = m_device->accelerationStructureBuffer(m_mesh);
                list.buildMeshStructure(m_mesh, m_positions, m_indices);
                list.barrier(mesh, ResourceState::AccelerationWrite, ResourceState::AccelerationRead);
            });
    }

    void TearDown() override
    {
        if (m_trace.isSet())
        {
            for (const BufferHandle buffer : {m_positions, m_indices, m_results, m_readback})
            {
                m_device->destroy(buffer);
            }
            m_device->destroy(m_scene);
            m_device->destroy(m_mesh);
            m_device->destroy(m_trace);
            EXPECT_EQ(m_device->validationErrorCount(), 0U);
        }
    }

    AccelerationStructureHandle makeStructure(const AccelerationStructureDesc& desc)
    {
        Result<AccelerationStructureHandle> made = m_device->createAccelerationStructure(desc);
        EXPECT_TRUE(made) << made.error().message;
        return *made;
    }

    /// @brief An instance of the square, moved.
    RayInstance squareAt(float x, float y, std::uint32_t id, std::uint32_t flags = 0)
    {
        return {.transform = {1, 0, 0, x, 0, 1, 0, y, 0, 0, 1, 0},
                .idAndMask = id | 0xFF000000U,
                .offsetAndFlags = flags << 24U,
                .mesh = m_device->accelerationStructureAddress(m_mesh)};
    }

    /// @brief Builds the scene, traces the grid and returns what each ray hit: id + 1, or 0.
    std::array<std::uint32_t, c_grid * c_grid> trace(std::span<const RayInstance> instances)
    {
        const BufferHandle records = makeBuffer(instances.size_bytes(), RhiMemory::Upload);
        std::memcpy(m_device->mappedMemory(records).data(), instances.data(), instances.size_bytes());
        runFrame(
            [&](IRhiCommandList& list)
            {
                const BufferHandle scene = m_device->accelerationStructureBuffer(m_scene);
                list.barrier(scene, ResourceState::AccelerationRead, ResourceState::AccelerationWrite);
                list.buildSceneStructure(m_scene, records, static_cast<std::uint32_t>(instances.size()));
                list.barrier(scene, ResourceState::AccelerationWrite, ResourceState::AccelerationRead);
                list.setPipeline(m_trace);
                list.setPushConstants({.instance = m_device->bindlessStorageIndex(m_results),
                                       .userData = m_device->bindlessIndex(m_scene)});
                list.dispatch(1);
                list.barrier(m_results, ResourceState::ShaderWrite, ResourceState::CopySource);
                list.copyBuffer(m_results, m_readback, sizeof(std::uint32_t) * c_grid * c_grid);
                list.barrier(m_readback, ResourceState::CopyTarget, ResourceState::HostRead);
            });
        m_device->destroy(records);
        std::array<std::uint32_t, c_grid * c_grid> hits{};
        std::memcpy(hits.data(), m_device->mappedMemory(m_readback).data(), sizeof(hits));
        return hits;
    }

    BufferHandle m_positions;
    BufferHandle m_indices;
    BufferHandle m_results;
    BufferHandle m_readback;
    AccelerationStructureHandle m_mesh;
    AccelerationStructureHandle m_scene;
    PipelineHandle m_trace;
};
} // namespace

// A dynamic mesh is built again in place after its vertices moved, as skinned meshes are every frame.
TEST_F(RayQueryTest, DynamicMeshIsRebuilt)
{
    const AccelerationStructureHandle fixed = m_mesh;
    m_mesh = makeStructure({.vertexCount = 4, .indexCount = 6, .dynamic = true, .name = "Moving square"});
    m_device->destroy(fixed);
    for (std::uint32_t build = 0; build < 4; ++build)
    {
        // A quarter of the square's width, further to the right each time.
        const float left = static_cast<float>(build) * 0.25F;
        const std::array<float, 12> c_corners{left, 0, 0, left + 0.25F, 0, 0, left + 0.25F, 1, 0, left, 1, 0};
        m_device->waitIdle();
        std::memcpy(m_device->mappedMemory(m_positions).data(), c_corners.data(), sizeof(c_corners));
        runFrame(
            [&](IRhiCommandList& list)
            {
                const BufferHandle mesh = m_device->accelerationStructureBuffer(m_mesh);
                if (build > 0)
                {
                    list.barrier(mesh, ResourceState::AccelerationRead, ResourceState::AccelerationWrite);
                }
                list.buildMeshStructure(m_mesh, m_positions, m_indices);
                list.barrier(mesh, ResourceState::AccelerationWrite, ResourceState::AccelerationRead);
            });
        const std::array<RayInstance, 1> c_instances{squareAt(0, 0, 3)};
        const std::array<std::uint32_t, c_grid * c_grid> hits = trace(c_instances);
        for (std::uint32_t x = 0; x < c_grid; ++x)
        {
            // The rays cover −1..1, so the square is columns 4 to 7 of rows 4 to 7.
            EXPECT_EQ(hits[5 * c_grid + x], x == 4 + build ? 4U : 0U) << "build " << build << ", ray " << x;
        }
    }
}

TEST_F(RayQueryTest, FindsTheInstancesInFrontOfEachRay)
{
    // One square over the lower left quarter, one over the upper right.
    const std::array<RayInstance, 2> c_instances{squareAt(-1, -1, 4), squareAt(0, 0, 9)};
    const std::array<std::uint32_t, c_grid * c_grid> hits = trace(c_instances);
    for (std::uint32_t y = 0; y < c_grid; ++y)
    {
        for (std::uint32_t x = 0; x < c_grid; ++x)
        {
            const bool left = x < c_grid / 2;
            const bool low = y < c_grid / 2;
            const std::uint32_t expected = left && low ? 5U : !left && !low ? 10U : 0U;
            EXPECT_EQ(hits[y * c_grid + x], expected) << "ray " << x << ", " << y;
        }
    }
}

TEST_F(RayQueryTest, RebuildsTheSceneAndKeepsTheMesh)
{
    trace(std::array{squareAt(-1, -1, 0)});
    const std::array<std::uint32_t, c_grid * c_grid> hits = trace(std::array{squareAt(0, -1, 0)});
    EXPECT_EQ(hits[0], 0U) << "it moved away";
    EXPECT_EQ(hits[c_grid - 1], 1U) << "and is here now";
}

TEST_F(RayQueryTest, SkipsMaskedAndSeeThroughInstances)
{
    RayInstance masked = squareAt(-1, -1, 0);
    masked.idAndMask = 0;
    const std::array<std::uint32_t, c_grid * c_grid> hits =
        trace(std::array{masked, squareAt(0, 0, 1, c_rayInstanceNonOpaque), RayInstance{}});
    EXPECT_TRUE(std::ranges::all_of(hits, [](std::uint32_t hit) { return hit == 0; }));
}

TEST_F(RayQueryTest, StaleHandlesAreHarmless)
{
    const AccelerationStructureHandle gone = makeStructure({.vertexCount = 4, .indexCount = 6, .name = "Gone"});
    m_device->destroy(gone);
    m_device->destroy(gone);
    EXPECT_EQ(m_device->bindlessIndex(gone), c_invalidBindlessIndex);
    EXPECT_EQ(m_device->accelerationStructureAddress(gone), 0U);
    EXPECT_FALSE(m_device->accelerationStructureBuffer(gone).isSet());
}
} // namespace Meow2::Rhi
