/// @file
/// @brief How a scene gets ready on the GPU while another one is drawn.
#pragma once

#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Game/GameWorld.h>

#include <functional>
#include <memory>

namespace Meow2::Renderer
{
class GpuScene;
} // namespace Meow2::Renderer

namespace Meow2::Game
{
class GameRenderer;

/// @brief What GameRun needs of the renderer to prepare a scene behind a loading screen. Plain data: all or none are
///        set. Called on the main thread.
struct GpuLoading
{
    std::function<std::unique_ptr<Renderer::GpuScene>()>
        make{};                ///< An empty GPU scene, not drawn; null if it can't be.
    GameWorld::ShowGpu show{}; ///< Draws it from now on.
    /// @brief Copies a scene's textures a little in each frame drawn, until all are there; null stops it.
    std::function<void(Renderer::GpuScene* scene)> copyAhead{};
};

/// @brief GpuLoading through a renderer.
/// @param renderer Asked for each time, since an app may have none yet; null when there's none.
/// @param log      Receives what can't be made.
/// @return The functions; `renderer` and `log` must outlive them.
[[nodiscard]] GpuLoading gpuLoading(std::function<GameRenderer*()> renderer, Log::Logger& log);
} // namespace Meow2::Game
