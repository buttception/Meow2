/// @file
/// @brief Helpers for the game UI tests: a scene with the UI components registered, elements under parents, and a
///        small hand-made font whose glyphs are 10 pixels wide.

#pragma once

#include <Meow2/Assets/Font/Font.h>
#include <Meow2/Core/Id/UuidGenerator.h>
#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <memory_resource>
#include <string_view>

namespace Meow2::GameUi::Testing
{
/// @brief A scene for UI tests, its components' pools made up front.
struct UiTestScene
{
    UuidGenerator ids{};                                       ///< Entity IDs.
    Scene::ComponentRegistry components{};                     ///< The UI's components.
    Scene::Scene scene{ids, *std::pmr::new_delete_resource()}; ///< The scene.

    /// @brief Registers the scene's and the UI's components.
    UiTestScene()
    {
        Scene::registerSceneComponents(components);
        registerUiComponents(components);
        components.registerAll(scene);
    }

    /// @brief A canvas.
    entt::entity canvas(const UiCanvas& settings = {})
    {
        const entt::entity entity = scene.create("Canvas");
        scene.registry().emplace<UiCanvas>(entity, settings);
        return entity;
    }

    /// @brief An element under `parent`.
    entt::entity element(entt::entity parent, const UiRect& rect, std::string_view name = "Element")
    {
        const entt::entity entity = scene.create(name);
        scene.registry().emplace<UiRect>(entity, rect);
        scene.registry().emplace<Scene::Parent>(entity, Scene::Parent{parent});
        return entity;
    }
};

/// @brief A font for layout tests: `sdfSize` 10, ascent 8, descent −2, no gap; 'a' to 'z', '?' and ' ' are 10 wide,
///        and the pair "av" is kerned by −2. The atlas is 100 × 10.
inline Assets::FontData testFont()
{
    Assets::FontData font{.family = "Test", .sdfSize = 10.0F, .spread = 2.0F, .ascent = 8.0F, .descent = -2.0F};
    font.atlasWidth = 100;
    font.atlasHeight = 10;
    font.atlas.assign(1000, 0);
    font.glyphs.push_back({.codepoint = U' ', .advance = 10.0F});
    font.glyphs.push_back({.codepoint = U'?',
                           .x = 0,
                           .y = 0,
                           .width = 10,
                           .height = 10,
                           .offsetX = 0.0F,
                           .offsetY = -8.0F,
                           .advance = 10.0F});
    for (char32_t c = U'a'; c <= U'z'; ++c)
    {
        font.glyphs.push_back({.codepoint = c,
                               .x = 10,
                               .y = 0,
                               .width = 8,
                               .height = 10,
                               .offsetX = 1.0F,
                               .offsetY = -8.0F,
                               .advance = 10.0F});
    }
    font.kerning.push_back({.first = U'a', .second = U'v', .amount = -2.0F});
    return font;
}
} // namespace Meow2::GameUi::Testing
