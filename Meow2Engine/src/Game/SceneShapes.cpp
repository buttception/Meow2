/// @file
/// @brief shapesOf() (SceneShapes.h).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Texture/Image.h>
#include <Meow2/Game/GameSession.h>
#include <Meow2/Game/SceneShapes.h>
#include <Meow2/Graphics/Renderer/SceneModel.h>
#include <Meow2/Graphics/Renderer/Sprites.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <cstddef>
#include <optional>
#include <vector>

namespace Meow2::Game
{
Navigation::NavGeometrySource shapesOf(GameWorld& world)
{
    return {.meshes = &world.collisionMeshes(),
            .meshOf = [](const Scene::Scene& scene, entt::entity entity) -> std::optional<AssetId>
            {
                const auto* renderer = scene.registry().try_get<Renderer::MeshRenderer>(entity);
                return renderer != nullptr ? std::optional<AssetId>{renderer->mesh} : std::nullopt;
            },
            .heightMapOf = [&world](AssetId texture) -> std::optional<Physics::HeightMap>
            {
                Assets::AssetManager& assets = world.assets();
                const std::optional<Assets::AssetRecord> record = assets.find(texture);
                Result<std::vector<std::byte>> bytes =
                    record ? assets.files().readFile(record->sourcePath)
                           : Result<std::vector<std::byte>>{fail(ErrorCode::NotFound, "no such texture")};
                Result<Assets::Image> image =
                    bytes ? Assets::decodeImage(*bytes) : Result<Assets::Image>{Unexpected<Error>{bytes.error()}};
                return image ? std::optional{Physics::heightMapFromImage(*image)} : std::nullopt;
            },
            .tilesOf = [](const Scene::Scene& scene, entt::entity entity) -> std::optional<Physics2D::TileGrid>
            {
                const auto* map = scene.registry().try_get<Renderer::Tilemap>(entity);
                return map != nullptr ? std::optional{tileGridOf(*map)} : std::nullopt;
            }};
}
} // namespace Meow2::Game
