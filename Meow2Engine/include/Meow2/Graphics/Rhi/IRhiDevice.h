/// @file
/// @brief The RHI's entry point: one GPU, the frames sent to it and the objects created on it.

#pragma once

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Graphics/Rhi/IRhiCommandList.h>
#include <Meow2/Graphics/Rhi/IRhiSwapchain.h>
#include <Meow2/Graphics/Rhi/IRhiUpscaler.h>
#include <Meow2/Graphics/Rhi/RhiTypes.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Meow2::Rhi
{
/// @brief One GPU behind one graphics API. The RHI uses virtual interfaces because the backend is chosen at runtime
///        and can change while the app runs (techstack.md §3, §11).
///
/// A frame runs in this order:
/// @code
/// IRhiCommandList* list = *device->beginFrame();        // waits until a frame slot is free
/// if (device->acquire(*swapchain))                      // false: nothing to draw to right now
/// {
///     list->beginRendering(*swapchain, Colors::c_black);
///     list->endRendering();
/// }
/// device->endFrame();                                   // submits, then shows every acquired swapchain
/// @endcode
/// Only one Vulkan device can exist at a time, because volk keeps its function pointers in globals. A device that's
/// lost (a GPU crash, a driver reset) logs what the API can say about it, then fails every later frame.
/// @par Thread safety
/// Frames (beginFrame(), endFrame(), submitting, swapchains) belong to the thread that renders. Buffers, textures,
/// samplers and pipelines can be made, looked up and destroyed on any thread, also during a frame: the device guards
/// them itself. Command lists are recorded one thread each.
/// @see techstack.md §11, docs/wiki/Rhi.md
class IRhiDevice
{
public:
    /// @brief Waits for the GPU and destroys the device.
    /// @pre Every swapchain is gone (asserted).
    virtual ~IRhiDevice() = default;

    IRhiDevice(const IRhiDevice&) = delete;            ///< Not copyable.
    IRhiDevice& operator=(const IRhiDevice&) = delete; ///< Not copyable.

    /// @brief Which API this device uses.
    /// @return The backend.
    [[nodiscard]] virtual RhiBackend backend() const = 0;

    /// @brief The GPU it runs on.
    /// @return Its name and API version.
    [[nodiscard]] virtual const RhiAdapterInfo& adapter() const = 0;

    /// @brief Creates a swapchain for a window.
    /// @param desc Window and size. A size of 0 makes a swapchain with no images until resize().
    /// @return The swapchain, or an error (e.g. this GPU can't show that window).
    /// @pre The device was created with RhiDeviceDesc::presentation.
    [[nodiscard]] virtual Result<std::unique_ptr<IRhiSwapchain>> createSwapchain(const RhiSwapchainDesc& desc) = 0;

    /// @brief Starts a frame, waiting until the GPU has finished the oldest frame in flight.
    /// @return The command list for this frame, or an error if the device was lost.
    /// @pre No frame is being recorded (asserted).
    [[nodiscard]] virtual Result<IRhiCommandList*> beginFrame() = 0;

    /// @brief Takes the next image of a swapchain for this frame.
    /// @param swapchain The swapchain. Call at most once per frame.
    /// @return True if the image can be drawn to. False if there's nothing to draw to (minimised, or it needs a
    ///         resize); skip drawing to it this frame.
    /// @pre A frame is being recorded (asserted).
    [[nodiscard]] virtual bool acquire(IRhiSwapchain& swapchain) = 0;

    /// @brief A command list for one job, recording alongside others this frame.
    ///
    /// Each job records into its own list, and endFrame() submits them in the order it's given, so the order jobs
    /// finish in doesn't matter. The heap is bound in every list; pipelines and push constants aren't shared.
    /// @param threadIndex JobSystem::threadIndex() of the calling thread; < RhiDeviceDesc::recordingThreads.
    /// @return The list, valid until endFrame(), or an error if the API refuses.
    /// @pre A frame is being recorded (asserted).
    /// @note Safe from several threads at once, as long as each passes its own index.
    [[nodiscard]] virtual Result<IRhiCommandList*> commandList(std::uint32_t threadIndex) = 0;

    /// @brief Which frame slot is being recorded, for per-frame resources.
    /// @return A number below c_maxFramesInFlight. After beginFrame(), the GPU has finished the last frame in this
    /// slot.
    [[nodiscard]] virtual std::uint32_t frameSlot() const = 0;

    /// @brief Submits the frame to the GPU and shows every acquired swapchain.
    /// @param lists Every list from commandList(), in the order the GPU should run them. They run after the list from
    ///              beginFrame(), all in one submit.
    /// @return An error if the device was lost.
    /// @pre A frame is being recorded, and every job has finished recording (asserted).
    [[nodiscard]] virtual Result<void> endFrame(std::span<IRhiCommandList* const> lists = {}) = 0;

    /// @brief Waits until the GPU has finished everything.
    virtual void waitIdle() = 0;

    /// @brief How many errors the API's validation layer has reported. Tests require it to stay 0.
    /// @return The count; always 0 without validation. May be read from any thread.
    [[nodiscard]] virtual std::uint64_t validationErrorCount() const = 0;

    /// @brief Whether the validation layer is running.
    /// @return False if it wasn't asked for or isn't installed.
    [[nodiscard]] virtual bool validationActive() const = 0;

    /// @brief Creates a buffer and gives it a slot in the heap.
    /// @param desc Size and memory type.
    /// @return The handle, or an error (out of memory, or the heap is full).
    /// @note Thread-safe.
    [[nodiscard]] virtual Result<BufferHandle> createBuffer(const BufferDesc& desc) = 0;

    /// @brief Destroys a buffer. The handle stops working at once; the GPU object and its heap slot stay until the GPU
    ///        has finished every frame that could use it.
    /// @param buffer The buffer. A stale handle is ignored.
    /// @note Thread-safe.
    virtual void destroy(BufferHandle buffer) = 0;

    /// @brief A buffer's memory, for RhiMemory::Upload and RhiMemory::Readback buffers.
    /// @param buffer The buffer.
    /// @return Its bytes, valid until it's destroyed; empty for a RhiMemory::GpuOnly buffer or a stale handle.
    /// @note Thread-safe.
    [[nodiscard]] virtual std::span<std::byte> mappedMemory(BufferHandle buffer) = 0;

    /// @brief A buffer's heap slot, for `ResourceDescriptorHeap[index]` as a (RW)ByteAddressBuffer.
    /// @param buffer The buffer.
    /// @return The index; c_invalidBindlessIndex for a stale handle.
    /// @note Thread-safe.
    [[nodiscard]] virtual std::uint32_t bindlessIndex(BufferHandle buffer) = 0;

    /// @brief A buffer's writable heap slot, for `ResourceDescriptorHeap[index]` as a RWByteAddressBuffer.
    ///
    /// D3D12 keeps read and write views in separate slots; on Vulkan this is the same slot as bindlessIndex().
    /// @param buffer The buffer, in RhiMemory::GpuOnly memory: the other kinds can't be written by shaders on D3D12.
    /// @return The index; c_invalidBindlessIndex for a stale handle or a buffer shaders can't write.
    /// @note Thread-safe.
    [[nodiscard]] virtual std::uint32_t bindlessStorageIndex(BufferHandle buffer) = 0;

    /// @brief Creates an acceleration structure: memory for it and for building it, but nothing in it yet.
    /// @param desc What it will hold.
    /// @return The handle, or an error (out of memory, or the heap is full).
    /// @pre RhiAdapterInfo::rayQueries (asserted).
    /// @note Thread-safe.
    [[nodiscard]] virtual Result<AccelerationStructureHandle>
    createAccelerationStructure(const AccelerationStructureDesc& desc) = 0;

    /// @brief Destroys an acceleration structure once the GPU has finished with it.
    /// @param structure The structure. A stale handle is ignored.
    /// @note Thread-safe.
    virtual void destroy(AccelerationStructureHandle structure) = 0;

    /// @brief A scene structure's heap slot, for `ResourceDescriptorHeap[index]` as a RaytracingAccelerationStructure.
    /// @param structure The structure.
    /// @return The index; c_invalidBindlessIndex for a stale handle.
    /// @note Thread-safe.
    [[nodiscard]] virtual std::uint32_t bindlessIndex(AccelerationStructureHandle structure) = 0;

    /// @brief Where a mesh structure is in GPU memory, for RayInstance::mesh. Ask again after a backend switch.
    /// @param structure The structure.
    /// @return The address; 0 for a stale handle.
    /// @note Thread-safe.
    [[nodiscard]] virtual std::uint64_t accelerationStructureAddress(AccelerationStructureHandle structure) = 0;

    /// @brief The buffer an acceleration structure lives in, for barriers (ResourceState::AccelerationWrite and
    ///        AccelerationRead) and the render graph. The structure owns it: don't destroy, copy or map it.
    /// @param structure The structure.
    /// @return The buffer; an unset handle for a stale structure.
    /// @note Thread-safe.
    [[nodiscard]] virtual BufferHandle accelerationStructureBuffer(AccelerationStructureHandle structure) = 0;

    /// @brief Creates an upscaler for one view (AMD's FSR), which takes a moment: it compiles its pipelines.
    /// @param desc The sizes.
    /// @return The upscaler; ErrorCode::Unsupported if this build has none, its DLLs aren't in
    ///         RhiDeviceDesc::upscalerFolder, or the GPU can't run it.
    [[nodiscard]] virtual Result<std::unique_ptr<IRhiUpscaler>> createUpscaler(const UpscalerDesc& desc) = 0;

    /// @brief Creates a texture and gives it a slot in the heap. It starts in ResourceState::Undefined.
    /// @param desc Size and format.
    /// @return The handle, or an error.
    /// @note Thread-safe.
    [[nodiscard]] virtual Result<TextureHandle> createTexture(const TextureDesc& desc) = 0;

    /// @brief Destroys a texture, with the same delay as destroy(BufferHandle).
    /// @param texture The texture. A stale handle is ignored.
    /// @note Thread-safe.
    virtual void destroy(TextureHandle texture) = 0;

    /// @brief What a texture is: its size, mip levels and format.
    /// @param texture A live texture.
    /// @return Its description; zeros for a stale handle (asserted in Debug).
    /// @note Thread-safe, like resource creation.
    [[nodiscard]] virtual TextureInfo textureInfo(TextureHandle texture) = 0;

    /// @brief A texture's heap slot, for `ResourceDescriptorHeap[index]` as a Texture2D.
    /// @param texture The texture.
    /// @return The index; c_invalidBindlessIndex for a stale handle. A depth texture reads as one float (its depth).
    /// @note Thread-safe.
    [[nodiscard]] virtual std::uint32_t bindlessIndex(TextureHandle texture) = 0;

    /// @brief The writable heap slot of one mip level of a texture, for `ResourceDescriptorHeap[index]` as a
    ///        RWTexture2D.
    ///
    /// Every level has its own: a storage view covers exactly one level (Vulkan requires it), so a shader writing
    /// level 3 uses level 3's index, and one reading level 2 to build level 3 can read it through level 2's.
    /// @param texture  The texture, created with TextureDesc::storage.
    /// @param mipLevel The level; below the texture's TextureDesc::mipLevels.
    /// @return The index; c_invalidBindlessIndex for a texture without storage, a stale handle or a level out of range.
    /// @note Thread-safe.
    [[nodiscard]] virtual std::uint32_t bindlessStorageIndex(TextureHandle texture, std::uint32_t mipLevel = 0) = 0;

    /// @brief Creates a sampler and gives it a slot in the sampler heap.
    /// @param desc Filtering and addressing.
    /// @return The handle, or an error.
    /// @note Thread-safe.
    [[nodiscard]] virtual Result<SamplerHandle> createSampler(const SamplerDesc& desc) = 0;

    /// @brief Destroys a sampler, with the same delay as destroy(BufferHandle).
    /// @param sampler The sampler. A stale handle is ignored.
    /// @note Thread-safe.
    virtual void destroy(SamplerHandle sampler) = 0;

    /// @brief A sampler's slot, for `SamplerDescriptorHeap[index]`.
    /// @param sampler The sampler.
    /// @return The index; for a stale handle, c_defaultSamplerIndex.
    /// @note Thread-safe.
    [[nodiscard]] virtual std::uint32_t bindlessIndex(SamplerHandle sampler) = 0;

    /// @brief Creates a graphics pipeline. This is where the driver compiles shaders for the exact GPU, so it's slow
    ///        unless the pipeline cache already has the result: create pipelines up front.
    /// @param desc Shaders and targets.
    /// @return The handle, or an error.
    /// @note Thread-safe.
    [[nodiscard]] virtual Result<PipelineHandle> createGraphicsPipeline(const GraphicsPipelineDesc& desc) = 0;

    /// @brief Creates a compute pipeline.
    /// @param desc The shader.
    /// @return The handle, or an error.
    /// @note Thread-safe.
    [[nodiscard]] virtual Result<PipelineHandle> createComputePipeline(const ComputePipelineDesc& desc) = 0;

    /// @brief Destroys a pipeline, with the same delay as destroy(BufferHandle).
    /// @param pipeline The pipeline. A stale handle is ignored.
    /// @note Thread-safe.
    virtual void destroy(PipelineHandle pipeline) = 0;

    /// @brief What the driver has compiled so far, to save and pass to the next run through
    ///        RhiDeviceDesc::pipelineCache.
    /// @return The bytes; empty if there's nothing or the driver refused.
    /// @note Thread-safe.
    [[nodiscard]] virtual std::vector<std::byte> pipelineCacheData() = 0;

    /// @brief How much GPU memory is in use.
    /// @return The driver's totals, and what this device's buffers and textures use per tag.
    /// @note Thread-safe.
    [[nodiscard]] virtual GpuMemoryStats memoryStats() = 0;

    /// @brief Times every marked pass on the GPU from the next frame on, or stops. Off at first.
    /// @param on Whether to. It costs two small GPU commands per pass.
    /// @note On the thread that runs frames.
    virtual void setGpuTiming(bool on) = 0;

    /// @brief Where the time went: the CPU's waiting in the last finished frame, and the GPU's passes in the newest
    ///        frame it was done with when this one began (c_maxFramesInFlight frames ago).
    /// @return The times; no passes unless setGpuTiming() is on and the GPU can time them.
    /// @note On the thread that runs frames.
    [[nodiscard]] virtual FrameTimings frameTimings() const = 0;

protected:
    /// @brief Only backends create devices; use createRhiDevice().
    IRhiDevice() = default;
};

/// @brief Creates a device on the best GPU that meets the engine's requirements.
/// @param desc Backend and options.
/// @param log  Receives validation messages and device information. Must outlive the device.
/// @return The device. ErrorCode::Unsupported if the backend isn't built in or no GPU qualifies, in which case the
///         message names each GPU and what it's missing.
[[nodiscard]] Result<std::unique_ptr<IRhiDevice>> createRhiDevice(const RhiDeviceDesc& desc, Log::Logger& log);
} // namespace Meow2::Rhi
