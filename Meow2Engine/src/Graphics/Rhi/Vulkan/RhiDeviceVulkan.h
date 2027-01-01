/// @file
/// @brief The Vulkan device.

#pragma once

#include "Graphics/Rhi/Vulkan/RhiGpuProfilerVulkan.h"
#include "Graphics/Rhi/Vulkan/RhiGpuTimerVulkan.h"
#include "Meow2/Graphics/Rhi/IRhiDevice.h"

// volk must come first, or VMA leaves out its volk import function.
// clang-format off
#include <volk.h>
#include <vk_mem_alloc.h>
// clang-format on

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <shared_mutex>
#include <span>
#include <string_view>
#include <vector>

namespace Meow2::Rhi
{
class RhiDeviceVulkan;
class FfxLibrary;
class RhiSwapchainVulkan;

/// @brief The name of a Vulkan result, for error messages.
/// @param result The result.
/// @return Its name, or `VkResult` for a value this function doesn't list.
[[nodiscard]] std::string_view vulkanResultName(VkResult result);

/// @brief The Vulkan format of an RHI format.
/// @param format The format.
/// @return The Vulkan format; VK_FORMAT_UNDEFINED for RhiFormat::Unknown.
[[nodiscard]] VkFormat vulkanFormat(RhiFormat format);

/// @brief A buffer's Vulkan objects. Plain data.
struct BufferVulkan
{
    VkBuffer buffer = VK_NULL_HANDLE;         ///< The buffer.
    VmaAllocation allocation = nullptr;       ///< Its memory.
    std::byte* mapped = nullptr;              ///< Mapped address; null for GPU-only memory.
    std::uint64_t size = 0;                   ///< Size in bytes.
    Memory::MemTag tag = Memory::MemTag::Rhi; ///< Which GpuMemoryStats counter it's in.
    std::uint64_t bytes = 0;                  ///< Memory it takes.
    std::uint32_t heapIndex = 0;              ///< Slot in the resource heap.
};

/// @brief A texture's Vulkan objects. Plain data.
struct TextureVulkan
{
    VkImage image = VK_NULL_HANDLE;                             ///< The image.
    VkImageView view = VK_NULL_HANDLE;                          ///< A view of every mip level.
    VmaAllocation allocation = nullptr;                         ///< Its memory.
    VkFormat format = VK_FORMAT_UNDEFINED;                      ///< Its format.
    RhiFormat rhiFormat = RhiFormat::Unknown;                   ///< The same, as the engine names it.
    VkExtent2D extent{};                                        ///< Size in pixels.
    std::uint32_t slices = 1;                                   ///< Depth of a 3D texture; 1 for a 2D one.
    std::uint32_t mipLevels = 1;                                ///< Mip levels.
    std::uint32_t samples = 1;                                  ///< Samples per pixel.
    bool depth = false;                                         ///< A depth format.
    std::uint32_t heapIndex = 0;                                ///< Sampled slot in the resource heap.
    std::array<std::uint32_t, c_maxMipLevels> storageIndices{}; ///< Writable slot of each mip level; 0 if none.
    std::array<VkImageView, c_maxMipLevels> storageViews{};     ///< One view per level: storage views cover one.
    Memory::MemTag tag = Memory::MemTag::Rhi;                   ///< Which GpuMemoryStats counter it's in.
    std::uint64_t bytes = 0;                                    ///< Memory it takes.
};

/// @brief A sampler's Vulkan object. Plain data.
struct SamplerVulkan
{
    VkSampler sampler = VK_NULL_HANDLE; ///< The sampler.
    std::uint32_t heapIndex = 0;        ///< Slot in the sampler heap.
};

/// @brief A pipeline's Vulkan object. Plain data.
struct PipelineVulkan
{
    VkPipeline pipeline = VK_NULL_HANDLE;                            ///< The pipeline.
    VkPipelineBindPoint bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; ///< Graphics or compute.
};

/// @brief An acceleration structure's Vulkan objects. Plain data.
struct AccelerationStructureVulkan
{
    VkAccelerationStructureKHR structure = VK_NULL_HANDLE; ///< The structure.
    BufferHandle buffer{};                                 ///< The memory it lives in.
    BufferHandle scratch{};    ///< Memory a build works in; a mesh's is freed after its one build, unless dynamic.
    std::uint64_t address = 0; ///< Its GPU address.
    AccelerationStructureKind kind = AccelerationStructureKind::Mesh; ///< A mesh or a scene.
    std::uint32_t vertexCount = 0;                                    ///< Mesh: positions.
    std::uint32_t indexCount = 0;                                     ///< Mesh: indices.
    std::uint32_t maxInstances = 0;                                   ///< Scene: the most instances.
    bool dynamic = false;                                             ///< Mesh: built more than once.
};

/// @brief Hands out slots of a descriptor heap and takes them back. Plain bookkeeping; the device locks around it.
/// @par Thread safety
/// Not thread-safe.
class HeapIndexAllocator
{
public:
    /// @brief Sets how many slots there are.
    /// @param first The first slot to hand out.
    /// @param count One past the last slot.
    void reset(std::uint32_t first, std::uint32_t count);

    /// @brief Takes a slot.
    /// @return The slot; 0 if the heap is full.
    [[nodiscard]] std::uint32_t allocate();

    /// @brief Gives a slot back. Only once the GPU can no longer use it.
    /// @param index The slot.
    void release(std::uint32_t index);

private:
    std::uint32_t m_next = 0;
    std::uint32_t m_end = 0;
    std::vector<std::uint32_t> m_free;
};

/// @brief Records into the current frame's VkCommandBuffer.
/// @par Thread safety
/// Not thread-safe.
class RhiCommandListVulkan final : public IRhiCommandList
{
public:
    /// @brief A list with nothing to record into yet.
    /// @param device The device. Must outlive the list.
    explicit RhiCommandListVulkan(RhiDeviceVulkan& device);

    /// @brief Points it at this frame's command buffer.
    /// @param commandBuffer The command buffer, which is recording.
    void setCommandBuffer(VkCommandBuffer commandBuffer)
    {
        m_commandBuffer = commandBuffer;
    }

    /// @brief The command buffer.
    /// @return The handle.
    [[nodiscard]] VkCommandBuffer commandBuffer() const
    {
        return m_commandBuffer;
    }

    /// @brief Whether a beginRendering() or a marker is still open.
    /// @return True if the list isn't ready to submit.
    [[nodiscard]] bool isOpen() const
    {
        return m_rendering || m_openMarkers != 0;
    }

    void beginRendering(IRhiSwapchain& swapchain, std::optional<Math::Color> clear) override;
    void beginRendering(IRhiSwapchain& swapchain, std::optional<Math::Color> clear, TextureHandle depth,
                        std::optional<float> clearDepth) override;
    void beginRendering(const RenderTargets& targets) override;
    void endRendering() override;
    void setPipeline(PipelineHandle pipeline) override;
    void beginMarker(const char* name) override;
    void endMarker() override;
    void setPushConstants(const Shader::PushConstants& constants) override;
    void draw(std::uint32_t vertexCount, std::uint32_t instanceCount) override;
    void setScissor(const ScissorRect& rect) override;
    void drawIndirectCount(BufferHandle draws, BufferHandle count, std::uint32_t maxDraws, std::uint64_t drawOffset,
                           std::uint64_t countOffset) override;
    void dispatch(std::uint32_t x, std::uint32_t y, std::uint32_t z) override;
    void dispatchMesh(std::uint32_t x, std::uint32_t y, std::uint32_t z) override;
    void dispatchMeshIndirect(BufferHandle arguments, std::uint64_t offset) override;
    void fillBuffer(BufferHandle buffer, std::uint32_t value) override;
    void buildMeshStructure(AccelerationStructureHandle structure, BufferHandle positions,
                            BufferHandle indices) override;
    void buildSceneStructure(AccelerationStructureHandle structure, BufferHandle instances,
                             std::uint32_t count) override;
    bool upscale(IRhiUpscaler& upscaler, const UpscaleInputs& inputs) override;
    void barrier(BufferHandle buffer, ResourceState from, ResourceState to) override;
    void barrier(TextureHandle texture, ResourceState from, ResourceState to) override;
    void barrier(IRhiSwapchain& swapchain) override;
    void copyBuffer(BufferHandle source, BufferHandle target, std::uint64_t size, std::uint64_t sourceOffset,
                    std::uint64_t targetOffset) override;
    void copyBufferToTexture(BufferHandle source, TextureHandle target, std::uint32_t mipLevel,
                             std::uint64_t sourceOffset) override;
    void copyTextureToBuffer(TextureHandle source, BufferHandle target) override;
    void copySwapchainToBuffer(IRhiSwapchain& swapchain, BufferHandle target) override;

private:
    /// @brief Starts rendering and sets the viewport and scissor to the target's size.
    /// @param colors The colour attachments, in order (one, or several for a G-buffer).
    /// @param depth  The depth attachment, or null.
    /// @param extent The targets' size.
    void startRendering(std::span<const VkRenderingAttachmentInfo> colors, const VkRenderingAttachmentInfo* depth,
                        VkExtent2D extent);

    /// @brief Waits for earlier builds: the last one of the same structure used the same scratch memory, maybe in the
    ///        frame before.
    void waitForScratch();

    /// @brief Records a build of a whole structure.
    /// @param record   The structure.
    /// @param geometry Its triangles or instances.
    /// @param count    How many of them.
    void build(const AccelerationStructureVulkan& record, const VkAccelerationStructureGeometryKHR& geometry,
               std::uint32_t count);

    RhiDeviceVulkan& m_device;
    VkCommandBuffer m_commandBuffer = VK_NULL_HANDLE;
    bool m_rendering = false;
    std::uint32_t m_openMarkers = 0;
    GpuZoneStack m_gpuZones;
    std::vector<std::uint32_t> m_timedPasses; ///< GpuTimerVulkan's number for each open marker.
};

/// @brief An instance, a device, one queue for graphics and compute, the frame loop, and the resources.
///
/// Frames are paced by one timeline semaphore: every submit signals the next value, and a frame slot is free again once
/// the value it signalled has been reached. The same counter drives deferred destruction: a destroyed object waits in
/// a queue with the value that will prove the GPU is done with it.
///
/// There's one descriptor set for everything: binding 0 is the sampler heap, binding 1 the mutable resource heap, which
/// DXC is told about with `-fvk-bind-sampler-heap` and `-fvk-bind-resource-heap`.
/// @par Thread safety
/// The frame functions are not thread-safe, except commandList() with distinct indices. Creating and destroying
/// resources, and looking them up, are, through one shared mutex that's never held across a Vulkan creation call.
class RhiDeviceVulkan final : public IRhiDevice
{
public:
    /// @brief Use create().
    /// @param log Must outlive the device.
    explicit RhiDeviceVulkan(Log::Logger& log);

    /// @brief Connects to Vulkan and picks a GPU.
    /// @param desc Options.
    /// @param log  Must outlive the device.
    /// @return The device or an error.
    [[nodiscard]] static Result<std::unique_ptr<IRhiDevice>> create(const RhiDeviceDesc& desc, Log::Logger& log);

    ~RhiDeviceVulkan() override;

    [[nodiscard]] RhiBackend backend() const override
    {
        return RhiBackend::Vulkan;
    }
    [[nodiscard]] const RhiAdapterInfo& adapter() const override
    {
        return m_adapter;
    }
    [[nodiscard]] Result<std::unique_ptr<IRhiSwapchain>> createSwapchain(const RhiSwapchainDesc& desc) override;
    [[nodiscard]] Result<std::unique_ptr<IRhiUpscaler>> createUpscaler(const UpscalerDesc& desc) override;

    /// @brief Binds the heap, the one binding every list needs: at its start, and after a library bound its own.
    /// @param commands The command buffer.
    void bindHeap(VkCommandBuffer commands) const;
    [[nodiscard]] Result<IRhiCommandList*> beginFrame() override;
    [[nodiscard]] bool acquire(IRhiSwapchain& swapchain) override;
    [[nodiscard]] Result<IRhiCommandList*> commandList(std::uint32_t threadIndex) override;
    [[nodiscard]] std::uint32_t frameSlot() const override
    {
        return m_frameIndex;
    }
    [[nodiscard]] Result<void> endFrame(std::span<IRhiCommandList* const> lists) override;
    void waitIdle() override;
    [[nodiscard]] std::uint64_t validationErrorCount() const override
    {
        return m_validationErrors.load();
    }
    [[nodiscard]] bool validationActive() const override
    {
        return m_messenger != VK_NULL_HANDLE;
    }

    [[nodiscard]] Result<BufferHandle> createBuffer(const BufferDesc& desc) override;
    void destroy(BufferHandle buffer) override;
    [[nodiscard]] std::span<std::byte> mappedMemory(BufferHandle buffer) override;
    [[nodiscard]] std::uint32_t bindlessIndex(BufferHandle buffer) override;
    [[nodiscard]] Result<AccelerationStructureHandle>
    createAccelerationStructure(const AccelerationStructureDesc& desc) override;
    void destroy(AccelerationStructureHandle structure) override;
    [[nodiscard]] std::uint32_t bindlessIndex(AccelerationStructureHandle structure) override;
    [[nodiscard]] std::uint64_t accelerationStructureAddress(AccelerationStructureHandle structure) override;
    [[nodiscard]] BufferHandle accelerationStructureBuffer(AccelerationStructureHandle structure) override;

    /// @brief Looks up an acceleration structure.
    /// @param handle The structure.
    /// @return A copy of its record.
    [[nodiscard]] AccelerationStructureVulkan structure(AccelerationStructureHandle handle);

    /// @brief Takes a mesh structure's building memory once its build is recorded, and frees it after the GPU is done.
    /// @param handle The structure.
    void releaseScratch(AccelerationStructureHandle handle);

    /// @brief What an acceleration structure build's scratch address must be a multiple of.
    /// @return The alignment in bytes.
    [[nodiscard]] std::uint32_t scratchAlignment() const
    {
        return m_scratchAlignment;
    }
    [[nodiscard]] std::uint32_t bindlessStorageIndex(BufferHandle buffer) override
    {
        return bindlessIndex(buffer); // one storage-buffer descriptor serves reads and writes
    }
    [[nodiscard]] Result<TextureHandle> createTexture(const TextureDesc& desc) override;
    void destroy(TextureHandle texture) override;
    [[nodiscard]] std::uint32_t bindlessIndex(TextureHandle texture) override;
    [[nodiscard]] TextureInfo textureInfo(TextureHandle texture) override;
    [[nodiscard]] std::uint32_t bindlessStorageIndex(TextureHandle texture, std::uint32_t mipLevel) override;
    [[nodiscard]] Result<SamplerHandle> createSampler(const SamplerDesc& desc) override;
    void destroy(SamplerHandle sampler) override;
    [[nodiscard]] std::uint32_t bindlessIndex(SamplerHandle sampler) override;
    [[nodiscard]] Result<PipelineHandle> createGraphicsPipeline(const GraphicsPipelineDesc& desc) override;
    [[nodiscard]] Result<PipelineHandle> createComputePipeline(const ComputePipelineDesc& desc) override;
    void destroy(PipelineHandle pipeline) override;
    [[nodiscard]] std::vector<std::byte> pipelineCacheData() override;
    [[nodiscard]] GpuMemoryStats memoryStats() override;
    void setGpuTiming(bool on) override
    {
        m_gpuTimer.setWanted(on);
    }
    [[nodiscard]] FrameTimings frameTimings() const override
    {
        return m_timings;
    }

    /// @brief The instance.
    /// @return The handle.
    [[nodiscard]] VkInstance instance() const
    {
        return m_instance;
    }

    /// @brief The chosen GPU.
    /// @return The handle.
    [[nodiscard]] VkPhysicalDevice physicalDevice() const
    {
        return m_physicalDevice;
    }

    /// @brief The logical device.
    /// @return The handle.
    [[nodiscard]] VkDevice device() const
    {
        return m_device;
    }

    /// @brief The family of the only queue.
    /// @return The index.
    [[nodiscard]] std::uint32_t queueFamily() const
    {
        return m_queueFamily;
    }

    /// @brief The layout every pipeline shares.
    /// @return The handle.
    [[nodiscard]] VkPipelineLayout pipelineLayout() const
    {
        return m_pipelineLayout;
    }

    /// @brief The log.
    /// @return The logger.
    [[nodiscard]] Log::Logger& log()
    {
        return m_log;
    }

    /// @brief Whether a frame is being recorded.
    /// @return True between beginFrame() and endFrame().
    [[nodiscard]] bool inFrame() const
    {
        return m_inFrame;
    }

    /// @brief Names an object for validation messages and debuggers. Does nothing without VK_EXT_debug_utils.
    /// @param type   The object's type.
    /// @param handle The object, as an integer.
    /// @param name   Its name.
    void setObjectName(VkObjectType type, std::uint64_t handle, const char* name) const;

    /// @brief Counts a swapchain in, so the destructor can check they're all gone.
    void swapchainCreated()
    {
        ++m_swapchainCount;
    }

    /// @brief Counts a swapchain out.
    void swapchainDestroyed()
    {
        --m_swapchainCount;
    }

    /// @brief Forwards a validation message to the log. Called by the debug callback, on any thread.
    /// @param isError Whether it's an error rather than a warning.
    /// @param message The text.
    void onValidationMessage(bool isError, const char* message);

    /// @brief Logs what the driver knows about a lost device (`VK_EXT_device_fault`), the first time it's noticed, and
    ///        returns the error to report.
    /// @return An error saying the device was lost.
    [[nodiscard]] Error reportDeviceLoss();

    /// @brief Looks up a buffer for the command list.
    /// @param handle The handle.
    /// @return A copy of its objects; asserts on a stale handle.
    [[nodiscard]] BufferVulkan buffer(BufferHandle handle);

    /// @brief Looks up a texture for the command list.
    /// @param handle The handle.
    /// @return A copy of its objects; asserts on a stale handle.
    [[nodiscard]] TextureVulkan texture(TextureHandle handle);

    /// @brief Looks up a pipeline for the command list.
    /// @param handle The handle.
    /// @return A copy of its objects; asserts on a stale handle.
    [[nodiscard]] PipelineVulkan pipeline(PipelineHandle handle);

    /// @brief Where GPU zones go.
    /// @return The profiler.
    [[nodiscard]] GpuProfilerVulkan& gpuProfiler()
    {
        return m_gpuProfiler;
    }

    /// @brief What times passes.
    /// @return The timer.
    [[nodiscard]] GpuTimerVulkan& gpuTimer()
    {
        return m_gpuTimer;
    }

    /// @brief Whether object names and markers are available.
    /// @return True with VK_EXT_debug_utils.
    [[nodiscard]] bool hasDebugUtils() const
    {
        return m_debugUtils;
    }

private:
    /// @brief What one job thread records with in one frame slot.
    struct ThreadCommands
    {
        VkCommandPool pool = VK_NULL_HANDLE;    ///< A pool may only be used by one thread at a time.
        std::vector<VkCommandBuffer> buffers;   ///< Kept across frames.
        std::deque<RhiCommandListVulkan> lists; ///< One per buffer. A deque, so pointers to lists stay valid.
        std::size_t used = 0;                   ///< How many are in use this frame.
    };

    /// @brief One slot of the frames in flight.
    struct Frame
    {
        VkCommandPool pool = VK_NULL_HANDLE;       ///< Reset as a whole when the slot is reused.
        VkCommandBuffer commands = VK_NULL_HANDLE; ///< The frame's command buffer.
        VkCommandBuffer last = VK_NULL_HANDLE;     ///< Runs after every other list: present barriers.
        std::uint64_t submittedValue = 0;          ///< Timeline value that means the GPU is done with this slot.
        std::vector<ThreadCommands> threads;       ///< One per job thread.
    };

    /// @brief Something to destroy once the GPU has reached a timeline value.
    struct PendingDestroy
    {
        std::uint64_t value = 0;       ///< The value.
        std::function<void()> destroy; ///< Destroys the objects and gives back heap slots.
    };

    /// @brief Creates the instance and, with validation, the debug messenger.
    /// @param desc Options.
    /// @return An error if Vulkan is missing.
    [[nodiscard]] Result<void> createInstance(const RhiDeviceDesc& desc);

    /// @brief Chooses the best GPU that meets the requirements.
    /// @param desc Options.
    /// @return An error naming each GPU and what it's missing.
    [[nodiscard]] Result<void> pickPhysicalDevice(const RhiDeviceDesc& desc);

    /// @brief Creates the device, the queue, the allocator and the frame slots.
    /// @param desc Options.
    /// @return An error if Vulkan refuses.
    [[nodiscard]] Result<void> createDevice(const RhiDeviceDesc& desc);

    /// @brief Creates the heaps, the pipeline layout, the pipeline cache and the default sampler.
    /// @param desc Options.
    /// @return An error if Vulkan refuses.
    [[nodiscard]] Result<void> createBindless(const RhiDeviceDesc& desc);

    /// @brief Records an image layout change for a swapchain image.
    /// @param commands  Where to record it.
    /// @param swapchain The swapchain.
    /// @param toPresent True for attachment → present, false for undefined → attachment.
    void recordSwapchainBarrier(VkCommandBuffer commands, const RhiSwapchainVulkan& swapchain, bool toPresent);

    /// @brief Starts a command buffer and binds the heap, the one binding every list needs.
    /// @param commands The buffer.
    /// @return An error if Vulkan refuses.
    [[nodiscard]] Result<void> beginCommands(VkCommandBuffer commands);

    /// @brief Queues objects for destruction after the frames that could use them.
    /// @param destroyLater Destroys them.
    void deferDestroy(std::function<void()> destroyLater);

    /// @brief Destroys everything the GPU has finished with.
    void collectGarbage();

    /// @brief Writes a buffer into the resource heap.
    /// @param index  The slot.
    /// @param buffer The buffer.
    void writeBufferDescriptor(std::uint32_t index, VkBuffer buffer);

    /// @brief Writes an image into the resource heap.
    /// @param index The slot.
    /// @param view  The image.
    /// @param type  VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE or VK_DESCRIPTOR_TYPE_STORAGE_IMAGE.
    void writeImageDescriptor(std::uint32_t index, VkImageView view, VkDescriptorType type);

    /// @brief Creates a buffer; createBuffer() with a choice of usage.
    /// @param desc         Size and memory type.
    /// @param acceleration Whether it will hold an acceleration structure: its heap slot then describes the structure.
    /// @return The handle, or an error.
    [[nodiscard]] Result<BufferHandle> makeBuffer(const BufferDesc& desc, bool acceleration);

    /// @brief Creates a sampler object and its heap slot.
    /// @param desc The settings.
    /// @return The record, or an error.
    [[nodiscard]] Result<SamplerVulkan> makeSampler(const SamplerDesc& desc);

    Log::Logger& m_log;
    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_messenger = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_queue = VK_NULL_HANDLE;
    std::uint32_t m_queueFamily = 0;
    VmaAllocator m_allocator = VK_NULL_HANDLE;
    VkSemaphore m_timeline = VK_NULL_HANDLE;
    std::array<Frame, c_maxFramesInFlight> m_frames{};
    std::uint32_t m_frameIndex = 0;
    std::atomic<std::uint64_t> m_timelineValue{0};
    std::atomic<bool> m_inFrame{false};
    bool m_debugUtils = false;
    bool m_deviceFault = false; ///< VK_EXT_device_fault is enabled.
    std::atomic<bool> m_lost{false};
    float m_maxAnisotropy = 1.0F;
    std::uint32_t m_scratchAlignment = 1; ///< For acceleration structure builds; set with ray queries.
    RhiCommandListVulkan m_commandList;
    std::vector<RhiSwapchainVulkan*> m_acquired;
    std::uint32_t m_swapchainCount = 0;
    RhiAdapterInfo m_adapter;
    std::filesystem::path m_upscalerFolder;
    std::shared_ptr<FfxLibrary> m_ffx; ///< Loaded by the first createUpscaler().
    std::atomic<std::uint64_t> m_validationErrors{0};

    VkDescriptorSetLayout m_heapLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_heapPool = VK_NULL_HANDLE;
    VkDescriptorSet m_heapSet = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    VkPipelineCache m_pipelineCache = VK_NULL_HANDLE;
    VkSampler m_defaultSampler = VK_NULL_HANDLE;

    std::array<std::atomic<std::uint64_t>, Memory::c_memTagCount> m_bytesByTag{};
    std::uint32_t m_recordingThreads = 1;
    GpuProfilerVulkan m_gpuProfiler;
    GpuTimerVulkan m_gpuTimer;
    FrameTimings m_timings; ///< frameTimings().
    float m_waited = 0.0F;  ///< This frame's waiting so far, milliseconds.

    std::shared_mutex m_resourceMutex; ///< Guards everything below. Shared for lookups: recording jobs only read.
    HandlePool<BufferVulkan, BufferTag> m_buffers;
    HandlePool<TextureVulkan, TextureTag> m_textures;
    HandlePool<SamplerVulkan, SamplerTag> m_samplers;
    HandlePool<PipelineVulkan, PipelineTag> m_pipelines;
    HandlePool<AccelerationStructureVulkan, AccelerationStructureTag> m_structures;
    HeapIndexAllocator m_resourceSlots;
    HeapIndexAllocator m_samplerSlots;
    std::vector<PendingDestroy> m_pendingDestroys;
};
} // namespace Meow2::Rhi
