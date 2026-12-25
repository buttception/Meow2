/// @file
/// @brief Upscalers on Vulkan: AMD's FSR.

#include "Graphics/Rhi/Vulkan/RhiDeviceVulkan.h"
#include "Meow2/Core/Assert.h"
#include "Meow2/Core/Log/Logger.h"

#if MEOW2_FSR
#include "Graphics/Rhi/Ffx/FfxUpscaler.h"

#include <api/include/vk/ffx_api_vk.h>
#endif

#include <utility>

namespace Meow2::Rhi
{
#if MEOW2_FSR
Result<std::unique_ptr<IRhiUpscaler>> RhiDeviceVulkan::createUpscaler(const UpscalerDesc& desc)
{
    MEOW2_ASSERT(desc.renderWidth > 0 && desc.renderHeight > 0, "An upscaler needs a size");
    MEOW2_ASSERT(desc.outputWidth >= desc.renderWidth && desc.outputHeight >= desc.renderHeight,
                 "An upscaler can't make a picture smaller");
    if (m_ffx == nullptr)
    {
        Result<std::unique_ptr<FfxLibrary>> library =
            FfxLibrary::load(m_upscalerFolder, "amd_fidelityfx_loader_vk.dll");
        if (!library)
        {
            return Unexpected<Error>{library.error()};
        }
        m_ffx = std::move(*library);
    }
    ffxCreateBackendVKDesc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    backend.deviceContext = {
        .vkDevice = m_device, .vkPhysicalDevice = m_physicalDevice, .vkDeviceProcAddr = vkGetDeviceProcAddr};
    Result<std::unique_ptr<FfxUpscaler>> upscaler = FfxUpscaler::create(*m_ffx, backend.header, desc);
    if (!upscaler)
    {
        return Unexpected<Error>{upscaler.error()};
    }
    return std::make_unique<RhiUpscalerFfx>(std::move(*upscaler), desc, [this](std::shared_ptr<FfxUpscaler> context)
                                            { deferDestroy([context = std::move(context)] {}); });
}

bool RhiCommandListVulkan::upscale(IRhiUpscaler& upscaler, const UpscaleInputs& inputs)
{
    MEOW2_ASSERT(!m_rendering, "upscale() inside beginRendering()");
    const auto resource = [this](TextureHandle handle, std::uint32_t state, std::uint32_t usage)
    {
        const TextureVulkan texture = m_device.texture(handle);
        FfxApiResourceDescription description{};
        description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
        description.format = ffxApiGetSurfaceFormatVK(texture.format);
        description.width = texture.extent.width;
        description.height = texture.extent.height;
        description.depth = 1;
        description.mipCount = texture.mipLevels;
        description.usage = usage;
        return ffxApiGetResourceVK(texture.image, description, state);
    };
    const FfxUpscaleResources resources{
        .color = resource(inputs.color, FFX_API_RESOURCE_STATE_COMPUTE_READ, FFX_API_RESOURCE_USAGE_READ_ONLY),
        .depth = resource(inputs.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ, FFX_API_RESOURCE_USAGE_DEPTHTARGET),
        .motion = resource(inputs.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ, FFX_API_RESOURCE_USAGE_READ_ONLY),
        .output = resource(inputs.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS, FFX_API_RESOURCE_USAGE_UAV)};
    auto& ffx = static_cast<RhiUpscalerFfx&>(upscaler);
    const Result<void> recorded = ffx.context().record(m_commandBuffer, resources, inputs, ffx.desc());
    if (!recorded)
    {
        MEOW2_LOG_ERROR(m_device.log(), "{}: {}", ffx.desc().name, recorded.error().message);
    }
    m_device.bindHeap(m_commandBuffer); // FSR bound its own
    return recorded.has_value();
}
#else
Result<std::unique_ptr<IRhiUpscaler>> RhiDeviceVulkan::createUpscaler(const UpscalerDesc& /*desc*/)
{
    return fail(ErrorCode::Unsupported, "This build has no FSR (MEOW2_FSR=OFF)");
}

bool RhiCommandListVulkan::upscale(IRhiUpscaler& /*upscaler*/, const UpscaleInputs& /*inputs*/)
{
    return false; // unreachable: createUpscaler() makes none
}
#endif
} // namespace Meow2::Rhi
