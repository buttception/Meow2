/// @file
/// @brief renderMaterialPreview() (MaterialPreview.h).

#include "Editing/MaterialPreview.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace Meow2::Editor
{
namespace
{
constexpr float c_pi = std::numbers::pi_v<float>;

/// @brief A small 3-vector for the shading maths (Math's DirectXMath types would be heavier here, per pixel).
struct V3
{
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
};

V3 operator+(V3 a, V3 b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
V3 operator*(V3 a, float s)
{
    return {a.x * s, a.y * s, a.z * s};
}
V3 operator*(V3 a, V3 b)
{
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}
float dot(V3 a, V3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
V3 cross(V3 a, V3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
V3 normalize(V3 v)
{
    const float length = std::sqrt(dot(v, v));
    return length > 0.0F ? v * (1.0F / length) : V3{0.0F, 0.0F, 1.0F};
}

/// @brief sRGB-encoded 0..1 to linear.
float toLinear(float c)
{
    return c <= 0.04045F ? c / 12.92F : std::pow((c + 0.055F) / 1.055F, 2.4F);
}

/// @brief Linear 0..1 to sRGB-encoded 0..255.
int toSrgbByte(float c)
{
    c = std::clamp(c, 0.0F, 1.0F);
    const float encoded = c <= 0.0031308F ? c * 12.92F : 1.055F * std::pow(c, 1.0F / 2.4F) - 0.055F;
    return static_cast<int>(std::lround(encoded * 255.0F));
}

/// @brief ACES-style filmic curve (Narkowicz's fit): keeps bright highlights from clipping flat.
float toneMap(float x)
{
    return std::clamp((x * (2.51F * x + 0.03F)) / (x * (2.43F * x + 0.59F) + 0.14F), 0.0F, 1.0F);
}

/// @brief A texel (nearest, wrapping) as four 0..1 values, as stored; white when there's no texture.
std::array<float, 4> sample(const QImage* image, float u, float v)
{
    if (image == nullptr || image->isNull())
    {
        return {1.0F, 1.0F, 1.0F, 1.0F};
    }
    const auto wrap = [](float t)
    {
        return t - std::floor(t);
    };
    const int x = std::min(image->width() - 1, static_cast<int>(wrap(u) * static_cast<float>(image->width())));
    const int y = std::min(image->height() - 1, static_cast<int>(wrap(v) * static_cast<float>(image->height())));
    const QRgb pixel = image->pixel(x, y);
    return {static_cast<float>(qRed(pixel)) / 255.0F, static_cast<float>(qGreen(pixel)) / 255.0F,
            static_cast<float>(qBlue(pixel)) / 255.0F, static_cast<float>(qAlpha(pixel)) / 255.0F};
}

/// @brief How much light a clear coat reflects at an angle to its surface (Schlick, 4 % face on).
float coatFresnel(float cosine)
{
    return 0.04F + 0.96F * std::pow(1.0F - cosine, 5.0F);
}

/// @brief How much of a pixel a material's grid covers on the preview's sphere, which is 1 m wide: the shader's
///        gridCoverage() (Vertices.hlsli).
float gridCoverage(const V3& normal, float metresPerPixel, float size, float width)
{
    float dark = 1.0F;
    for (const float n : {normal.x, normal.y, normal.z})
    {
        const float slant = std::sqrt(std::max(0.0F, 1.0F - n * n));
        const float share = slant < 0.05F ? 0.0F : std::clamp(width / size, 0.0F, 1.0F) * slant;
        const float span = std::max(metresPerPixel * slant / size, 0.002F);
        const float from = n * 0.5F / size + 0.5F * share - 0.5F * span;
        const float to = from + span;
        const auto within = [share](float t)
        {
            return std::min(t - std::floor(t), share);
        };
        const float covered = ((std::floor(to) - std::floor(from)) * share + within(to) - within(from)) / span;
        dark *= 1.0F - std::clamp(covered, 0.0F, 1.0F);
    }
    return 1.0F - dark;
}

/// @brief The checkerboard behind the sphere and through transparent materials, linear.
V3 background(float x, float y)
{
    const bool light = std::fmod(std::floor(x / 10.0F) + std::floor(y / 10.0F), 2.0F) == 0.0F;
    const float value = light ? 0.045F : 0.025F;
    return {value, value, value};
}
} // namespace

QImage renderMaterialPreview(const Assets::MaterialParameters& material, const PreviewTextures& textures, int size)
{
    QImage image(std::max(1, size), std::max(1, size), QImage::Format_RGB32); // rows written as QRgb
    const auto find = [&](AssetId id) -> const QImage*
    {
        return id.isValid() && textures ? textures(id) : nullptr;
    };
    const QImage* baseTexture = find(material.baseColorTexture);
    const QImage* mrTexture = find(material.metallicRoughnessTexture);
    const QImage* normalTexture = find(material.normalTexture);
    const QImage* occlusionTexture = find(material.occlusionTexture);
    const QImage* emissiveTexture = find(material.emissiveTexture);
    const QImage* coatTexture = find(material.clearCoatTexture);
    const QImage* coatRoughnessTexture = find(material.clearCoatRoughnessTexture);
    const QImage* sheenTexture = find(material.sheenColorTexture);
    const QImage* sheenRoughnessTexture = find(material.sheenRoughnessTexture);
    const QImage* specularTexture = find(material.specularTexture);
    const QImage* specularColorTexture = find(material.specularColorTexture);
    const QImage* transmissionTexture = find(material.transmissionTexture);
    const QImage* thicknessTexture = find(material.thicknessTexture);
    const float bend = (material.ior - 1.0F) / (material.ior + 1.0F);
    const float headOn = bend * bend; // what a non-metal reflects face on

    const V3 light = normalize({-0.55F, 0.65F, 0.55F}); // the sun: upper left, in front
    const float sun = 3.0F;                             // its brightness
    const float sky = 0.35F;                            // the soft light from everywhere
    const V3 view{0.0F, 0.0F, 1.0F};
    const float radius = static_cast<float>(image.width()) * 0.46F;
    const float centre = static_cast<float>(image.width()) * 0.5F;

    for (int py = 0; py < image.height(); ++py)
    {
        auto* row = reinterpret_cast<QRgb*>(image.scanLine(py));
        for (int px = 0; px < image.width(); ++px)
        {
            const float x = (static_cast<float>(px) + 0.5F - centre) / radius;
            const float y = (centre - static_cast<float>(py) - 0.5F) / radius;
            const float r2 = x * x + y * y;
            V3 colour = background(static_cast<float>(px), static_cast<float>(py));
            if (r2 <= 1.0F)
            {
                const V3 normal{x, y, std::sqrt(1.0F - r2)};
                // Texture coordinates: around the sphere (the front half is one copy), and from top to bottom.
                const float phi = std::atan2(normal.x, normal.z);
                const float u = phi / c_pi + 0.5F;
                const float v = std::acos(std::clamp(normal.y, -1.0F, 1.0F)) / c_pi;

                const std::array<float, 4> base = sample(baseTexture, u, v);
                const V3 albedo = V3{material.baseColor.r, material.baseColor.g, material.baseColor.b} *
                                  V3{toLinear(base[0]), toLinear(base[1]), toLinear(base[2])};
                float alpha = material.baseColor.a * base[3];
                const std::array<float, 4> mr = sample(mrTexture, u, v);
                const float roughness = std::clamp(material.roughness * mr[1], 0.04F, 1.0F);
                const float metallic = std::clamp(material.metallic * mr[2], 0.0F, 1.0F);
                const float occlusion = 1.0F + material.occlusionStrength * (sample(occlusionTexture, u, v)[0] - 1.0F);

                // The normal map, in the sphere's tangent frame: tangent along u, bitangent up the picture.
                V3 n = normal;
                if (normalTexture != nullptr)
                {
                    const std::array<float, 4> texel = sample(normalTexture, u, v);
                    const float nx = (texel[0] * 2.0F - 1.0F) * material.normalScale;
                    const float ny = (texel[1] * 2.0F - 1.0F) * material.normalScale;
                    const float nz = std::sqrt(std::max(0.0F, 1.0F - nx * nx - ny * ny));
                    const V3 tangent{std::cos(phi), 0.0F, -std::sin(phi)};
                    const V3 bitangent = cross(normal, tangent);
                    n = normalize(tangent * nx + bitangent * ny + normal * nz);
                }

                const float nDotL = std::max(0.0F, dot(n, light));
                const float nDotV = std::max(1e-4F, dot(n, view));
                const V3 half = normalize(light + view);
                const float nDotH = std::max(0.0F, dot(n, half));
                const float vDotH = std::max(0.0F, dot(view, half));
                const float strength = material.specular * sample(specularTexture, u, v)[3];
                const std::array<float, 4> tint = sample(specularColorTexture, u, v);
                const V3 reflects = V3{std::min(1.0F, headOn * material.specularColor.r * toLinear(tint[0])),
                                       std::min(1.0F, headOn * material.specularColor.g * toLinear(tint[1])),
                                       std::min(1.0F, headOn * material.specularColor.b * toLinear(tint[2]))} *
                                    strength;
                const V3 f0 = reflects * (1.0F - metallic) + albedo * metallic;
                const float f90 = strength * (1.0F - metallic) + metallic;
                const float fresnelWeight = std::pow(1.0F - vDotH, 5.0F);
                const V3 fresnel = f0 + (V3{f90, f90, f90} + f0 * -1.0F) * fresnelWeight;
                const float a = roughness * roughness;
                const float a2 = a * a;
                const float d = nDotH * nDotH * (a2 - 1.0F) + 1.0F;
                const float distribution = a2 / (c_pi * d * d);
                const float k = (roughness + 1.0F) * (roughness + 1.0F) / 8.0F;
                const float geometry = (nDotL / (nDotL * (1.0F - k) + k)) * (nDotV / (nDotV * (1.0F - k) + k));
                const V3 specular = fresnel * (distribution * geometry / std::max(1e-4F, 4.0F * nDotL * nDotV));
                const float through = material.transmission * sample(transmissionTexture, u, v)[0];
                const V3 scattering = albedo * ((1.0F - metallic) * (1.0F - through));
                const V3 diffuse = scattering * (1.0F / c_pi);
                const V3 direct = (diffuse + specular) * (sun * nDotL);
                const V3 ambient = (scattering + f0 * 0.5F) * (sky * occlusion);
                const std::array<float, 4> glow = sample(emissiveTexture, u, v);
                V3 emissive = V3{material.emissive.r, material.emissive.g, material.emissive.b} *
                              V3{toLinear(glow[0]), toLinear(glow[1]), toLinear(glow[2])};
                const auto gives = [](const Math::Color& color)
                {
                    return color.r > 0.0F || color.g > 0.0F || color.b > 0.0F;
                };
                const float outline = gives(material.edgeColor) ? std::pow(std::max(0.0F, 1.0F - dot(n, view)),
                                                                           1.0F / std::max(material.edgeWidth, 0.02F))
                                                                : 0.0F;
                const float lines = gives(material.gridColor)
                                        ? gridCoverage(normal, 0.5F / radius, material.gridSize, material.gridWidth)
                                        : 0.0F;
                if (outline > 0.0F || lines > 0.0F)
                {
                    V3 added = V3{material.edgeColor.r, material.edgeColor.g, material.edgeColor.b} * outline +
                               V3{material.gridColor.r, material.gridColor.g, material.gridColor.b} * lines;
                    if (material.alpha == Assets::MaterialAlpha::Blend)
                    {
                        alpha += (1.0F - alpha) * std::max(outline, lines); // as solid as it glows, as in the shader
                        added = added * (1.0F / std::max(alpha, 1e-4F));
                    }
                    emissive = emissive + added;
                }
                V3 lit = direct + ambient;
                if (through > 0.0F)
                {
                    // Glass: the checkerboard, bent and tinted by as much glass as it's thick. The sphere is 1 m wide.
                    const float thickness = material.thickness * sample(thicknessTexture, u, v)[1];
                    const float ratio = 1.0F / std::max(material.ior, 1.0F);
                    const float bent = ratio * nDotV - std::sqrt(1.0F - ratio * ratio * (1.0F - nDotV * nDotV));
                    const float shift = thickness * 2.0F * radius * bent; // along the normal, in pixels
                    V3 behind = background(static_cast<float>(px) + n.x * shift, static_cast<float>(py) - n.y * shift);
                    const float blur =
                        roughness <= 0.045F ? 0.0F : roughness * std::clamp(material.ior * 2.0F - 2.0F, 0.0F, 1.0F);
                    const float average = 0.035F; // the squares', which is all that frosted glass leaves of them
                    behind = behind * (1.0F - blur) + V3{average, average, average} * blur;
                    if (material.attenuationDistance > 0.0F)
                    {
                        const float share = thickness / material.attenuationDistance;
                        behind = behind * V3{std::pow(std::max(material.attenuationColor.r, 1e-6F), share),
                                             std::pow(std::max(material.attenuationColor.g, 1e-6F), share),
                                             std::pow(std::max(material.attenuationColor.b, 1e-6F), share)};
                    }
                    lit = lit + behind * albedo * (through * (1.0F - metallic));
                }

                // A sheen, then a clear coat, each taking what it reflects from what's under it.
                const std::array<float, 4> fibres = sample(sheenTexture, u, v);
                const V3 sheen = V3{material.sheenColor.r, material.sheenColor.g, material.sheenColor.b} *
                                 V3{toLinear(fibres[0]), toLinear(fibres[1]), toLinear(fibres[2])};
                const float strongest = std::max({sheen.x, sheen.y, sheen.z});
                if (strongest > 0.0F)
                {
                    const float spread =
                        std::clamp(material.sheenRoughness * sample(sheenRoughnessTexture, u, v)[3], 0.1F, 1.0F);
                    const float sine = std::sqrt(std::max(0.0F, 1.0F - nDotH * nDotH));
                    const float lobe = (2.0F + 1.0F / spread) * std::pow(sine, 1.0F / spread) / (2.0F * c_pi) /
                                       (4.0F * std::max(1e-4F, nDotL + nDotV - nDotL * nDotV));
                    const float edge = std::pow(1.0F - nDotV, 2.0F) * 0.5F; // roughly what comes from all around
                    lit = lit * (1.0F - std::min(1.0F, strongest) * edge) +
                          sheen * (lobe * sun * nDotL + edge * sky * occlusion);
                }
                lit = lit + emissive;
                const float coat = material.clearCoat * sample(coatTexture, u, v)[0];
                if (coat > 0.0F)
                {
                    const float rough =
                        std::clamp(material.clearCoatRoughness * sample(coatRoughnessTexture, u, v)[1], 0.045F, 1.0F);
                    const float coatNDotL = std::max(0.0F, dot(normal, light)); // smooth: the sphere's own normal
                    const float coatNDotV = std::max(1e-4F, dot(normal, view));
                    const float coatNDotH = std::max(0.0F, dot(normal, half));
                    const float c2 = rough * rough * rough * rough;
                    const float cd = coatNDotH * coatNDotH * (c2 - 1.0F) + 1.0F;
                    const float highlight = c2 / (c_pi * cd * cd) * coatFresnel(vDotH) * 0.25F * sun * coatNDotL;
                    const float mirrored = coatFresnel(coatNDotV);
                    const float shine = coat * (highlight + mirrored * sky * occlusion);
                    lit = lit * (1.0F - coat * mirrored) + V3{shine, shine, shine};
                }

                switch (material.alpha)
                {
                    case Assets::MaterialAlpha::Opaque:
                        colour = lit;
                        break;
                    case Assets::MaterialAlpha::Mask:
                        colour = alpha >= material.alphaCutoff ? lit : colour;
                        break;
                    case Assets::MaterialAlpha::Blend:
                        colour = lit * alpha + colour * (1.0F - alpha);
                        break;
                }
            }
            row[px] = qRgb(toSrgbByte(toneMap(colour.x)), toSrgbByte(toneMap(colour.y)), toSrgbByte(toneMap(colour.z)));
        }
    }
    return image;
}
} // namespace Meow2::Editor
