/// @file
/// @brief EffectPass: moves particles on the GPU, and draws them with trails and beams.
/// @see docs/wiki/Effects.md

#pragma once

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Effects/EffectScene.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Math/Camera.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace Meow2::Renderer
{
/// @brief The view effects are drawn in, and what they're drawn over. Plain data.
struct EffectPassInputs
{
    std::uint32_t frameSlot = 0;     ///< IRhiDevice::frameSlot().
    Math::Mat4 view{};               ///< World to view space.
    Math::Mat4 projection{};         ///< The camera's projection, reversed Z.
    Math::Mat4 viewProjection{};     ///< World to clip space, with an upscaler's shift if there is one.
    std::uint32_t width = 0;         ///< The picture's size, pixels.
    std::uint32_t height = 0;        ///< And its height.
    GraphResource color{};           ///< Drawn into, in HDR.
    Rhi::TextureHandle colorTexture; ///< The same texture.
    GraphResource depth{};           ///< The scene's depth, only read.
    Rhi::TextureHandle depthTexture; ///< The same texture, as large as the picture.
    std::uint32_t nebulas = 0;       ///< GpuScene::nebulaDepthsIndex(): nebulas in front hide effects; 0: none.
    std::optional<GraphResource> nebulaDepths{}; ///< GpuScene::nebulaDepths().
};

/// @brief Runs an Effects::EffectFrame on the GPU: a compute pass that makes and moves the particles, once a frame, and
///        a pass per view that draws them with the ribbons.
///
/// Each emitter has a ring of particles in GPU memory, taken from buffers shared by many. The CPU never reads them
/// back: EffectScene knows by itself which places in a ring may hold a live one. Frames may be left out (a hidden
/// window): the next one catches up.
///
/// Call beginFrame(), then simulate(), then addPass() for each view.
/// @par Thread safety
/// Not thread-safe: use it from the thread that builds the render graph.
class EffectPass
{
public:
    /// @brief Builds the pipelines. The buffers are made when effects first need them.
    /// @param device      Must outlive this.
    /// @param pipelines   Must outlive this.
    /// @param shader      `shaders/Effects.hlsl`.
    /// @param colorFormat The format of the pictures drawn into.
    /// @param log         Receives pipelines and buffers that couldn't be made. Must outlive this.
    EffectPass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Rhi::RhiFormat colorFormat,
               Log::Logger& log);

    /// @brief Releases the buffers.
    ~EffectPass();

    EffectPass(const EffectPass&) = delete;            ///< Not copyable: owns GPU objects.
    EffectPass& operator=(const EffectPass&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief Starts a frame: this slot's upload buffers are free again.
    /// @param frameSlot IRhiDevice::frameSlot().
    void beginFrame(std::uint32_t frameSlot);

    /// @brief Uploads the frame's effects and adds the pass that moves the particles. Call once a frame.
    /// @param graph     The frame's graph.
    /// @param frameSlot IRhiDevice::frameSlot().
    /// @param frame     The effects, with their textures' bindless indices. Copied now.
    void simulate(RenderGraph& graph, std::uint32_t frameSlot, const Effects::EffectFrame& frame);

    /// @brief Adds the pass that draws them for a view, furthest first, if there are any.
    /// @param graph  The graph simulate() was given.
    /// @param inputs The view.
    void addPass(RenderGraph& graph, const EffectPassInputs& inputs);

    /// @brief How many buffers of particles there are, for tests.
    /// @return The count.
    [[nodiscard]] std::size_t bufferCount() const
    {
        return m_chunks.size();
    }

private:
    /// @brief A buffer that holds the rings of several emitters. Plain data.
    struct Chunk
    {
        Rhi::BufferHandle buffer{};                               ///< The buffer.
        std::uint32_t capacity = 0;                               ///< Particles in it.
        Rhi::ResourceState state = Rhi::ResourceState::Undefined; ///< As the last graph leaves it.
        std::optional<GraphResource> resource{};                  ///< In this frame's graph.
    };
    /// @brief An emitter's ring. Plain data.
    struct Ring
    {
        std::size_t chunk = 0;      ///< In m_chunks.
        std::uint32_t base = 0;     ///< Its first particle there.
        std::uint32_t capacity = 0; ///< A power of two.
        std::uint64_t made = 0;     ///< Particles up to this number have been made.
        double time = 0.0;          ///< The emitter's clock when they were last moved.
        bool seen = false;          ///< Still in the frame.
    };
    /// @brief One draw. Plain data.
    struct Draw
    {
        Math::Vec3 position{};                                       ///< For sorting.
        std::uint32_t index = 0;                                     ///< In the emitter or ribbon buffer.
        std::uint32_t vertices = 0;                                  ///< How many.
        bool ribbon = false;                                         ///< A ribbon, or an emitter.
        Effects::EffectBlend blend = Effects::EffectBlend::Additive; ///< Which pipeline.
    };

    void release(Rhi::IRhiDevice& device);
    [[nodiscard]] std::optional<Rhi::BufferHandle> uploadBuffer(std::uint32_t frameSlot, std::uint64_t needed);
    [[nodiscard]] std::optional<std::uint32_t> upload(std::uint32_t frameSlot, std::span<const std::byte> data);
    [[nodiscard]] std::optional<Ring> takeRing(std::uint32_t capacity);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    std::optional<PipelineId> m_simulate;
    std::array<std::array<std::optional<PipelineId>, 2>, 2> m_draw; ///< [ribbon][blend].
    std::vector<Chunk> m_chunks;
    std::unordered_map<std::uint64_t, Ring> m_rings; ///< By ParticleBatch::key.
    std::array<std::vector<Rhi::BufferHandle>, Rhi::c_maxFramesInFlight> m_buffers;
    std::array<std::vector<std::uint64_t>, Rhi::c_maxFramesInFlight> m_bufferBytes;
    std::array<std::size_t, Rhi::c_maxFramesInFlight> m_used{};
    std::vector<Draw> m_draws;    ///< This frame's.
    std::uint32_t m_emitters = 0; ///< This frame's emitter buffer's heap index.
    std::uint32_t m_ribbons = 0;  ///< And the ribbon buffer's.
    std::uint32_t m_points = 0;   ///< And the points'.
    bool m_warned = false;        ///< A buffer couldn't be made; logged once.
    DeviceUser m_deviceUser;      ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
