/// @file
/// @brief How a scene gets ready on the GPU while another one is drawn (GpuLoading.h).

#include "Meow2/Game/GpuLoading.h"

#include "Meow2/Core/Assert.h"
#include "Meow2/Game/GameRenderer.h"
#include "Meow2/Graphics/Renderer/GpuScene.h"

#include <utility>

namespace Meow2::Game
{
GpuLoading gpuLoading(std::function<GameRenderer*()> renderer, Log::Logger& log)
{
    return {.make = [renderer, &log]() -> std::unique_ptr<Renderer::GpuScene>
            {
                GameRenderer* const own = renderer();
                if (own == nullptr)
                {
                    return nullptr; // nothing is drawn: the models are read, and nothing more
                }
                Result<std::unique_ptr<Renderer::GpuScene>> scene = own->makeScene();
                if (!scene)
                {
                    MEOW2_LOG_ERROR(log, "No GPU scene for the next scene: {}", scene.error());
                    return nullptr;
                }
                return std::move(*scene);
            },
            .show = [renderer, &log](std::unique_ptr<Renderer::GpuScene> scene) -> Renderer::GpuScene&
            {
                GameRenderer* const own = renderer();
                MEOW2_ASSERT(own != nullptr, "the renderer that made the scene is gone");
                if (Result<void> shown = own->showScene(std::move(scene)); !shown)
                {
                    MEOW2_LOG_ERROR(log, "The scene is drawn without some of the editor's tools: {}", shown.error());
                }
                return own->scene();
            },
            .copyAhead =
                [renderer = std::move(renderer)](Renderer::GpuScene* scene)
            {
                if (GameRenderer* const own = renderer())
                {
                    own->copyAhead(scene);
                }
            }};
}
} // namespace Meow2::Game
