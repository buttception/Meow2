#pragma once

/// @file
/// @brief ComputePass: runs the compute shaders of a game's own project.
/// @see docs/wiki/ComputeShaders.md

#include <Meow2/Assets/Shader/ComputeProgram.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Effects/ComputeScene.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace Meow2::Renderer
{
/// @brief A buffer whose elements start with an `Instance` (position, scale, rotation), to draw a mesh at each.
///        Plain data.
struct SwarmSource
{
    GraphResource resource{};    ///< In this frame's graph.
    std::uint32_t heapIndex = 0; ///< For reading it.
    std::uint32_t stride = 0;    ///< Bytes per element.
    std::uint32_t count = 0;     ///< Elements.
};

/// @brief Runs Effects::ComputeScene's programs on the GPU once a frame: a compute pass per step, each program with
///        buffers of its own, and copies of the buffers scripts read, which arrive a few frames later without waiting.
///
/// Call beginFrame(), simulate(), then GpuScene's passes (which read drawn()), and endFrame() once the graph is
/// compiled. Frames may be left out (a hidden window): the next one goes on from the last. After a backend switch
/// every program starts from the beginning.
///
/// A program that can't run is logged once and left out until it's another one, e.g. after it was edited.
/// @par Thread safety
/// Not thread-safe: use it from the thread that builds the render graph.
class ComputePass
{
public:
    /// @brief Makes nothing yet.
    /// @param device Must outlive this.
    /// @param log    Receives programs that can't run. Must outlive this.
    ComputePass(RenderDevice& device, Log::Logger& log);

    /// @brief Releases everything.
    ~ComputePass();

    ComputePass(const ComputePass&) = delete;            ///< Not copyable: owns GPU objects.
    ComputePass& operator=(const ComputePass&) = delete; ///< Not copyable: owns GPU objects.

    /// @brief Starts a frame: reads what the slot's last frame copied back.
    /// @param frameSlot IRhiDevice::frameSlot().
    void beginFrame(std::uint32_t frameSlot);

    /// @brief Adds the programs' passes. Those no longer there are released. Call once a frame.
    /// @param graph     The frame's graph.
    /// @param frameSlot IRhiDevice::frameSlot().
    /// @param runs      Effects::ComputeScene::runs().
    void simulate(RenderGraph& graph, std::uint32_t frameSlot, std::span<const Effects::ComputeRun> runs);

    /// @brief The buffer a program draws, after simulate().
    /// @param key Effects::ComputeRun::key.
    /// @return It; std::nullopt when the program draws nothing or can't run.
    [[nodiscard]] std::optional<SwarmSource> drawn(std::uint64_t key) const;

    /// @brief Notes how the graph leaves the buffers.
    /// @param graph The graph, compiled.
    void endFrame(const RenderGraph& graph);

    /// @brief What was read back since the last call, for Effects::ComputeScene::setResults().
    /// @return The results, oldest first.
    [[nodiscard]] std::vector<Effects::ComputeResult> takeResults();

    /// @brief How many programs have buffers, for tests.
    /// @return The count.
    [[nodiscard]] std::size_t programCount() const
    {
        return m_programs.size();
    }

private:
    /// @brief One of a program's buffers. Plain data.
    struct Buffer
    {
        Rhi::BufferHandle buffer{};                                         ///< The buffer.
        Rhi::ResourceState state = Rhi::ResourceState::Undefined;           ///< As the last graph leaves it.
        GraphResource resource{};                                           ///< In this frame's graph.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> readback{}; ///< Copies for scripts, if they read it.
        std::array<std::optional<std::uint32_t>, Rhi::c_maxFramesInFlight> pending{}; ///< `starts` of the copy there.
        std::array<double, Rhi::c_maxFramesInFlight> times{}; ///< ComputeRun::time of the copy there.
    };
    /// @brief One step, ready to dispatch. Plain data.
    struct Step
    {
        Rhi::PipelineHandle pipeline{};        ///< Its entry point's.
        std::array<std::uint32_t, 3> groups{}; ///< Thread groups.
    };
    /// @brief An entity's program on the GPU. Plain data.
    struct Program
    {
        Effects::ComputeSource source;                                       ///< What it was made from.
        std::vector<Buffer> buffers;                                         ///< As in ComputeProgram::buffers.
        std::vector<Step> steps;                                             ///< As in ComputeProgram::steps.
        std::vector<Rhi::PipelineHandle> pipelines;                          ///< Every one of `steps`, once.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> constants{}; ///< Heap indices, inputs and values.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> uploads{};   ///< Scripts' writes, if they can.
        std::uint64_t written = 0; ///< ComputeWrite::number of the last one used.
        std::uint32_t starts = 0;  ///< ComputeRun::starts.
        std::uint32_t frame = 0;   ///< Frames since it started.
        double time = 0.0;         ///< ComputeRun::time of the last frame that ran.
        bool fresh = true;         ///< It starts from the beginning in the next frame.
        bool failed = false;       ///< It can't run.
        bool seen = false;         ///< Still in the frame.
        bool imported = false;     ///< Its buffers are in the graph being built.
    };

    void release(Rhi::IRhiDevice& device);
    static void destroyPipelines(Rhi::IRhiDevice& device, Program& program);
    static void destroyBuffers(Rhi::IRhiDevice& device, Program& program);
    [[nodiscard]] static Result<void> makePipelines(Rhi::IRhiDevice& device, Program& program);
    [[nodiscard]] static Result<void> makeBuffers(Rhi::IRhiDevice& device, Program& program);
    void prepare(Rhi::IRhiDevice& device, Program& program, const Effects::ComputeRun& run);
    void addWrites(RenderGraph& graph, std::uint32_t frameSlot, Program& program, const Effects::ComputeRun& run);
    void addSteps(RenderGraph& graph, std::uint32_t frameSlot, Program& program, const Effects::ComputeRun& run);

    RenderDevice& m_device;
    Log::Logger& m_log;
    std::unordered_map<std::uint64_t, Program> m_programs; ///< By ComputeRun::key.
    std::vector<Effects::ComputeResult> m_results;         ///< takeResults().
    DeviceUser m_deviceUser; ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
