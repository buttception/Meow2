/// @file
/// @brief An infinite grid on the ground (y = 0) or front (z = 0) plane, worked out by a compute shader: a debugging
/// tool of
///        Meow2Renderer and the editor's viewport, never in games.

#pragma once

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Shader/BindlessLayout.h>

#include <array>
#include <cstdint>
#include <optional>

namespace Meow2::Renderer
{
/// @brief Which plane the grid lies on.
enum class GridPlane : std::uint32_t
{
    Ground = 0, ///< y = 0, the XZ plane: the X axis red, the Z axis blue (3D scenes).
    Front = 1,  ///< z = 0, the XY plane: the X axis red, the Y axis green (2D scenes).
};

/// @brief The grid's per-frame constants, as `shaders/DebugGrid.hlsl` reads them. Plain data; 192 bytes.
///
/// Everything is relative to the camera: kilometres from the origin a float's steps are millimetres and more, which is
/// wider than a pixel close up, so the shader never sees a world position.
struct GridConstants
{
    Math::Mat4 inverseViewProjection{}; ///< Clip space → positions relative to the camera.
    Math::Mat4 viewProjection{};        ///< Positions relative to the camera → clip space.
    Math::Vec4 camera{};                ///< xyz: the camera's position in the world.
    /// @brief The camera's place along the plane inside a cell of the larger size (10 × minorCell), in metres.
    Math::Vec2 cellOffset{};
    float minorCell = 1.0F;         ///< The smaller cell size in metres, a power of ten.
    float blend = 0.0F;             ///< 0..1: how far the smaller cells have faded out.
    std::uint32_t depthTexture = 0; ///< Heap index of the scene's depth.
    std::uint32_t gridTexture = 0;  ///< Writable heap index of the grid layer.
    std::uint32_t width = 0;        ///< The layer's width in pixels.
    std::uint32_t height = 0;       ///< Its height.
    std::uint32_t gridRead = 0;     ///< Heap index of the grid layer, to read.
    std::uint32_t plane = 0;        ///< GridPlane: 0 the ground (y = 0), 1 the front (z = 0).
    /// @brief What the cell size and the fade follow, in metres: an orthographic view's height, or the camera's
    ///        distance from the plane (a perspective view).
    float scale = 1.0F;
    std::uint32_t padding2 = 0; ///< Unused.
};
static_assert(sizeof(GridConstants) == 192, "shaders/DebugGrid.hlsl reads 192 bytes");

/// @brief Draws an endless grid over the scene, before tone mapping: on the ground (y = 0; the X axis red, the Z axis
///        blue) or the front plane (z = 0, for 2D scenes; the X axis red, the Y axis green), cells in powers of ten
///        that follow the camera's distance from the plane (or an orthographic view's height), hidden behind geometry.
///
/// Two passes: "Grid" (compute, `csGrid`) writes a straight-alpha RGBA16F layer the size of the scene, testing each
/// pixel's ray hit against the scene's depth; "Grid composite" (`psComposite`) blends that layer over the scene's
/// colour. The layer is the size of the scene's targets and is remade when they change.
/// @par Thread safety
/// Not thread-safe; use on the main thread.
/// @par Lifetime
/// The RenderDevice, the PipelineLibrary and the Logger must outlive it.
class InfiniteGrid
{
public:
    /// @brief Builds the pipelines; the layer and buffers are made when first needed.
    /// @param device      The device.
    /// @param pipelines   Builds the pipelines.
    /// @param shader      `shaders/DebugGrid.hlsl`.
    /// @param colorFormat The scene colour's format.
    /// @param log         Receives a pipeline that couldn't be built.
    InfiniteGrid(Renderer::RenderDevice& device, Renderer::PipelineLibrary& pipelines, AssetId shader,
                 Rhi::RhiFormat colorFormat, Log::Logger& log);

    /// @brief Releases the layer and the buffers.
    ~InfiniteGrid();

    InfiniteGrid(const InfiniteGrid&) = delete;            ///< Not copyable: owns GPU resources.
    InfiniteGrid& operator=(const InfiniteGrid&) = delete; ///< Not copyable: owns GPU resources.

    /// @brief Whether both pipelines were built.
    /// @return True if addPasses() can draw.
    [[nodiscard]] bool ready() const
    {
        return m_compute.has_value() && m_composite.has_value();
    }

    /// @brief Adds the grid's two passes: after the scene has drawn its depth and colour, before the tone curve.
    /// @param graph        The frame's graph.
    /// @param frameSlot    IRhiDevice::frameSlot().
    /// @param frame        The camera: view, projection and cameraPosition.
    /// @param color        The scene's colour in the graph.
    /// @param colorTexture The same texture.
    /// @param depth        The scene's depth in the graph (GpuScene::depthResource()).
    /// @param depthTexture The same texture.
    /// @param width        The targets' width in pixels.
    /// @param height       Their height.
    /// @param plane        The plane it lies on.
    /// @param scale        What the cell size follows: an orthographic view's height, or 0 for the camera's distance.
    void addPasses(Renderer::RenderGraph& graph, std::uint32_t frameSlot, const Shader::FrameConstants& frame,
                   Renderer::GraphResource color, Rhi::TextureHandle colorTexture, Renderer::GraphResource depth,
                   Rhi::TextureHandle depthTexture, std::uint32_t width, std::uint32_t height,
                   GridPlane plane = GridPlane::Ground, float scale = 0.0F);

    /// @brief The constants for a camera, as addPasses() writes them (heap indices left 0). For tests.
    /// @param frame  The camera.
    /// @param width  The layer's width.
    /// @param height Its height.
    /// @param plane  The plane.
    /// @param scale  An orthographic view's height; 0 for the camera's distance from the plane.
    /// @return The constants.
    [[nodiscard]] static GridConstants constantsFor(const Shader::FrameConstants& frame, std::uint32_t width,
                                                    std::uint32_t height, GridPlane plane = GridPlane::Ground,
                                                    float scale = 0.0F);

private:
    /// @brief Destroys the layer and the buffers (a backend switch, or the end).
    /// @param device The device they were made on.
    void release(Rhi::IRhiDevice& device);

    Renderer::RenderDevice& m_device;
    Renderer::PipelineLibrary& m_pipelines;
    Log::Logger& m_log;
    std::optional<Renderer::PipelineId> m_compute;
    std::optional<Renderer::PipelineId> m_composite;
    Rhi::TextureHandle m_layer;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    /// The layer's state from the last frame: Undefined when new, then ShaderRead (the composite's), so the next
    /// frame's write waits for the last frame's read.
    Rhi::ResourceState m_layerState = Rhi::ResourceState::Undefined;
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_constants{}; ///< GridConstants, per frame slot.
    Renderer::DeviceUser m_deviceUser; ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
