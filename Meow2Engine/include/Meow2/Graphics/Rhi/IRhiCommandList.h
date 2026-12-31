/// @file
/// @brief The list of GPU work recorded for one frame.

#pragma once

#include <Meow2/Graphics/Rhi/IRhiUpscaler.h>
#include <Meow2/Graphics/Rhi/RhiTypes.h>
#include <Meow2/Graphics/Shader/BindlessLayout.h>
#include <Meow2/Math/Color.h>

#include <array>
#include <cstdint>
#include <optional>

namespace Meow2::Rhi
{
class IRhiSwapchain;

/// @brief What to draw to with beginRendering(). Plain data. The targets must be in ResourceState::ColorTarget and
///        ResourceState::DepthTarget.
struct RenderTargets
{
    TextureHandle color{}; ///< The (first) colour target; unset for a depth-only pass (`depth` then sets the size).
    /// @brief More colour targets, drawn to at once (a G-buffer): SV_Target1 onwards, in order; an unset handle ends
    /// the
    ///        list. All targets are the first one's size. The pipeline's GraphicsPipelineDesc::extraColorFormats match.
    std::array<TextureHandle, c_maxColorTargets - 1> extraColors{};
    std::optional<Math::Color> clearColor{}; ///< Clear every colour target to this; empty keeps what's there.
    TextureHandle depth{};                   ///< The depth target; an unset handle means none.
    std::optional<float> clearDepth{};       ///< Clear to this (0 is far, reversed Z); empty keeps what's there.
};

/// @brief Records GPU work.
///
/// Owned by the device and valid from IRhiDevice::beginFrame() to IRhiDevice::endFrame(). Nothing is bound except the
/// heap, which is always bound: a draw needs a pipeline and push constants, and shaders fetch the rest by index
/// (techstack.md §11). Barriers are explicit, because the caller knows how a resource moves between states.
/// @par Thread safety
/// Not thread-safe. Record on one thread at a time.
class IRhiCommandList
{
public:
    /// @brief Destroyed by its device.
    virtual ~IRhiCommandList() = default;

    IRhiCommandList(const IRhiCommandList&) = delete;            ///< Not copyable.
    IRhiCommandList& operator=(const IRhiCommandList&) = delete; ///< Not copyable.

    /// @brief Starts drawing to a swapchain's current image. The viewport and scissor cover it.
    /// @param swapchain The swapchain.
    /// @param clear     Linear colour to clear to; the image format applies the sRGB encoding. Empty keeps what's
    /// there.
    /// @pre IRhiDevice::acquire() returned true for it this frame (asserted).
    virtual void beginRendering(IRhiSwapchain& swapchain, std::optional<Math::Color> clear) = 0;

    /// @brief Starts drawing to a swapchain's current image, with a depth target.
    /// @param swapchain  The swapchain.
    /// @param clear      Linear colour to clear to; empty keeps what's there.
    /// @param depth      The depth target, in ResourceState::DepthTarget.
    /// @param clearDepth Depth to clear to (0 is far, reversed Z); empty keeps what's there.
    /// @pre IRhiDevice::acquire() returned true for it this frame (asserted).
    virtual void beginRendering(IRhiSwapchain& swapchain, std::optional<Math::Color> clear, TextureHandle depth,
                                std::optional<float> clearDepth) = 0;

    /// @brief Starts drawing to textures. The viewport and scissor cover the colour target.
    /// @param targets The targets.
    virtual void beginRendering(const RenderTargets& targets) = 0;

    /// @brief Ends drawing to the current targets.
    virtual void endRendering() = 0;

    /// @brief Selects a graphics or compute pipeline.
    /// @param pipeline The pipeline.
    virtual void setPipeline(PipelineHandle pipeline) = 0;

    /// @brief Opens a named region, shown by RenderDoc, PIX and Nsight, and as a GPU zone in Tracy.
    /// @param name The name; copied.
    virtual void beginMarker(const char* name) = 0;

    /// @brief Closes the region opened last.
    virtual void endMarker() = 0;

    /// @brief Sets the 16 bytes every shader reads as `g_push`.
    /// @param constants The indices.
    virtual void setPushConstants(const Shader::PushConstants& constants) = 0;

    /// @brief Draws without a vertex buffer: shaders fetch their vertices with SV_VertexID.
    /// @param vertexCount   Vertices per instance.
    /// @param instanceCount Instances.
    /// @note There's no first vertex: D3D12's SV_VertexID leaves it out while Vulkan's includes it. Pass an offset in
    ///       the push constants instead.
    virtual void draw(std::uint32_t vertexCount, std::uint32_t instanceCount = 1) = 0;

    /// @brief Clips the following draws to a rectangle. beginRendering() resets it to the whole target.
    /// @param rect The rectangle, inside the target.
    /// @pre Inside beginRendering() (asserted).
    virtual void setScissor(const ScissorRect& rect) = 0;

    /// @brief Draws what the GPU decided to draw: `count` holds how many Shader::IndirectDraw records in `draws` to
    /// run.
    /// @param draws   The draws; in ResourceState::IndirectArgs.
    /// @param count   One `uint`; in ResourceState::IndirectArgs.
    /// @param maxDraws The most it may run.
    /// @param drawOffset  Byte offset of the first Shader::IndirectDraw in `draws`; a multiple of its size.
    /// @param countOffset Byte offset of the count in `count`; a multiple of 4.
    virtual void drawIndirectCount(BufferHandle draws, BufferHandle count, std::uint32_t maxDraws,
                                   std::uint64_t drawOffset = 0, std::uint64_t countOffset = 0) = 0;

    /// @brief Runs the current mesh pipeline: `x × y × z` task shader groups, or mesh shader groups without a task
    ///        shader.
    /// @param x Groups along X; at most 65535 per dimension, 4194304 (2^22) in all.
    /// @param y Groups along Y.
    /// @param z Groups along Z.
    /// @pre RhiAdapterInfo::meshShaders; inside beginRendering().
    virtual void dispatchMesh(std::uint32_t x, std::uint32_t y = 1, std::uint32_t z = 1) = 0;

    /// @brief Runs the current mesh pipeline with group counts the GPU wrote: three `uint`s (x, y, z), with the same
    ///        limits as dispatchMesh().
    /// @param arguments The buffer; in ResourceState::IndirectArgs.
    /// @param offset    Byte offset of x; a multiple of 4.
    /// @pre RhiAdapterInfo::meshShaders; inside beginRendering().
    virtual void dispatchMeshIndirect(BufferHandle arguments, std::uint64_t offset = 0) = 0;

    /// @brief Runs the current compute pipeline.
    /// @param x Thread groups along X.
    /// @param y Thread groups along Y.
    /// @param z Thread groups along Z.
    virtual void dispatch(std::uint32_t x, std::uint32_t y = 1, std::uint32_t z = 1) = 0;

    /// @brief Builds a mesh structure from triangles, replacing what it held. Once per structure, whose building memory
    ///        is freed afterwards, unless it was made `dynamic`.
    /// @param structure The structure; its buffer in ResourceState::AccelerationWrite. Any state is fine the first
    /// time.
    /// @param positions AccelerationStructureDesc::vertexCount positions, three floats each, tightly packed; an Upload
    ///                  buffer, or in ResourceState::AccelerationInput.
    /// @param indices   AccelerationStructureDesc::indexCount 32-bit indices; the same.
    /// @pre Outside beginRendering() (asserted).
    virtual void buildMeshStructure(AccelerationStructureHandle structure, BufferHandle positions,
                                    BufferHandle indices) = 0;

    /// @brief Builds a scene structure from instance records, replacing what it held.
    /// @param structure The structure; its buffer in ResourceState::AccelerationWrite, and every mesh structure it uses
    ///                  in ResourceState::AccelerationRead.
    /// @param instances RayInstance records; an Upload buffer, or in ResourceState::AccelerationInput.
    /// @param count     How many; at most AccelerationStructureDesc::maxInstances (asserted).
    /// @pre Outside beginRendering() (asserted).
    virtual void buildSceneStructure(AccelerationStructureHandle structure, BufferHandle instances,
                                     std::uint32_t count) = 0;

    /// @brief Rebuilds a full-size picture from this frame and the ones before.
    /// @param upscaler The view's upscaler, from the same device.
    /// @param inputs   The frame's textures, in the states UpscaleInputs names, with the sizes the upscaler was made
    /// for.
    /// @return False if the upscaler refused; the output is then undefined, and the reason is logged.
    /// @pre Outside beginRendering() (asserted).
    /// @note Set the pipeline again afterwards: the upscaler uses its own.
    virtual bool upscale(IRhiUpscaler& upscaler, const UpscaleInputs& inputs) = 0;

    /// @brief Makes earlier work on a buffer finish before later work on it starts.
    /// @param buffer The buffer.
    /// @param from   What it was used for.
    /// @param to     What it's used for next.
    virtual void barrier(BufferHandle buffer, ResourceState from, ResourceState to) = 0;

    /// @brief Makes earlier work on a texture finish before later work on it starts, and changes its layout.
    /// @param texture The texture. Every mip level changes together.
    /// @param from    What it was used for.
    /// @param to      What it's used for next.
    virtual void barrier(TextureHandle texture, ResourceState from, ResourceState to) = 0;

    /// @brief Orders colour writes to a swapchain image: everything drawn to it before, by any earlier list, finishes
    ///        before anything drawn after. Needed when two passes in different lists draw to the same swapchain (the
    ///        scene, then the UI). Swapchain images stay ResourceState::ColorTarget for the whole frame.
    /// @param swapchain The swapchain, acquired this frame.
    /// @pre Outside beginRendering() (asserted).
    virtual void barrier(IRhiSwapchain& swapchain) = 0;

    /// @brief Fills a whole buffer with one 32-bit value.
    /// @param buffer The buffer; in ResourceState::CopyTarget.
    /// @param value  The value.
    virtual void fillBuffer(BufferHandle buffer, std::uint32_t value) = 0;

    /// @brief Copies bytes between buffers.
    /// @param source       Read from; in ResourceState::CopySource, or an Upload buffer.
    /// @param target       Written to; in ResourceState::CopyTarget.
    /// @param size         Bytes.
    /// @param sourceOffset Where to start reading.
    /// @param targetOffset Where to start writing.
    virtual void copyBuffer(BufferHandle source, BufferHandle target, std::uint64_t size,
                            std::uint64_t sourceOffset = 0, std::uint64_t targetOffset = 0) = 0;

    /// @brief Copies tightly packed pixels from a buffer to one mip level of a texture; all its slices, one after the
    ///        other, if it's 3D.
    /// @param source       Read from.
    /// @param target       Written to; in ResourceState::CopyTarget.
    /// @param mipLevel     Which level; its size is the texture's halved `mipLevel` times (at least 1).
    /// @param sourceOffset Where the level's pixels start in `source`, in bytes; a multiple of 4.
    virtual void copyBufferToTexture(BufferHandle source, TextureHandle target, std::uint32_t mipLevel = 0,
                                     std::uint64_t sourceOffset = 0) = 0;

    /// @brief Copies a texture's first mip level to a buffer, tightly packed; all its slices, one after the other, if
    ///        it's 3D.
    /// @param source Read from; in ResourceState::CopySource.
    /// @param target Written to; in ResourceState::CopyTarget.
    virtual void copyTextureToBuffer(TextureHandle source, BufferHandle target) = 0;

    /// @brief Copies a swapchain's current image to a buffer, tightly packed: what the window shows, UI included, for
    ///        screenshots. 4 bytes per pixel in the swapchain's format (IRhiSwapchain::format(): BGRA8 sRGB on
    ///        Windows).
    /// @param swapchain The swapchain, acquired; its image stays ResourceState::ColorTarget before and after (the copy
    ///                  moves it to a copy source and back).
    /// @param target    Written to; in ResourceState::CopyTarget, at least width × height × 4 bytes.
    /// @pre Between passes (not inside beginRendering()).
    virtual void copySwapchainToBuffer(IRhiSwapchain& swapchain, BufferHandle target) = 0;

protected:
    /// @brief Only backends create command lists.
    IRhiCommandList() = default;
};
/// @brief Opens a marker for a scope.
/// @par Thread safety
/// Use on the thread recording the list.
class ScopedMarker
{
public:
    /// @brief Opens the marker.
    /// @param list The list; must outlive this object.
    /// @param name The name; copied.
    ScopedMarker(IRhiCommandList& list, const char* name)
        : m_list(list)
    {
        m_list.beginMarker(name);
    }

    /// @brief Closes the marker.
    ~ScopedMarker()
    {
        m_list.endMarker();
    }

    ScopedMarker(const ScopedMarker&) = delete;            ///< Not copyable.
    ScopedMarker& operator=(const ScopedMarker&) = delete; ///< Not copyable.

private:
    IRhiCommandList& m_list;
};
} // namespace Meow2::Rhi
