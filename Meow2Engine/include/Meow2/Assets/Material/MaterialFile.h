/// @file
/// @brief Material files (`.m2material`): a material's PBR values and textures, or a material instance (a parent
///        plus the values it overrides), as Unreal has materials and material instances.

#pragma once

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Math/Color.h>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace Meow2::Assets
{
class AssetManager;

/// @brief The file extension of material files.
inline constexpr std::string_view c_materialExtension = ".m2material";

/// @brief How a material treats alpha.
enum class MaterialAlpha : std::uint8_t
{
    Opaque, ///< Alpha is ignored.
    Mask,   ///< Pixels whose alpha is below MaterialParameters::alphaCutoff are discarded.
    Blend,  ///< Blended over what's behind, sorted, no depth writes.
};

/// @brief A material's values: the metallic-roughness PBR model the renderer draws (techstack.md §11). Each texture
///        is a texture asset's ID, or the invalid ID for none. Plain data.
///
/// The defaults are a new material's: white, not metallic, half rough (Unreal's defaults), no textures.
struct MaterialParameters
{
    Math::Color baseColor{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear RGBA; multiplies the base colour texture.
    AssetId baseColorTexture{};                    ///< sRGB colour texture.
    float metallic = 0.0F;                         ///< 0..1; multiplies the metallic-roughness texture's B.
    float roughness = 0.5F;                        ///< 0..1; multiplies the metallic-roughness texture's G.
    AssetId metallicRoughnessTexture{};            ///< Linear texture: roughness in G, metallic in B (glTF's layout).
    AssetId normalTexture{};                       ///< Tangent-space normal map, +Y up.
    float normalScale = 1.0F;                      ///< Scales the normal map's X and Y.
    AssetId occlusionTexture{};                    ///< Linear texture, ambient occlusion in R.
    float occlusionStrength = 1.0F;                ///< 0..1.
    Math::Color emissive{0.0F, 0.0F, 0.0F, 1.0F};  ///< Linear RGB light it gives off; multiplies the emissive texture.
    AssetId emissiveTexture{};                     ///< sRGB colour texture.
    MaterialAlpha alpha = MaterialAlpha::Opaque;   ///< How alpha is used.
    float alphaCutoff = 0.5F;                      ///< MaterialAlpha::Mask: pixels below it are discarded.
    bool doubleSided = false;                      ///< Both sides drawn, each lit from its own side.

    // Coatings and reflections (glTF's KHR_materials_clearcoat, _sheen, _specular and _ior). The defaults change
    // nothing.
    float clearCoat = 0.0F;          ///< 0..1: a thin clear layer on top (car paint, varnish); multiplies its texture.
    AssetId clearCoatTexture{};      ///< Linear texture: the coat's strength in R.
    float clearCoatRoughness = 0.0F; ///< 0..1: how blurred the coat's reflections are; multiplies its texture.
    AssetId clearCoatRoughnessTexture{};            ///< Linear texture: the coat's roughness in G.
    AssetId clearCoatNormalTexture{};               ///< The coat's own normal map, +Y up; none: the coat is smooth.
    float clearCoatNormalScale = 1.0F;              ///< Scales the coat's normal map's X and Y.
    Math::Color sheenColor{0.0F, 0.0F, 0.0F, 1.0F}; ///< Linear RGB: the soft glow at the edges of cloth; black: none.
    AssetId sheenColorTexture{};                    ///< sRGB colour texture; multiplies `sheenColor`.
    float sheenRoughness = 0.0F;                    ///< 0..1: how far from the edges the sheen spreads.
    AssetId sheenRoughnessTexture{};                ///< The sheen's roughness in A (it can share the colour's texture).
    float specular = 1.0F;     ///< 0..1: how strongly non-metals reflect; 0 for none. Metals ignore it.
    AssetId specularTexture{}; ///< The reflection strength in A (it can share the colour's texture).
    Math::Color specularColor{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear RGB: tints non-metals' reflections seen face on.
    AssetId specularColorTexture{};                    ///< sRGB colour texture; multiplies `specularColor`.
    float ior =
        1.5F; ///< Index of refraction, 1 or more: water 1.33, most things 1.5, diamond 2.4. Higher reflects more.

    // Glass and liquids (KHR_materials_transmission and _volume): what's behind is seen through the surface, bent by
    // `ior`, blurred by `roughness` and tinted by the base colour.
    float transmission = 0.0F;                            ///< 0..1: how much light passes through; metals ignore it.
    AssetId transmissionTexture{};                        ///< Linear texture: multiplies it, in R.
    float thickness = 0.0F;                               ///< How thick it is, in the mesh's units; 0: a thin sheet.
    AssetId thicknessTexture{};                           ///< Linear texture: multiplies it, in G.
    Math::Color attenuationColor{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear RGB: white light after `attenuationDistance`.
    float attenuationDistance = 0.0F; ///< How far light goes until it has that colour, world units; 0: it stays clear.

    // Glow worked out by the shader, without textures: added to `emissive`, and seen on see-through materials too.
    Math::Color edgeColor{0.0F, 0.0F, 0.0F, 1.0F}; ///< Linear RGB: light at the outline, where the surface turns away
                                                   ///< from the camera; may be brighter than white; black: none.
    float edgeWidth = 0.3F;                        ///< 0..1: how far that light reaches in from the outline.
    Math::Color gridColor{0.0F, 0.0F, 0.0F, 1.0F}; ///< Linear RGB: glowing lines along the object's axes; black: none.
    float gridSize = 1.0F;                         ///< Metres from line to line, above 0, whatever the object's scale.
    float gridWidth = 0.03F;                       ///< How wide the lines are, in metres.
};

/// @brief One value of MaterialParameters, for overrides and editors.
enum class MaterialParam : std::uint8_t
{
    BaseColor,                 ///< MaterialParameters::baseColor.
    BaseColorTexture,          ///< MaterialParameters::baseColorTexture.
    Metallic,                  ///< MaterialParameters::metallic.
    Roughness,                 ///< MaterialParameters::roughness.
    MetallicRoughnessTexture,  ///< MaterialParameters::metallicRoughnessTexture.
    NormalTexture,             ///< MaterialParameters::normalTexture.
    NormalScale,               ///< MaterialParameters::normalScale.
    OcclusionTexture,          ///< MaterialParameters::occlusionTexture.
    OcclusionStrength,         ///< MaterialParameters::occlusionStrength.
    Emissive,                  ///< MaterialParameters::emissive.
    EmissiveTexture,           ///< MaterialParameters::emissiveTexture.
    Alpha,                     ///< MaterialParameters::alpha.
    AlphaCutoff,               ///< MaterialParameters::alphaCutoff.
    DoubleSided,               ///< MaterialParameters::doubleSided.
    ClearCoat,                 ///< MaterialParameters::clearCoat.
    ClearCoatTexture,          ///< MaterialParameters::clearCoatTexture.
    ClearCoatRoughness,        ///< MaterialParameters::clearCoatRoughness.
    ClearCoatRoughnessTexture, ///< MaterialParameters::clearCoatRoughnessTexture.
    ClearCoatNormalTexture,    ///< MaterialParameters::clearCoatNormalTexture.
    ClearCoatNormalScale,      ///< MaterialParameters::clearCoatNormalScale.
    SheenColor,                ///< MaterialParameters::sheenColor.
    SheenColorTexture,         ///< MaterialParameters::sheenColorTexture.
    SheenRoughness,            ///< MaterialParameters::sheenRoughness.
    SheenRoughnessTexture,     ///< MaterialParameters::sheenRoughnessTexture.
    Specular,                  ///< MaterialParameters::specular.
    SpecularTexture,           ///< MaterialParameters::specularTexture.
    SpecularColor,             ///< MaterialParameters::specularColor.
    SpecularColorTexture,      ///< MaterialParameters::specularColorTexture.
    Ior,                       ///< MaterialParameters::ior.
    Transmission,              ///< MaterialParameters::transmission.
    TransmissionTexture,       ///< MaterialParameters::transmissionTexture.
    Thickness,                 ///< MaterialParameters::thickness.
    ThicknessTexture,          ///< MaterialParameters::thicknessTexture.
    AttenuationColor,          ///< MaterialParameters::attenuationColor.
    AttenuationDistance,       ///< MaterialParameters::attenuationDistance.
    EdgeColor,                 ///< MaterialParameters::edgeColor.
    EdgeWidth,                 ///< MaterialParameters::edgeWidth.
    GridColor,                 ///< MaterialParameters::gridColor.
    GridSize,                  ///< MaterialParameters::gridSize.
    GridWidth,                 ///< MaterialParameters::gridWidth.
    Count,                     ///< The number of values, not one of them.
};

/// @brief How a MaterialParam's value is stored and edited.
enum class MaterialValueKind : std::uint8_t
{
    Color,   ///< Math::Color: four numbers in the file.
    Float,   ///< float.
    Texture, ///< AssetId of a texture: its ID as text, "" for none.
    Bool,    ///< bool.
    Alpha,   ///< MaterialAlpha: its name ("opaque", "mask", "blend").
};

/// @brief A MaterialParam's name in files and commands, and how it's stored. Plain data.
struct MaterialParamInfo
{
    std::string_view name;  ///< The key in files and commands, e.g. `roughness`.
    MaterialValueKind kind; ///< How it's stored.
};

/// @brief Every MaterialParam's name and kind, in MaterialParam order (the order files list them in).
/// @return The table.
[[nodiscard]] const std::array<MaterialParamInfo, static_cast<std::size_t>(MaterialParam::Count)>& materialParams();

/// @brief The contents of a `.m2material` file. Plain data.
///
/// A **material** has no parent: its values are the defaults with its overridden ones applied. A **material instance**
/// has a parent material (or instance): it takes the parent's resolved values and changes only the ones it overrides,
/// so editing the parent changes every instance that doesn't override that value (Unreal's Material Instances).
struct MaterialFile
{
    AssetId parent{};             ///< The parent material's ID; the invalid ID for a material that isn't an instance.
    MaterialParameters values{};  ///< The values; only the overridden ones mean anything.
    std::uint64_t overridden = 0; ///< Bit `1 << MaterialParam`: which values this file sets.
};

/// @brief Whether a material file sets a value.
/// @param file  The file.
/// @param param The value.
/// @return True if `file` overrides it.
[[nodiscard]] bool isOverridden(const MaterialFile& file, MaterialParam param);

/// @brief Marks a value as set or inherited.
/// @param file     The file.
/// @param param    The value.
/// @param override True to set it (its value in `file.values` counts), false to inherit it from the parent.
void setOverridden(MaterialFile& file, MaterialParam param, bool override);

/// @brief A new material with every value set to the defaults (no parent).
/// @return The file.
[[nodiscard]] MaterialFile newMaterial();

/// @brief A new instance of a material, overriding nothing yet.
/// @param parent The parent material's ID.
/// @return The file.
[[nodiscard]] MaterialFile newMaterialInstance(AssetId parent);

/// @brief Reads a `.m2material` file's text.
/// @param text The file's contents (TOML).
/// @param path Its path, for messages.
/// @return The file; ErrorCode::ParseError for broken TOML, another format, a newer version, an unknown key or a value
///         of the wrong type, with the path and the key in the message. Never asserts.
[[nodiscard]] Result<MaterialFile> parseMaterial(std::string_view text, std::string_view path);

/// @brief Writes a material file's text: a header, the parent if any, then the overridden values in MaterialParam
///        order, so the same file always gives the same text (git diffs stay small).
/// @param file The file.
/// @return The text.
[[nodiscard]] std::string writeMaterial(const MaterialFile& file);

/// @brief Reads a material file by its asset ID.
/// @param assets The asset manager (its `.meta` records); the file is read through its file system.
/// @param id     The material's ID.
/// @return The file, or why not (unknown ID, unreadable, broken).
[[nodiscard]] Result<MaterialFile> loadMaterial(const AssetManager& assets, AssetId id);

/// @brief Finds a material file by ID; resolveMaterial() calls it for the material and each parent.
using MaterialLoader = std::function<Result<MaterialFile>(AssetId)>;

/// @brief The values a material draws with: the defaults, then each file from the root of its parent chain down to
///        the material itself, each applying the values it overrides.
/// @param id   The material (or instance).
/// @param load Reads a material file by ID.
/// @return The values; the loader's error for a missing material or parent; ErrorCode::InvalidArgument for a parent
///         chain that loops or is deeper than 16 (an instance of an instance of …).
[[nodiscard]] Result<MaterialParameters> resolveMaterial(AssetId id, const MaterialLoader& load);

/// @brief One value of MaterialParameters, whatever its kind: what editors and commands pass around.
using MaterialValue = std::variant<Math::Color, float, AssetId, bool, MaterialAlpha>;

/// @brief Reads one value.
/// @param values The values.
/// @param param  Which.
/// @return The value; its alternative matches materialParams()[param].kind.
[[nodiscard]] MaterialValue materialValue(const MaterialParameters& values, MaterialParam param);

/// @brief Writes one value.
/// @param values The values.
/// @param param  Which.
/// @param value  The value.
/// @return Nothing, or ErrorCode::InvalidArgument when the value's kind isn't the parameter's, or a number is out of
/// its
///         range (most lie in 0..1, `ior` starts at 1), or a colour channel is negative or not finite.
[[nodiscard]] Result<void> setMaterialValue(MaterialParameters& values, MaterialParam param,
                                            const MaterialValue& value);

/// @brief A MaterialAlpha's name in files and commands: `opaque`, `mask` or `blend`.
/// @param alpha The mode.
/// @return Its name.
[[nodiscard]] std::string_view materialAlphaName(MaterialAlpha alpha);

/// @brief The MaterialAlpha with a name.
/// @param name `opaque`, `mask` or `blend`.
/// @return The mode, or empty for another name.
[[nodiscard]] std::optional<MaterialAlpha> parseMaterialAlpha(std::string_view name);

/// @brief The MaterialParam with a name.
/// @param name The name in files and commands, e.g. `roughness`.
/// @return The parameter, or empty for an unknown name.
[[nodiscard]] std::optional<MaterialParam> findMaterialParam(std::string_view name);
} // namespace Meow2::Assets
