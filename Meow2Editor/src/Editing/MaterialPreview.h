#pragma once

/// @file
/// @brief The material editor's preview: a sphere with a material, shaded on the CPU.

#include <Meow2/Assets/Material/MaterialFile.h>

#include <functional>
#include <QImage>

namespace Meow2::Editor
{
/// @brief Finds a texture's picture (RGBA, as stored: sRGB for colour textures) by asset ID; null when it has none.
using PreviewTextures = std::function<const QImage*(AssetId)>;

/// @brief Draws a sphere with a material, lit by one sun from the upper left and a soft sky, as the material editor's
///        preview (Unreal shows a sphere too).
///
/// The shading follows the renderer's model, simplified: metallic-roughness PBR (Lambert diffuse, GGX highlight,
/// Schlick Fresnel), the normal map, occlusion on the sky light, emissive, alpha mask and blend over a checkerboard,
/// then a filmic tone curve and sRGB. Textures wrap around the sphere twice (the front half shows one copy whole). It's
/// a preview: no shadows, no image-based reflections, so a smooth metal looks darker than in the scene.
/// @param material The values (Assets::resolveMaterial()).
/// @param textures Finds the textures it names.
/// @param size     The picture's width and height, in pixels.
/// @return The picture, opaque RGB.
/// @note Thread-safe; about a millisecond per 10 000 pixels.
[[nodiscard]] QImage renderMaterialPreview(const Assets::MaterialParameters& material, const PreviewTextures& textures,
                                           int size);
} // namespace Meow2::Editor
