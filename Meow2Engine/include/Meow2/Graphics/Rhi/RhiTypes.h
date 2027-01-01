/// @file
/// @brief Plain data shared by the RHI interfaces: backends, handles, descriptions and GPU information.

#pragma once

#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Graphics/Rhi/RhiHandle.h>
#include <Meow2/Platform/Window/Window.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

namespace Meow2::Rhi
{
/// @brief Frames the CPU may record ahead of the GPU. More adds latency, fewer makes the CPU wait for the GPU.
inline constexpr std::uint32_t c_maxFramesInFlight = 2;

/// @brief The bindless index that names nothing. Slot 0 of the heap is never handed out, so a zeroed index is caught.
inline constexpr std::uint32_t c_invalidBindlessIndex = 0;

/// @brief Sampler heap slot of the sampler every device creates: linear filtering, repeat addressing.
inline constexpr std::uint32_t c_defaultSamplerIndex = 0;

/// @brief Most mip levels a texture can have: a 32768-pixel side halved down to 1.
inline constexpr std::uint32_t c_maxMipLevels = 16;

/// @brief The graphics APIs behind the RHI, chosen at runtime (techstack.md §11).
enum class RhiBackend : std::uint8_t
{
    Vulkan, ///< Vulkan 1.3; every platform.
    D3D12   ///< Direct3D 12; Windows only.
};

/// @brief Pixel formats of swapchains and textures.
enum class RhiFormat : std::uint8_t
{
    Unknown,      ///< Not set.
    Bgra8Srgb,    ///< 8-bit BGRA, sRGB-encoded.
    Rgba8Srgb,    ///< 8-bit RGBA, sRGB-encoded.
    Rgba8Unorm,   ///< 8-bit RGBA, linear.
    Rgba16Float,  ///< 16-bit float RGBA.
    R32Float,     ///< 32-bit float, one channel.
    R8Unorm,      ///< 8-bit, one channel, linear: masks.
    Rg16Float,    ///< 16-bit float RG.
    Rg11b10Float, ///< Small floats without a sign: 11 bits for R and G, 10 for B.
    D32Float,     ///< 32-bit float depth (techstack.md §10).
    Bc7Unorm,     ///< BC7: 4 × 4 pixel blocks of 16 bytes, RGBA, linear (1 byte per pixel). For data textures.
    Bc7Srgb,      ///< BC7, sRGB-encoded: colour textures.
    Bc5Unorm      ///< BC5: 4 × 4 blocks of 16 bytes, two channels (RG); normal maps, Z rebuilt in the shader.
};

/// @brief Whether a format stores 4 × 4 pixel blocks (BC7, BC5) rather than pixels.
/// @param format The format.
/// @return True for the block-compressed formats.
[[nodiscard]] constexpr bool isBlockCompressed(RhiFormat format) noexcept
{
    return format == RhiFormat::Bc7Unorm || format == RhiFormat::Bc7Srgb || format == RhiFormat::Bc5Unorm;
}

/// @brief Bytes of one row of a mip level as stored tightly in a buffer: pixels × their size, or for a block format
///        one row of blocks (4 pixel rows), its width rounded up to whole blocks.
/// @param format The format.
/// @param width  The level's width in pixels.
/// @return The size in bytes.
[[nodiscard]] constexpr std::uint32_t rowBytes(RhiFormat format, std::uint32_t width) noexcept
{
    if (isBlockCompressed(format))
    {
        return (width + 3U) / 4U * 16U;
    }
    switch (format)
    {
        case RhiFormat::Rgba16Float:
            return width * 8U;
        case RhiFormat::R8Unorm:
            return width;
        default:
            return width * 4U;
    }
}

/// @brief Rows of a mip level as stored in a buffer: its height, or for a block format its rows of blocks.
/// @param format The format.
/// @param height The level's height in pixels.
/// @return The count.
[[nodiscard]] constexpr std::uint32_t rowCount(RhiFormat format, std::uint32_t height) noexcept
{
    return isBlockCompressed(format) ? (height + 3U) / 4U : height;
}

/// @brief Where a buffer's memory lives, and so who can reach it.
enum class RhiMemory : std::uint8_t
{
    GpuOnly, ///< Fastest for the GPU; the CPU can't reach it. Fill it by copying from an Upload buffer.
    Upload,  ///< The CPU writes, the GPU reads. Stays mapped.
    Readback ///< The GPU writes, the CPU reads. Stays mapped.
};

/// @brief What a resource is being used for. Barriers move it from one state to another.
enum class ResourceState : std::uint8_t
{
    Undefined,         ///< Contents don't matter; only valid as the state a barrier starts from.
    ColorTarget,       ///< Written as a colour attachment.
    DepthTarget,       ///< Read and written as a depth attachment.
    ShaderRead,        ///< Read by shaders.
    ShaderWrite,       ///< Read and written by shaders.
    CopySource,        ///< Read by a copy.
    CopyTarget,        ///< Written by a copy.
    IndirectArgs,      ///< Read as indirect draw arguments.
    HostRead,          ///< Read by the CPU.
    AccelerationInput, ///< Read by an acceleration structure build: positions, indices, instance records.
    AccelerationWrite, ///< An acceleration structure's buffer, being built.
    AccelerationRead   ///< An acceleration structure's buffer, read by a build (a scene's meshes) and by shaders' rays.
};

/// @brief Tag of BufferHandle.
struct BufferTag
{
};
/// @brief Tag of TextureHandle.
struct TextureTag
{
};
/// @brief Tag of SamplerHandle.
struct SamplerTag
{
};
/// @brief Tag of PipelineHandle.
struct PipelineTag
{
};
/// @brief Tag of AccelerationStructureHandle.
struct AccelerationStructureTag
{
};

using BufferHandle = Handle<BufferTag>;                               ///< A buffer on a device.
using TextureHandle = Handle<TextureTag>;                             ///< A texture on a device.
using SamplerHandle = Handle<SamplerTag>;                             ///< A sampler on a device.
using PipelineHandle = Handle<PipelineTag>;                           ///< A graphics or compute pipeline on a device.
using AccelerationStructureHandle = Handle<AccelerationStructureTag>; ///< What rays are traced against, on a device.

/// @brief What to create a device with. Plain data.
struct RhiDeviceDesc
{
    RhiBackend backend = RhiBackend::Vulkan; ///< API to use.
    std::string appName = "Meow2";           ///< Reported to the driver and to tools such as RenderDoc.
    bool validation = false;                 ///< Enable the API's validation layer, if it's installed.
    bool presentation = true;                ///< False for a device that never opens a swapchain (headless).
    std::uint32_t recordingThreads = 1;      ///< Threads that may record at once: a command pool each, per frame slot.
    std::span<const std::byte> pipelineCache{}; ///< From IRhiDevice::pipelineCacheData(); ignored if from another GPU.
    std::filesystem::path upscalerFolder{};     ///< Where the upscaler's DLLs are; empty: `FSR/` next to the exe.
};

/// @brief What to create a swapchain with. Plain data.
struct RhiSwapchainDesc
{
    Platform::NativeWindowHandle window{}; ///< The window to draw to. Not kept after creation.
    std::uint32_t width = 0;               ///< Drawable width in pixels; 0 while minimised.
    std::uint32_t height = 0;              ///< Drawable height in pixels; 0 while minimised.
    bool vsync = true;                     ///< Wait for the display; false shows frames as soon as they're ready.
    std::string name = "Swapchain";        ///< Shown in debugging tools.
};

/// @brief What to create a buffer with. Plain data. Every buffer can be used for everything: storage, copies, indices
///        and indirect arguments.
struct BufferDesc
{
    std::uint64_t size = 0;                   ///< Size in bytes; > 0.
    RhiMemory memory = RhiMemory::GpuOnly;    ///< Where it lives.
    Memory::MemTag tag = Memory::MemTag::Rhi; ///< What it counts under in GpuMemoryStats.
    std::string name = "Buffer";              ///< Shown in debugging tools.
};

/// @brief What to create a texture with. Plain data. Every texture can be sampled and copied to and from.
struct TextureDesc
{
    std::uint32_t width = 0;  ///< Width in pixels; > 0.
    std::uint32_t height = 0; ///< Height in pixels; > 0.
    std::uint32_t slices = 1; ///< More than 1: a 3D texture (`Texture3D` in shaders) that deep, whose mip levels halve
                              ///< in depth too. Not a render target and not block-compressed.
    RhiFormat format = RhiFormat::Rgba8Unorm; ///< Pixel format.
    std::uint32_t mipLevels = 1;              ///< Number of mip levels; >= 1.
    std::uint32_t samples = 1; ///< More than 1 (2, 4 or 8, up to RhiAdapterInfo::maxSamples): a multi-sampled render
                               ///< target, for smooth edges. Shaders read it as `Texture2DMS`; it has one mip level,
                               ///< isn't storage and can't be copied.
    bool renderTarget = false; ///< Can be drawn to (colour or depth, by its format).
    bool storage = false;      ///< Can be written by shaders; gets a heap slot per mip level too.
    Memory::MemTag tag = Memory::MemTag::Rhi; ///< What it counts under in GpuMemoryStats.
    std::string name = "Texture";             ///< Shown in debugging tools.
};

/// @brief What an acceleration structure holds.
enum class AccelerationStructureKind : std::uint8_t
{
    Mesh, ///< One mesh's triangles, in its own space ("bottom level"): built once, unless it's `dynamic`.
    Scene ///< Instances of mesh structures, each with a transform ("top level"): rebuilt when something moves. Shaders
          ///< trace rays against this kind.
};

/// @brief What to create an acceleration structure with: the most it will ever hold, which decides its memory. Plain
///        data.
struct AccelerationStructureDesc
{
    AccelerationStructureKind kind = AccelerationStructureKind::Mesh; ///< A mesh, or a scene of them.
    std::uint32_t vertexCount = 0;                                    ///< Mesh: positions in its buffer; > 0.
    std::uint32_t indexCount = 0;                                     ///< Mesh: indices, three per triangle; > 0.
    std::uint32_t maxInstances = 0;                                   ///< Scene: the most instances it can hold; > 0.
    bool dynamic = false; ///< Mesh: built again whenever its vertices move, so builds are quick rather than thorough.
    Memory::MemTag tag = Memory::MemTag::Rhi;    ///< What it counts under in GpuMemoryStats.
    std::string name = "Acceleration structure"; ///< Shown in debugging tools.
};

/// @brief Forces a ray to treat an instance's triangles as see-through candidates, so the shader decides about each hit
///        (alpha-tested materials); in RayInstance::offsetAndFlags. Without it, triangles are solid.
inline constexpr std::uint32_t c_rayInstanceNonOpaque = 8U;

/// @brief One instance in a scene structure, exactly as the GPU reads it (the same 64 bytes in Vulkan and D3D12). Plain
///        data; a compute shader can write it too.
struct RayInstance
{
    std::array<float, 12> transform{}; ///< Object to world, 3 × 4: three rows, the translation last in each.
    std::uint32_t idAndMask = 0;       ///< Bits 0–23: what shaders read as `InstanceID()`. Bits 24–31: the mask; a ray
                                       ///< skips the instance when `mask & rayMask` is 0.
    std::uint32_t offsetAndFlags = 0;  ///< Bits 24–31: flags (c_rayInstanceNonOpaque); the rest is 0.
    std::uint64_t mesh = 0;            ///< IRhiDevice::accelerationStructureAddress() of the mesh; 0 for nothing.
};
static_assert(sizeof(RayInstance) == 64, "The GPU reads this layout");

/// @brief How a sampler filters.
enum class SamplerFilter : std::uint8_t
{
    Nearest, ///< The closest texel.
    Linear   ///< A blend of the closest texels and mip levels.
};

/// @brief What a sampler does outside 0..1.
enum class SamplerAddress : std::uint8_t
{
    Repeat, ///< Wraps around.
    Clamp,  ///< Keeps the edge texel.
    Mirror  ///< Wraps around, flipping every other repeat (glTF's MIRRORED_REPEAT).
};

/// @brief What to create a sampler with. Plain data.
struct SamplerDesc
{
    SamplerFilter filter = SamplerFilter::Linear;     ///< Filtering.
    SamplerAddress addressU = SamplerAddress::Repeat; ///< Addressing across (U, and W for 3D textures).
    SamplerAddress addressV = SamplerAddress::Repeat; ///< Addressing down (V).
    float maxAnisotropy = 1.0F;                       ///< 1 turns anisotropic filtering off.
    std::string name = "Sampler";                     ///< Shown in debugging tools.
};

/// @brief Which triangles a graphics pipeline skips.
enum class CullMode : std::uint8_t
{
    None, ///< Draw both sides.
    Back, ///< Skip triangles facing away. Front faces are clockwise on screen, as in D3D.
    Front ///< Skip triangles facing the viewer: for meshes mirrored by a negative scale, whose winding is reversed.
};

/// @brief What a texture is, as the device reports it (IRhiDevice::textureInfo()). Plain data.
struct TextureInfo
{
    std::uint32_t width = 0;               ///< Width in pixels.
    std::uint32_t height = 0;              ///< Height in pixels.
    std::uint32_t slices = 1;              ///< Depth of a 3D texture; 1 for a 2D one.
    std::uint32_t mipLevels = 1;           ///< Mip levels.
    std::uint32_t samples = 1;             ///< Samples per pixel; 1 unless it's multi-sampled.
    RhiFormat format = RhiFormat::Unknown; ///< Its format.
};

/// @brief How a graphics pipeline combines its output with what's in the target.
enum class BlendMode : std::uint8_t
{
    None,    ///< Overwrite.
    Alpha,   ///< Straight alpha: `src × srcAlpha + dst × (1 − srcAlpha)`; alpha accumulates the same way. For UI.
    Additive ///< `src + dst`, alpha too: counting (overdraw views), light accumulation.
};

/// @brief Bits for GraphicsPipelineDesc::colorWrite: which of a target's channels drawing changes.
inline constexpr std::uint8_t c_writeRed = 1;
inline constexpr std::uint8_t c_writeGreen = 2; ///< @copybrief c_writeRed
inline constexpr std::uint8_t c_writeBlue = 4;  ///< @copybrief c_writeRed
inline constexpr std::uint8_t c_writeAlpha = 8; ///< @copybrief c_writeRed
inline constexpr std::uint8_t c_writeAll = 15;  ///< All four.

/// @brief How triangles are filled.
enum class FillMode : std::uint8_t
{
    Solid,    ///< Filled.
    Wireframe ///< Only their edges, one pixel wide: for debug views.
};

/// @brief What a vertex pipeline's vertices make.
enum class PrimitiveTopology : std::uint8_t
{
    Triangles, ///< Every three vertices a triangle.
    Lines      ///< Every two vertices a line, one pixel wide: debug drawing (frustums, physics shapes).
};

/// @brief A rectangle drawing is clipped to, in pixels from the target's top-left corner. Plain data.
struct ScissorRect
{
    std::int32_t x = 0;       ///< Left edge.
    std::int32_t y = 0;       ///< Top edge.
    std::uint32_t width = 0;  ///< Width in pixels.
    std::uint32_t height = 0; ///< Height in pixels.
};

/// @brief The most colour targets one pass draws to at once (RenderTargets, GraphicsPipelineDesc): a G-buffer needs
///        four, and a fifth for motion vectors. Vulkan and D3D12 guarantee eight.
inline constexpr std::uint32_t c_maxColorTargets = 5;

/// @brief What to create a graphics pipeline with. Plain data. Depth uses GREATER_EQUAL, for reversed Z (techstack.md
///        §10). The bytecode is only read during the call.
///
/// Two kinds: a vertex pipeline (`vertexCode`), drawn with draw() and drawIndirectCount(), or a mesh pipeline
/// (`meshCode`, optionally with `taskCode`), run with dispatchMesh() and dispatchMeshIndirect(). A mesh pipeline needs
/// RhiAdapterInfo::meshShaders.
struct GraphicsPipelineDesc
{
    std::span<const std::byte> vertexCode{};    ///< Vertex shader bytecode for this device's backend; empty for a mesh
                                                ///< pipeline.
    std::string vertexEntry = "vsMain";         ///< Its entry point.
    std::span<const std::byte> taskCode{};      ///< Task (amplification) shader bytecode; optional in a mesh pipeline.
    std::string taskEntry = "asMain";           ///< Its entry point.
    std::span<const std::byte> meshCode{};      ///< Mesh shader bytecode; set for a mesh pipeline.
    std::string meshEntry = "msMain";           ///< Its entry point.
    std::span<const std::byte> pixelCode{};     ///< Pixel shader bytecode.
    std::string pixelEntry = "psMain";          ///< Its entry point.
    RhiFormat colorFormat = RhiFormat::Unknown; ///< Format of the (first) colour target; Unknown for none (depth only).
    /// @brief Formats of more colour targets drawn at once (a G-buffer), in order after the first; Unknown ends the
    ///        list. Every target gets the same blending.
    std::array<RhiFormat, c_maxColorTargets - 1> extraColorFormats{};
    RhiFormat depthFormat = RhiFormat::Unknown; ///< Format of the depth target; Unknown for none.
    bool depthTest = true;                ///< Whether depth is tested; false passes every pixel (depth stays bound).
    bool depthWrite = true;               ///< Whether drawing updates depth.
    CullMode cull = CullMode::None;       ///< Which triangles to skip.
    BlendMode blend = BlendMode::None;    ///< How output combines with the target.
    std::uint8_t colorWrite = c_writeAll; ///< Which channels drawing changes (c_writeRed and so on), in every target.
    FillMode fill = FillMode::Solid;      ///< Filled triangles, or only their edges.
    PrimitiveTopology topology = PrimitiveTopology::Triangles; ///< Triangles or lines; vertex pipelines only.
    std::uint32_t samples = 1;                                 ///< Samples per pixel of every target it draws to.
    std::string name = "Pipeline";                             ///< Shown in debugging tools.
};

/// @brief What to create a compute pipeline with. Plain data. The bytecode is only read during the call.
struct ComputePipelineDesc
{
    std::span<const std::byte> code{}; ///< Compute shader bytecode for this device's backend.
    std::string entry = "csMain";      ///< Its entry point.
    std::string name = "Pipeline";     ///< Shown in debugging tools.
};

/// @brief How much GPU memory is in use. Plain data.
struct GpuMemoryStats
{
    std::uint64_t usedBytes = 0;   ///< Everything this process uses, as the driver reports it.
    std::uint64_t budgetBytes = 0; ///< What the OS says this process can use before things slow down.
    std::array<std::uint64_t, Memory::c_memTagCount> bytesByTag{}; ///< Bytes of live buffers and textures, per MemTag.
};

/// @brief How long the GPU spent in one pass. Plain data.
struct GpuPassTime
{
    std::string name;          ///< Its marker's name.
    float milliseconds = 0.0F; ///< From when everything before it had finished until it had.
    std::uint32_t depth = 0;   ///< Markers open around it: 0 for a pass, 1 for a part of one, …
};

/// @brief Where a frame's time went, as IRhiDevice::frameTimings() reports it. Plain data.
struct FrameTimings
{
    float waitMilliseconds = 0.0F;     ///< How long the CPU stood still for the GPU or the display.
    float gpuMilliseconds = 0.0F;      ///< The time the GPU spent in passes; 0 when they aren't timed.
    std::vector<GpuPassTime> passes{}; ///< The timed passes, in the order the GPU started them.
};

/// @brief The GPU a device runs on. Plain data.
struct RhiAdapterInfo
{
    std::string name;             ///< Product name.
    std::string apiVersion;       ///< API version the driver supports, e.g. `1.3.280`.
    bool discrete = false;        ///< A dedicated GPU rather than one built into the CPU.
    bool software = false;        ///< Runs on the CPU, e.g. Mesa's lavapipe.
    bool meshShaders = false;     ///< Task and mesh shaders work (Vulkan's VK_EXT_mesh_shader, D3D12's mesh shader tier
                                  ///< 1). Optional: without them, draw with vertex pipelines.
    bool rayQueries = false;      ///< Shaders can trace rays (`RayQuery`) against acceleration structures (Vulkan's
                                  ///< VK_KHR_ray_query, D3D12's raytracing tier 1.1). Optional.
    bool storageReads = false;    ///< Shaders can read storage textures, not only write them (an `RWTexture2D` on the
                                  ///< right of an assignment). Optional; GPUs with ray queries can.
    std::uint32_t maxSamples = 1; ///< The most samples per pixel colour and depth targets can have: 1, 2, 4 or 8.
};
} // namespace Meow2::Rhi
