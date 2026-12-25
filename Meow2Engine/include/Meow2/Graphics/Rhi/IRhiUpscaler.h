/// @file
/// @brief Upscalers made by GPU vendors: a full-size picture rebuilt from several smaller ones.

#pragma once

#include <Meow2/Graphics/Rhi/RhiTypes.h>
#include <Meow2/Math/Types.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace Meow2::Rhi
{
/// @brief What to create an upscaler with. Plain data.
struct UpscalerDesc
{
    std::uint32_t renderWidth = 0;  ///< Width the scene is drawn at, in pixels; > 0.
    std::uint32_t renderHeight = 0; ///< Height the scene is drawn at, in pixels; > 0.
    std::uint32_t outputWidth = 0;  ///< Width to rebuild, in pixels; at least the render width.
    std::uint32_t outputHeight = 0; ///< Height to rebuild, in pixels; at least the render height.
    std::string name = "Upscaler";  ///< Shown in messages.
};

/// @brief One frame for IRhiCommandList::upscale(). Plain data.
struct UpscaleInputs
{
    TextureHandle color;  ///< Linear HDR colour at the render size, exposure applied; in ResourceState::ShaderRead.
    TextureHandle depth;  ///< Reversed infinite depth at the render size; in ResourceState::ShaderRead.
    TextureHandle motion; ///< How far each pixel moved since last frame, now minus before, in clip space (-1..1, Y up)
                          ///< and without the jitter; at the render size, in ResourceState::ShaderRead.
    TextureHandle output; ///< A storage texture of the output size; in ResourceState::ShaderWrite.
    Math::Vec2 jitter{};  ///< How far this frame's picture was shifted, in render pixels, Y down.
    float sharpness = 0.0F;       ///< Sharpening afterwards, 0 (none) to 1.
    float seconds = 1.0F / 60.0F; ///< Time since the last frame; > 0.
    float nearPlane = 0.1F;       ///< The camera's near plane, in metres.
    float verticalFov = 1.0F;     ///< The camera's vertical field of view, in radians.
    bool reset = false;           ///< Forget earlier frames: the camera jumped, or something else was shown in between.
};

/// @brief A vendor's upscaler for one view: it keeps that view's earlier frames. Today that's AMD's FSR.
///
/// Create with IRhiDevice::createUpscaler(), record with IRhiCommandList::upscale(). Sizes are fixed, so another size
/// needs another upscaler. Destroying one is safe while the GPU still uses it; destroy it before its device.
/// @par Thread safety
/// Not thread-safe: record one frame at a time, in frame order.
class IRhiUpscaler
{
public:
    /// @brief Destroys it once the GPU has finished with it.
    virtual ~IRhiUpscaler() = default;

    IRhiUpscaler(const IRhiUpscaler&) = delete;            ///< Not copyable.
    IRhiUpscaler& operator=(const IRhiUpscaler&) = delete; ///< Not copyable.

    /// @brief Which upscaler runs, e.g. `FSR 3.1.6`: the library picks what the GPU can do.
    /// @return The name; valid as long as the upscaler.
    [[nodiscard]] virtual std::string_view version() const = 0;

    /// @brief What it was created with.
    /// @return The sizes and the name.
    [[nodiscard]] virtual const UpscalerDesc& desc() const = 0;

protected:
    /// @brief Only backends create upscalers.
    IRhiUpscaler() = default;
};
} // namespace Meow2::Rhi
