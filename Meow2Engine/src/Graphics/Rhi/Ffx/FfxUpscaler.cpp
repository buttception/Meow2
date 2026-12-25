/// @file
/// @brief AMD FSR through the FidelityFX API: loading, creating, dispatching.

#include "Graphics/Rhi/Ffx/FfxUpscaler.h"

#include "Meow2/Core/Assert.h"
#include "Meow2/Core/Memory/GlobalTracking.h"
#include "Meow2/Core/Process.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <limits>
#include <new>
#include <utility>

namespace Meow2::Rhi
{
namespace
{
/// @brief The name of a FidelityFX return code, for messages.
/// @param code The code.
/// @return Its name.
std::string_view codeName(ffxReturnCode_t code)
{
    switch (code)
    {
        case FFX_API_RETURN_OK:
            return "ok";
        case FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE:
            return "unknown description";
        case FFX_API_RETURN_ERROR_RUNTIME_ERROR:
            return "the graphics API reported an error";
        case FFX_API_RETURN_NO_PROVIDER:
            return "no upscaler found (is amd_fidelityfx_upscaler_*.dll beside the loader?)";
        case FFX_API_RETURN_ERROR_MEMORY:
            return "out of memory";
        case FFX_API_RETURN_ERROR_PARAMETER:
            return "invalid parameter";
        default:
            return "error";
    }
}

/// @brief FidelityFX's memory, counted under MemTag::Rhi.
/// @param size Bytes.
/// @return The memory, or null: exceptions mustn't cross into AMD's code.
void* allocate(void* /*userData*/, std::uint64_t size)
{
    try
    {
        return Memory::globalTracker().allocateTagged(static_cast<std::size_t>(size), alignof(std::max_align_t),
                                                      Memory::MemTag::Rhi);
    }
    catch (const std::bad_alloc&)
    {
        return nullptr;
    }
}

/// @brief Frees what allocate() gave out.
/// @param memory The memory; may be null.
void release(void* /*userData*/, void* memory)
{
    if (memory != nullptr)
    {
        Memory::globalTracker().deallocateUnsized(memory);
    }
}

constexpr ffxAllocationCallbacks c_memory{.pUserData = nullptr, .alloc = &allocate, .dealloc = &release};
} // namespace

FfxLibrary::FfxLibrary(SharedLibrary library)
    : createContext(reinterpret_cast<PfnFfxCreateContext>(library.symbol("ffxCreateContext")))
    , destroyContext(reinterpret_cast<PfnFfxDestroyContext>(library.symbol("ffxDestroyContext")))
    , query(reinterpret_cast<PfnFfxQuery>(library.symbol("ffxQuery")))
    , dispatch(reinterpret_cast<PfnFfxDispatch>(library.symbol("ffxDispatch")))
    , m_library(std::move(library))
{
}

Result<std::unique_ptr<FfxLibrary>> FfxLibrary::load(const std::filesystem::path& folder, std::string_view fileName)
{
    const std::filesystem::path path =
        (folder.empty() ? executablePath().parent_path() / "FSR" : std::filesystem::absolute(folder)) / fileName;
    Result<SharedLibrary> library = SharedLibrary::open(path);
    if (!library)
    {
        return fail(ErrorCode::Unsupported, std::format("FSR isn't installed ({})", library.error().message));
    }
    auto loaded = std::make_unique<FfxLibrary>(std::move(*library));
    if (loaded->createContext == nullptr || loaded->destroyContext == nullptr || loaded->query == nullptr ||
        loaded->dispatch == nullptr)
    {
        return fail(ErrorCode::Unsupported, std::format("{} isn't a FidelityFX loader", path.string()));
    }
    return loaded;
}

Result<std::unique_ptr<FfxUpscaler>> FfxUpscaler::create(const FfxLibrary& library, ffxCreateContextDescHeader& backend,
                                                         const UpscalerDesc& desc)
{
    ffxCreateContextDescUpscaleVersion version{};
    version.header = {.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION, .pNext = &backend};
    version.version = FFX_UPSCALER_VERSION;
    ffxCreateContextDescUpscale upscale{};
    upscale.header = {.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, .pNext = &version.header};
    // Automatic exposure only steers how FSR weighs bright and dark pixels against each other; it doesn't change the
    // picture's brightness.
    upscale.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_DEPTH_INVERTED |
                    FFX_UPSCALE_ENABLE_DEPTH_INFINITE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
    upscale.maxRenderSize = {.width = desc.renderWidth, .height = desc.renderHeight};
    upscale.maxUpscaleSize = {.width = desc.outputWidth, .height = desc.outputHeight};
    ffxContext context = nullptr;
    if (const ffxReturnCode_t code = library.createContext(&context, &upscale.header, &c_memory);
        code != FFX_API_RETURN_OK)
    {
        return fail(ErrorCode::Unsupported, std::format("FSR can't start: {}", codeName(code)));
    }
    return std::make_unique<FfxUpscaler>(library, context);
}

FfxUpscaler::FfxUpscaler(const FfxLibrary& library, ffxContext context)
    : m_library(library)
    , m_context(context)
{
    ffxQueryGetProviderVersion version{};
    version.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    if (m_library.query(&m_context, &version.header) == FFX_API_RETURN_OK && version.versionName != nullptr)
    {
        m_version = std::format("FSR {}", version.versionName);
    }
}

FfxUpscaler::~FfxUpscaler()
{
    m_library.destroyContext(&m_context, &c_memory);
}

Result<void> FfxUpscaler::record(void* commands, const FfxUpscaleResources& resources, const UpscaleInputs& inputs,
                                 const UpscalerDesc& desc)
{
    const auto width = static_cast<float>(desc.renderWidth);
    const auto height = static_cast<float>(desc.renderHeight);
    ffxDispatchDescUpscale dispatch{};
    dispatch.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    dispatch.commandList = commands;
    dispatch.color = resources.color;
    dispatch.depth = resources.depth;
    dispatch.motionVectors = resources.motion;
    dispatch.output = resources.output;
    dispatch.jitterOffset = {.x = inputs.jitter.x, .y = inputs.jitter.y};
    // FSR wants pixels from now to before, Y down; ours are clip space from before to now, Y up. So X turns around, and
    // Y turns around twice.
    dispatch.motionVectorScale = {.x = -0.5F * width, .y = 0.5F * height};
    dispatch.renderSize = {.width = desc.renderWidth, .height = desc.renderHeight};
    dispatch.upscaleSize = {.width = desc.outputWidth, .height = desc.outputHeight};
    dispatch.enableSharpening = inputs.sharpness > 0.0F;
    dispatch.sharpness = std::clamp(inputs.sharpness, 0.0F, 1.0F);
    dispatch.frameTimeDelta = std::max(inputs.seconds, 0.0001F) * 1000.0F;
    dispatch.preExposure = 1.0F;
    dispatch.reset = inputs.reset;
    dispatch.cameraNear = inputs.nearPlane;
    dispatch.cameraFar = std::numeric_limits<float>::max(); // infinite
    dispatch.cameraFovAngleVertical = inputs.verticalFov;
    dispatch.viewSpaceToMetersFactor = 1.0F;
    if (const ffxReturnCode_t code = m_library.dispatch(&m_context, &dispatch.header); code != FFX_API_RETURN_OK)
    {
        return fail(ErrorCode::Unknown, std::format("FSR didn't run: {}", codeName(code)));
    }
    return {};
}
} // namespace Meow2::Rhi
