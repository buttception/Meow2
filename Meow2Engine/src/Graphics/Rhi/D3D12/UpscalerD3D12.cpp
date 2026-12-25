/// @file
/// @brief Upscalers on D3D12: AMD's FSR.

#include "Graphics/Rhi/D3D12/RhiDeviceD3D12.h"
#include "Meow2/Core/Assert.h"
#include "Meow2/Core/Log/Logger.h"

#if MEOW2_FSR
#include "Graphics/Rhi/Ffx/FfxUpscaler.h"

#include <api/include/dx12/ffx_api_dx12.h>
#endif

#include <utility>

namespace Meow2::Rhi
{
#if MEOW2_FSR
Result<std::unique_ptr<IRhiUpscaler>> RhiDeviceD3D12::createUpscaler(const UpscalerDesc& desc)
{
    MEOW2_ASSERT(desc.renderWidth > 0 && desc.renderHeight > 0, "An upscaler needs a size");
    MEOW2_ASSERT(desc.outputWidth >= desc.renderWidth && desc.outputHeight >= desc.renderHeight,
                 "An upscaler can't make a picture smaller");
    if (m_ffx == nullptr)
    {
        Result<std::unique_ptr<FfxLibrary>> library =
            FfxLibrary::load(m_upscalerFolder, "amd_fidelityfx_loader_dx12.dll");
        if (!library)
        {
            return Unexpected<Error>{library.error()};
        }
        m_ffx = std::move(*library);
    }
    ffxCreateBackendDX12Desc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    backend.device = m_device.Get();
    Result<std::unique_ptr<FfxUpscaler>> upscaler = FfxUpscaler::create(*m_ffx, backend.header, desc);
    if (!upscaler)
    {
        return Unexpected<Error>{upscaler.error()};
    }
    return std::make_unique<RhiUpscalerFfx>(std::move(*upscaler), desc, [this](std::shared_ptr<FfxUpscaler> context)
                                            { deferDestroy([context = std::move(context)] {}); });
}

bool RhiCommandListD3D12::upscale(IRhiUpscaler& upscaler, const UpscaleInputs& inputs)
{
    MEOW2_ASSERT(!m_rendering, "upscale() inside beginRendering()");
    const auto resource = [this](TextureHandle texture, std::uint32_t state, std::uint32_t usage = 0)
    {
        return ffxApiGetResourceDX12(m_device.texture(texture).resource, state, usage);
    };
    const FfxUpscaleResources resources{
        .color = resource(inputs.color, FFX_API_RESOURCE_STATE_COMPUTE_READ),
        // Our depth textures are typeless, which hides from FSR what they hold.
        .depth = resource(inputs.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ, FFX_API_RESOURCE_USAGE_DEPTHTARGET),
        .motion = resource(inputs.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ),
        .output = resource(inputs.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS)};
    auto& ffx = static_cast<RhiUpscalerFfx&>(upscaler);
    const Result<void> recorded = ffx.context().record(m_list, resources, inputs, ffx.desc());
    if (!recorded)
    {
        MEOW2_LOG_ERROR(m_device.log(), "{}: {}", ffx.desc().name, recorded.error().message);
    }
    m_device.bindHeaps(m_list); // FSR bound its own
    return recorded.has_value();
}
#else
Result<std::unique_ptr<IRhiUpscaler>> RhiDeviceD3D12::createUpscaler(const UpscalerDesc& /*desc*/)
{
    return fail(ErrorCode::Unsupported, "This build has no FSR (MEOW2_FSR=OFF)");
}

bool RhiCommandListD3D12::upscale(IRhiUpscaler& /*upscaler*/, const UpscaleInputs& /*inputs*/)
{
    return false; // unreachable: createUpscaler() makes none
}
#endif
} // namespace Meow2::Rhi
