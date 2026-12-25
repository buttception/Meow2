/// @file
/// @brief AMD FSR through the FidelityFX API: what's the same on both backends.

#pragma once

#include "Meow2/Core/Result.h"
#include "Meow2/Core/SharedLibrary.h"
#include "Meow2/Graphics/Rhi/IRhiUpscaler.h"

// The API's headers only declare: its functions are looked up in the DLL at run time.
#include <api/include/ffx_api.h>
#include <upscalers/include/ffx_upscale.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace Meow2::Rhi
{
/// @brief The loaded FidelityFX loader DLL and its functions. AMD ships one per graphics API; the loader finds the
///        upscaler's DLL beside itself.
/// @par Thread safety
/// Immutable after creation.
class FfxLibrary
{
public:
    /// @brief Loads the DLL.
    /// @param folder   Where the DLLs are; empty for `FSR/` next to the executable.
    /// @param fileName The loader's file name.
    /// @return The library; ErrorCode::Unsupported if it isn't there or isn't what it should be.
    [[nodiscard]] static Result<std::unique_ptr<FfxLibrary>> load(const std::filesystem::path& folder,
                                                                  std::string_view fileName);

    /// @brief Use load().
    /// @param library The loaded DLL.
    explicit FfxLibrary(SharedLibrary library);

    PfnFfxCreateContext createContext = nullptr;   ///< `ffxCreateContext`.
    PfnFfxDestroyContext destroyContext = nullptr; ///< `ffxDestroyContext`.
    PfnFfxQuery query = nullptr;                   ///< `ffxQuery`.
    PfnFfxDispatch dispatch = nullptr;             ///< `ffxDispatch`.

private:
    SharedLibrary m_library;
};

/// @brief One frame's textures as FidelityFX resources. Plain data; the backend fills them in.
struct FfxUpscaleResources
{
    FfxApiResource color{};  ///< The scene.
    FfxApiResource depth{};  ///< Its depth.
    FfxApiResource motion{}; ///< Its motion vectors.
    FfxApiResource output{}; ///< Where the picture goes.
};

/// @brief One FSR context: the pipelines and the earlier frames of one view.
/// @par Thread safety
/// Not thread-safe.
/// @par Lifetime
/// The library must outlive it, and the GPU must have finished with it before it's destroyed.
class FfxUpscaler
{
public:
    /// @brief Creates the context: compiles its pipelines and allocates its textures.
    /// @param library The library.
    /// @param backend The description that names the device (`ffxCreateBackend…Desc`). Only read here.
    /// @param desc    The sizes.
    /// @return The context, or why it couldn't be made.
    [[nodiscard]] static Result<std::unique_ptr<FfxUpscaler>>
    create(const FfxLibrary& library, ffxCreateContextDescHeader& backend, const UpscalerDesc& desc);

    /// @brief Use create().
    /// @param library The library.
    /// @param context The context, taken over.
    FfxUpscaler(const FfxLibrary& library, ffxContext context);

    ~FfxUpscaler();

    FfxUpscaler(const FfxUpscaler&) = delete;            ///< Not copyable.
    FfxUpscaler& operator=(const FfxUpscaler&) = delete; ///< Not copyable.

    /// @brief Records one frame.
    /// @param commands  The native command list.
    /// @param resources The textures.
    /// @param inputs    Jitter, camera and the rest; its handles aren't used.
    /// @param desc      The sizes it was created with.
    /// @return An error if FSR refuses.
    [[nodiscard]] Result<void> record(void* commands, const FfxUpscaleResources& resources, const UpscaleInputs& inputs,
                                      const UpscalerDesc& desc);

    /// @brief Which version runs.
    /// @return E.g. `FSR 3.1.6`.
    [[nodiscard]] const std::string& version() const
    {
        return m_version;
    }

private:
    const FfxLibrary& m_library;
    ffxContext m_context = nullptr;
    std::string m_version = "FSR";
};

/// @brief IRhiUpscaler over an FSR context, for either backend.
/// @par Thread safety
/// Not thread-safe.
class RhiUpscalerFfx final : public IRhiUpscaler
{
public:
    /// @brief Destroys a context once the GPU has finished with it.
    using Retire = std::function<void(std::shared_ptr<FfxUpscaler>)>;

    /// @brief Wraps a context.
    /// @param upscaler The context.
    /// @param desc     What it was created with.
    /// @param retire   Called with the context by the destructor.
    RhiUpscalerFfx(std::unique_ptr<FfxUpscaler> upscaler, UpscalerDesc desc, Retire retire)
        : m_upscaler(std::move(upscaler))
        , m_desc(std::move(desc))
        , m_retire(std::move(retire))
    {
    }

    ~RhiUpscalerFfx() override
    {
        m_retire(std::move(m_upscaler));
    }

    [[nodiscard]] std::string_view version() const override
    {
        return m_upscaler->version();
    }
    [[nodiscard]] const UpscalerDesc& desc() const override
    {
        return m_desc;
    }

    /// @brief The context.
    /// @return It.
    [[nodiscard]] FfxUpscaler& context()
    {
        return *m_upscaler;
    }

private:
    std::shared_ptr<FfxUpscaler> m_upscaler; // shared only because std::function wants copyable captures
    UpscalerDesc m_desc;
    Retire m_retire;
};
} // namespace Meow2::Rhi
