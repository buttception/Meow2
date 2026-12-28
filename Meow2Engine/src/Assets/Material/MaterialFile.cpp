/// @file
/// @brief Material files (MaterialFile.h).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Material/MaterialFile.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <toml++/toml.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <type_traits>
#include <vector>

namespace Meow2::Assets
{
namespace
{
/// @brief The `format` line every material file starts with.
constexpr std::string_view c_format = "meow2.material";
/// @brief The newest file version this build reads and the one it writes.
constexpr std::int64_t c_version = 1;
/// @brief The deepest parent chain resolveMaterial() follows: deeper is almost surely a mistake (or a loop).
constexpr std::size_t c_maxChain = 16;
/// @brief MaterialAlpha's names, by value.
constexpr std::array<std::string_view, 3> c_alphaNames{"opaque", "mask", "blend"};

/// @brief Calls `function` with a reference to `param`'s member of `values`.
template <class Values, class Function>
void visitValue(Values& values, MaterialParam param, Function&& function)
{
    switch (param)
    {
        case MaterialParam::BaseColor:
            function(values.baseColor);
            return;
        case MaterialParam::BaseColorTexture:
            function(values.baseColorTexture);
            return;
        case MaterialParam::Metallic:
            function(values.metallic);
            return;
        case MaterialParam::Roughness:
            function(values.roughness);
            return;
        case MaterialParam::MetallicRoughnessTexture:
            function(values.metallicRoughnessTexture);
            return;
        case MaterialParam::NormalTexture:
            function(values.normalTexture);
            return;
        case MaterialParam::NormalScale:
            function(values.normalScale);
            return;
        case MaterialParam::OcclusionTexture:
            function(values.occlusionTexture);
            return;
        case MaterialParam::OcclusionStrength:
            function(values.occlusionStrength);
            return;
        case MaterialParam::Emissive:
            function(values.emissive);
            return;
        case MaterialParam::EmissiveTexture:
            function(values.emissiveTexture);
            return;
        case MaterialParam::Alpha:
            function(values.alpha);
            return;
        case MaterialParam::AlphaCutoff:
            function(values.alphaCutoff);
            return;
        case MaterialParam::DoubleSided:
            function(values.doubleSided);
            return;
        case MaterialParam::ClearCoat:
            function(values.clearCoat);
            return;
        case MaterialParam::ClearCoatTexture:
            function(values.clearCoatTexture);
            return;
        case MaterialParam::ClearCoatRoughness:
            function(values.clearCoatRoughness);
            return;
        case MaterialParam::ClearCoatRoughnessTexture:
            function(values.clearCoatRoughnessTexture);
            return;
        case MaterialParam::ClearCoatNormalTexture:
            function(values.clearCoatNormalTexture);
            return;
        case MaterialParam::ClearCoatNormalScale:
            function(values.clearCoatNormalScale);
            return;
        case MaterialParam::SheenColor:
            function(values.sheenColor);
            return;
        case MaterialParam::SheenColorTexture:
            function(values.sheenColorTexture);
            return;
        case MaterialParam::SheenRoughness:
            function(values.sheenRoughness);
            return;
        case MaterialParam::SheenRoughnessTexture:
            function(values.sheenRoughnessTexture);
            return;
        case MaterialParam::Specular:
            function(values.specular);
            return;
        case MaterialParam::SpecularTexture:
            function(values.specularTexture);
            return;
        case MaterialParam::SpecularColor:
            function(values.specularColor);
            return;
        case MaterialParam::SpecularColorTexture:
            function(values.specularColorTexture);
            return;
        case MaterialParam::Ior:
            function(values.ior);
            return;
        case MaterialParam::Transmission:
            function(values.transmission);
            return;
        case MaterialParam::TransmissionTexture:
            function(values.transmissionTexture);
            return;
        case MaterialParam::Thickness:
            function(values.thickness);
            return;
        case MaterialParam::ThicknessTexture:
            function(values.thicknessTexture);
            return;
        case MaterialParam::AttenuationColor:
            function(values.attenuationColor);
            return;
        case MaterialParam::AttenuationDistance:
            function(values.attenuationDistance);
            return;
        case MaterialParam::EdgeColor:
            function(values.edgeColor);
            return;
        case MaterialParam::EdgeWidth:
            function(values.edgeWidth);
            return;
        case MaterialParam::GridColor:
            function(values.gridColor);
            return;
        case MaterialParam::GridSize:
            function(values.gridSize);
            return;
        case MaterialParam::GridWidth:
            function(values.gridWidth);
            return;
        case MaterialParam::Count:
            return;
    }
}

/// @brief Every MaterialParam, in order.
std::vector<MaterialParam> allParams()
{
    std::vector<MaterialParam> params;
    for (std::size_t i = 0; i < static_cast<std::size_t>(MaterialParam::Count); ++i)
    {
        params.push_back(static_cast<MaterialParam>(i));
    }
    return params;
}

/// @brief Values that must lie in 0..1 (the shader multiplies textures by them).
bool isUnitRange(MaterialParam param)
{
    return param == MaterialParam::Metallic || param == MaterialParam::Roughness ||
           param == MaterialParam::OcclusionStrength || param == MaterialParam::AlphaCutoff ||
           param == MaterialParam::ClearCoat || param == MaterialParam::ClearCoatRoughness ||
           param == MaterialParam::SheenRoughness || param == MaterialParam::Specular ||
           param == MaterialParam::Transmission || param == MaterialParam::EdgeWidth;
}

/// @brief What's wrong with a number for `param`, or empty when it's in range.
std::string_view rangeProblem(MaterialParam param, float value)
{
    if (!std::isfinite(value))
    {
        return "expected a number";
    }
    if (isUnitRange(param) && (value < 0.0F || value > 1.0F))
    {
        return "expected a number from 0 to 1";
    }
    if (param == MaterialParam::Ior && value < 1.0F)
    {
        return "expected a number of 1 or more"; // light is never faster than in a vacuum
    }
    if (param == MaterialParam::GridSize && value <= 0.0F)
    {
        return "expected a number above 0";
    }
    if ((param == MaterialParam::Thickness || param == MaterialParam::AttenuationDistance ||
         param == MaterialParam::GridWidth) &&
        value < 0.0F)
    {
        return "expected a number of 0 or more";
    }
    return {};
}

/// @brief A float as TOML: the shortest text that reads back as the same float, always with a decimal point, so the
///        file says "float" even for whole numbers.
std::string floatText(float value)
{
    std::string text = std::format("{}", value);
    if (text.find_first_of(".eEn") == std::string::npos) // n: "nan" and "inf" never reach here (refused when read)
    {
        text += ".0";
    }
    return text;
}

/// @brief Builds the "path: key: problem" error.
Unexpected<Error> materialError(std::string_view path, std::string_view key, std::string_view problem)
{
    return fail(ErrorCode::ParseError,
                key.empty() ? std::format("{}: {}", path, problem) : std::format("{}: {}: {}", path, key, problem));
}

/// @brief Reads a float from a TOML node (integers count too); empty for anything else or a non-finite number.
std::optional<float> readFloat(const toml::node& node)
{
    const std::optional<double> number = node.value<double>();
    if (!number || !std::isfinite(*number))
    {
        return std::nullopt;
    }
    return static_cast<float>(*number);
}

/// @brief Reads one value of `param` from `node` into `values`.
/// @return Nothing, or what's wrong with it.
Result<void> readValue(const toml::node& node, MaterialParam param, MaterialParameters& values, std::string_view path)
{
    const MaterialParamInfo& info = materialParams()[static_cast<std::size_t>(param)];
    Result<void> result{};
    visitValue(values, param,
               [&](auto& value)
               {
                   using Value = std::remove_cvref_t<decltype(value)>;
                   if constexpr (std::is_same_v<Value, Math::Color>)
                   {
                       const toml::array* array = node.as_array();
                       std::array<float, 4> channels{};
                       bool ok = array != nullptr && array->size() == 4;
                       for (std::size_t i = 0; ok && i < 4; ++i)
                       {
                           const std::optional<float> channel = readFloat(*array->get(i));
                           ok = channel.has_value() && *channel >= 0.0F;
                           channels[i] = channel.value_or(0.0F);
                       }
                       if (!ok)
                       {
                           result = materialError(path, info.name, "expected four numbers, none below 0");
                           return;
                       }
                       value = Math::Color{channels[0], channels[1], channels[2], channels[3]};
                   }
                   else if constexpr (std::is_same_v<Value, float>)
                   {
                       const std::optional<float> number = readFloat(node);
                       const std::string_view problem =
                           number ? rangeProblem(param, *number)
                                  : (isUnitRange(param) ? "expected a number from 0 to 1" : "expected a number");
                       if (!problem.empty())
                       {
                           result = materialError(path, info.name, problem);
                           return;
                       }
                       value = *number;
                   }
                   else if constexpr (std::is_same_v<Value, AssetId>)
                   {
                       const std::optional<std::string> text = node.value_exact<std::string>();
                       if (!text)
                       {
                           result = materialError(path, info.name, "expected a texture's asset ID, or \"\" for none");
                           return;
                       }
                       if (text->empty())
                       {
                           value = AssetId{};
                           return;
                       }
                       const Result<Uuid> uuid = Uuid::parse(*text);
                       const Result<AssetId> id =
                           uuid ? AssetId::fromUuid(*uuid) : Result<AssetId>{Unexpected<Error>{uuid.error()}};
                       if (!id)
                       {
                           result = materialError(path, info.name, id.error().message);
                           return;
                       }
                       value = *id;
                   }
                   else if constexpr (std::is_same_v<Value, bool>)
                   {
                       const std::optional<bool> flag = node.value_exact<bool>();
                       if (!flag)
                       {
                           result = materialError(path, info.name, "expected true or false");
                           return;
                       }
                       value = *flag;
                   }
                   else if constexpr (std::is_same_v<Value, MaterialAlpha>)
                   {
                       const std::optional<std::string> text = node.value_exact<std::string>();
                       const auto found = text ? std::ranges::find(c_alphaNames, *text) : c_alphaNames.end();
                       if (found == c_alphaNames.end())
                       {
                           result = materialError(path, info.name, "expected \"opaque\", \"mask\" or \"blend\"");
                           return;
                       }
                       value = static_cast<MaterialAlpha>(found - c_alphaNames.begin());
                   }
               });
    return result;
}

/// @brief One value of `param` as TOML text.
std::string valueText(const MaterialParameters& values, MaterialParam param)
{
    std::string text;
    visitValue(values, param,
               [&](const auto& value)
               {
                   using Value = std::remove_cvref_t<decltype(value)>;
                   if constexpr (std::is_same_v<Value, Math::Color>)
                   {
                       text = std::format("[{}, {}, {}, {}]", floatText(value.r), floatText(value.g),
                                          floatText(value.b), floatText(value.a));
                   }
                   else if constexpr (std::is_same_v<Value, float>)
                   {
                       text = floatText(value);
                   }
                   else if constexpr (std::is_same_v<Value, AssetId>)
                   {
                       text = value.isValid() ? std::format("\"{}\"", value.uuid().toString()) : "\"\"";
                   }
                   else if constexpr (std::is_same_v<Value, bool>)
                   {
                       text = value ? "true" : "false";
                   }
                   else if constexpr (std::is_same_v<Value, MaterialAlpha>)
                   {
                       text = std::format("\"{}\"", c_alphaNames[static_cast<std::size_t>(value)]);
                   }
               });
    return text;
}
} // namespace

const std::array<MaterialParamInfo, static_cast<std::size_t>(MaterialParam::Count)>& materialParams()
{
    static constexpr std::array<MaterialParamInfo, static_cast<std::size_t>(MaterialParam::Count)> c_params{{
        {"baseColor", MaterialValueKind::Color},
        {"baseColorTexture", MaterialValueKind::Texture},
        {"metallic", MaterialValueKind::Float},
        {"roughness", MaterialValueKind::Float},
        {"metallicRoughnessTexture", MaterialValueKind::Texture},
        {"normalTexture", MaterialValueKind::Texture},
        {"normalScale", MaterialValueKind::Float},
        {"occlusionTexture", MaterialValueKind::Texture},
        {"occlusionStrength", MaterialValueKind::Float},
        {"emissive", MaterialValueKind::Color},
        {"emissiveTexture", MaterialValueKind::Texture},
        {"alpha", MaterialValueKind::Alpha},
        {"alphaCutoff", MaterialValueKind::Float},
        {"doubleSided", MaterialValueKind::Bool},
        {"clearCoat", MaterialValueKind::Float},
        {"clearCoatTexture", MaterialValueKind::Texture},
        {"clearCoatRoughness", MaterialValueKind::Float},
        {"clearCoatRoughnessTexture", MaterialValueKind::Texture},
        {"clearCoatNormalTexture", MaterialValueKind::Texture},
        {"clearCoatNormalScale", MaterialValueKind::Float},
        {"sheenColor", MaterialValueKind::Color},
        {"sheenColorTexture", MaterialValueKind::Texture},
        {"sheenRoughness", MaterialValueKind::Float},
        {"sheenRoughnessTexture", MaterialValueKind::Texture},
        {"specular", MaterialValueKind::Float},
        {"specularTexture", MaterialValueKind::Texture},
        {"specularColor", MaterialValueKind::Color},
        {"specularColorTexture", MaterialValueKind::Texture},
        {"ior", MaterialValueKind::Float},
        {"transmission", MaterialValueKind::Float},
        {"transmissionTexture", MaterialValueKind::Texture},
        {"thickness", MaterialValueKind::Float},
        {"thicknessTexture", MaterialValueKind::Texture},
        {"attenuationColor", MaterialValueKind::Color},
        {"attenuationDistance", MaterialValueKind::Float},
        {"edgeColor", MaterialValueKind::Color},
        {"edgeWidth", MaterialValueKind::Float},
        {"gridColor", MaterialValueKind::Color},
        {"gridSize", MaterialValueKind::Float},
        {"gridWidth", MaterialValueKind::Float},
    }};
    return c_params;
}

bool isOverridden(const MaterialFile& file, MaterialParam param)
{
    return (file.overridden & (std::uint64_t{1} << static_cast<std::uint32_t>(param))) != 0;
}

void setOverridden(MaterialFile& file, MaterialParam param, bool override)
{
    const std::uint64_t bit = std::uint64_t{1} << static_cast<std::uint32_t>(param);
    file.overridden = override ? (file.overridden | bit) : (file.overridden & ~bit);
}

MaterialFile newMaterial()
{
    MaterialFile file;
    static_assert(static_cast<std::size_t>(MaterialParam::Count) < 64, "MaterialFile::overridden has a bit for each");
    file.overridden = (std::uint64_t{1} << static_cast<std::uint32_t>(MaterialParam::Count)) - 1U;
    return file;
}

MaterialFile newMaterialInstance(AssetId parent)
{
    return MaterialFile{.parent = parent, .values = {}, .overridden = 0};
}

Result<MaterialFile> parseMaterial(std::string_view text, std::string_view path)
{
    toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return materialError(path, {}, parsed.error().description());
    }
    const toml::table& table = parsed.table();
    if (table["format"].value_or(std::string_view{}) != c_format)
    {
        return materialError(path, "format", std::format("not a material file (expected \"{}\")", c_format));
    }
    const std::optional<std::int64_t> version = table["version"].value_exact<std::int64_t>();
    if (!version || *version < 1 || *version > c_version)
    {
        return materialError(
            path, "version",
            std::format("version {} can't be read by this build (it reads up to {})", version.value_or(0), c_version));
    }

    MaterialFile file;
    for (const auto& [key, node] : table)
    {
        const std::string_view name = key.str();
        if (name == "format" || name == "version")
        {
            continue;
        }
        if (name == "parent")
        {
            const std::optional<std::string> parentText = node.value_exact<std::string>();
            const Result<Uuid> uuid = parentText ? Uuid::parse(*parentText)
                                                 : Result<Uuid>{fail(ErrorCode::ParseError, "expected an asset ID")};
            const Result<AssetId> parent =
                uuid ? AssetId::fromUuid(*uuid) : Result<AssetId>{Unexpected<Error>{uuid.error()}};
            if (!parent)
            {
                return materialError(path, "parent", parent.error().message);
            }
            file.parent = *parent;
            continue;
        }
        if (name != "values")
        {
            return materialError(path, name, "unknown key");
        }
        const toml::table* values = node.as_table();
        if (values == nullptr)
        {
            return materialError(path, "values", "expected a table");
        }
        for (const auto& [valueKey, valueNode] : *values)
        {
            const auto& params = materialParams();
            const auto found = std::ranges::find(params, valueKey.str(), &MaterialParamInfo::name);
            if (found == params.end())
            {
                return materialError(path, valueKey.str(), "unknown value");
            }
            const auto param = static_cast<MaterialParam>(found - params.begin());
            if (Result<void> read = readValue(valueNode, param, file.values, path); !read)
            {
                return Unexpected<Error>{read.error()};
            }
            setOverridden(file, param, true);
        }
    }
    return file;
}

std::string writeMaterial(const MaterialFile& file)
{
    std::string text = file.parent.isValid() ? "# Meow2 material instance: the values it changes from its parent.\n"
                                             : "# Meow2 material.\n";
    text += std::format("format = \"{}\"\nversion = {}\n", c_format, c_version);
    if (file.parent.isValid())
    {
        text += std::format("parent = \"{}\"\n", file.parent.uuid().toString());
    }
    text += "\n[values]\n";
    for (const MaterialParam param : allParams())
    {
        if (isOverridden(file, param))
        {
            text += std::format("{} = {}\n", materialParams()[static_cast<std::size_t>(param)].name,
                                valueText(file.values, param));
        }
    }
    return text;
}

Result<MaterialFile> loadMaterial(const AssetManager& assets, AssetId id)
{
    const std::optional<AssetRecord> record = assets.find(id);
    if (!record)
    {
        return fail(ErrorCode::NotFound, std::format("no material {}", id.uuid().toString()));
    }
    Result<std::string> text = assets.files().readText(record->sourcePath);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    return parseMaterial(*text, record->sourcePath);
}

Result<MaterialParameters> resolveMaterial(AssetId id, const MaterialLoader& load)
{
    // The chain from the material up to its root, each file read once.
    std::vector<MaterialFile> chain;
    std::vector<AssetId> seen;
    for (AssetId next = id; next.isValid();)
    {
        if (std::ranges::find(seen, next) != seen.end())
        {
            return fail(ErrorCode::InvalidArgument, std::format("material {}: its parents loop back to {}",
                                                                id.uuid().toString(), next.uuid().toString()));
        }
        if (chain.size() == c_maxChain)
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("material {}: more than {} parents", id.uuid().toString(), c_maxChain));
        }
        Result<MaterialFile> file = load(next);
        if (!file)
        {
            return Unexpected<Error>{file.error()};
        }
        seen.push_back(next);
        next = file->parent;
        chain.push_back(std::move(*file));
    }
    // Root first, so each instance's overrides win over its parent's.
    MaterialParameters values;
    for (auto file = chain.rbegin(); file != chain.rend(); ++file)
    {
        for (const MaterialParam param : allParams())
        {
            if (isOverridden(*file, param))
            {
                visitValue(file->values, param,
                           [&](const auto& from)
                           {
                               visitValue(values, param,
                                          [&](auto& to)
                                          {
                                              if constexpr (std::is_same_v<std::remove_cvref_t<decltype(to)>,
                                                                           std::remove_cvref_t<decltype(from)>>)
                                              {
                                                  to = from;
                                              }
                                          });
                           });
            }
        }
    }
    return values;
}

MaterialValue materialValue(const MaterialParameters& values, MaterialParam param)
{
    MaterialValue value{0.0F};
    visitValue(values, param, [&](const auto& member) { value = member; });
    return value;
}

Result<void> setMaterialValue(MaterialParameters& values, MaterialParam param, const MaterialValue& value)
{
    Result<void> result =
        fail(ErrorCode::InvalidArgument,
             std::format("{}: a value of the wrong kind", materialParams()[static_cast<std::size_t>(param)].name));
    visitValue(values, param,
               [&](auto& member)
               {
                   using Member = std::remove_cvref_t<decltype(member)>;
                   const Member* given = std::get_if<Member>(&value);
                   if (given == nullptr)
                   {
                       return;
                   }
                   if constexpr (std::is_same_v<Member, float>)
                   {
                       if (const std::string_view problem = rangeProblem(param, *given); !problem.empty())
                       {
                           result = fail(ErrorCode::InvalidArgument,
                                         std::format("{}: {} is out of range: {}",
                                                     materialParams()[static_cast<std::size_t>(param)].name, *given,
                                                     problem));
                           return;
                       }
                   }
                   else if constexpr (std::is_same_v<Member, Math::Color>)
                   {
                       for (const float channel : {given->r, given->g, given->b, given->a})
                       {
                           if (!std::isfinite(channel) || channel < 0.0F)
                           {
                               result = fail(ErrorCode::InvalidArgument,
                                             std::format("{}: colour channels must be numbers of 0 or more",
                                                         materialParams()[static_cast<std::size_t>(param)].name));
                               return;
                           }
                       }
                   }
                   member = *given;
                   result = {};
               });
    return result;
}

std::string_view materialAlphaName(MaterialAlpha alpha)
{
    return c_alphaNames[static_cast<std::size_t>(alpha)];
}

std::optional<MaterialAlpha> parseMaterialAlpha(std::string_view name)
{
    const auto found = std::ranges::find(c_alphaNames, name);
    return found != c_alphaNames.end() ? std::optional{static_cast<MaterialAlpha>(found - c_alphaNames.begin())}
                                       : std::nullopt;
}

std::optional<MaterialParam> findMaterialParam(std::string_view name)
{
    const auto& params = materialParams();
    const auto found = std::ranges::find(params, name, &MaterialParamInfo::name);
    return found != params.end() ? std::optional{static_cast<MaterialParam>(found - params.begin())} : std::nullopt;
}
} // namespace Meow2::Assets
