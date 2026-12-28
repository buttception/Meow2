/// @file
/// @brief ComponentRegistry and the field conversions (ComponentRegistry.h).

#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Light.h>
#include <Meow2/Scene/PrefabLink.h>
#include <Meow2/Scene/Star.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <charconv>
#include <cmath>

namespace Meow2::Scene
{
/// @brief SceneMode's names in files and the Scene settings dock (only the Environment setting uses it).
template <>
struct EnumNames<SceneMode>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 2> c_names{"3d", "2d"};
};

/// @brief BounceQuality's names in files and the Scene settings dock.
template <>
struct EnumNames<BounceQuality>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 3> c_names{"low", "medium", "high"};
};

/// @brief BounceTracing's names in files and the Scene settings dock.
template <>
struct EnumNames<BounceTracing>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 2> c_names{"auto", "software"};
};

/// @brief SkyKind's names in files and the Scene settings dock.
template <>
struct EnumNames<SkyKind>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 2> c_names{"planet", "space"};
};

namespace Detail
{
double floatToDouble(float value)
{
    // A float's shortest decimal form (0.1 for 0.1F) read back as a double: files show "0.1" rather than
    // 0.10000000149011612, and converting the double back to float gives the same float bit for bit.
    if (!std::isfinite(value))
    {
        return static_cast<double>(value);
    }
    std::array<char, 32> text{};
    const std::to_chars_result written = std::to_chars(text.data(), text.data() + text.size(), value);
    double result = 0.0;
    std::from_chars(text.data(), written.ptr, result);
    return result;
}

Result<double> toNumber(const FieldValue& value)
{
    if (const double* number = std::get_if<double>(&value))
    {
        return *number;
    }
    if (const std::int64_t* integer = std::get_if<std::int64_t>(&value))
    {
        return static_cast<double>(*integer); // "1" for a float field is fine
    }
    return fail(ErrorCode::InvalidArgument, "expected a number");
}

Result<std::int64_t> toInteger(const FieldValue& value)
{
    if (const std::int64_t* integer = std::get_if<std::int64_t>(&value))
    {
        return *integer;
    }
    return fail(ErrorCode::InvalidArgument, "expected a whole number");
}

Result<std::span<const double>> toNumbers(const FieldValue& value, std::size_t count)
{
    const std::vector<double>* numbers = std::get_if<std::vector<double>>(&value);
    if (numbers == nullptr || numbers->size() != count)
    {
        return fail(ErrorCode::InvalidArgument, std::format("expected {} numbers", count));
    }
    return std::span<const double>{*numbers};
}

Result<const std::string*> toText(const FieldValue& value)
{
    if (const std::string* text = std::get_if<std::string>(&value))
    {
        return text;
    }
    return fail(ErrorCode::InvalidArgument, "expected text");
}

Result<std::size_t> enumIndex(const FieldValue& value, std::span<const std::string_view> names)
{
    Result<const std::string*> text = toText(value);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    const auto found = std::ranges::find(names, std::string_view{**text});
    if (found == names.end())
    {
        return fail(ErrorCode::InvalidArgument, std::format("'{}' isn't one of its values", **text));
    }
    return static_cast<std::size_t>(found - names.begin());
}

FieldValue entityRef(entt::entity entity, const Scene& scene)
{
    // A reference to nothing, or to an entity that isn't saved (transient), is stored as "": it can't be found again.
    if (entity == entt::null || !scene.contains(entity))
    {
        return std::string{};
    }
    const EntityId id = scene.idOf(entity);
    return id.isValid() ? id.uuid().toString() : std::string{};
}

Result<entt::entity> resolveEntity(const FieldValue& value, const Scene& scene)
{
    Result<const std::string*> text = toText(value);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    if ((*text)->empty())
    {
        return entt::entity{entt::null};
    }
    Result<Uuid> uuid = Uuid::parse(**text);
    if (!uuid)
    {
        return Unexpected<Error>{uuid.error()};
    }
    Result<EntityId> id = EntityId::fromUuid(*uuid);
    if (!id)
    {
        return Unexpected<Error>{id.error()};
    }
    const std::optional<entt::entity> entity = scene.find(*id);
    if (!entity)
    {
        return fail(ErrorCode::NotFound, std::format("no entity {} in the scene", **text));
    }
    return *entity;
}

FieldValue assetRef(AssetId id)
{
    return id.isValid() ? id.uuid().toString() : std::string{};
}

FieldValue assetListRef(const std::vector<AssetId>& ids)
{
    std::vector<std::string> texts;
    texts.reserve(ids.size());
    for (const AssetId id : ids)
    {
        texts.push_back(std::get<std::string>(assetRef(id)));
    }
    return texts;
}

Result<std::vector<AssetId>> resolveAssetList(const FieldValue& value)
{
    // An empty TOML array has no element to say what it holds, so it's read as an empty list of numbers.
    if (const auto* numbers = std::get_if<std::vector<double>>(&value); numbers != nullptr && numbers->empty())
    {
        return std::vector<AssetId>{};
    }
    const auto* texts = std::get_if<std::vector<std::string>>(&value);
    if (texts == nullptr)
    {
        return fail(ErrorCode::InvalidArgument, "expected a list of asset IDs");
    }
    std::vector<AssetId> ids;
    ids.reserve(texts->size());
    for (const std::string& text : *texts)
    {
        Result<AssetId> id = resolveAsset(FieldValue{text});
        if (!id)
        {
            return fail(ErrorCode::InvalidArgument, std::format("entry {}: {}", ids.size(), id.error().message));
        }
        ids.push_back(*id);
    }
    return ids;
}

Result<AssetId> resolveAsset(const FieldValue& value)
{
    Result<const std::string*> text = toText(value);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    if ((*text)->empty())
    {
        return AssetId{};
    }
    Result<Uuid> uuid = Uuid::parse(**text);
    if (!uuid)
    {
        return Unexpected<Error>{uuid.error()};
    }
    return AssetId::fromUuid(*uuid);
}
} // namespace Detail

FieldTable toFieldTable(const ComponentDesc& desc, const void* component, const Scene& scene)
{
    FieldTable table;
    for (const FieldDesc& field : desc.fields)
    {
        table.emplace(field.name, field.get(component, scene));
    }
    return table;
}

Result<void> fromFieldTable(const ComponentDesc& desc, void* component, const FieldTable& table, const Scene& scene,
                            std::vector<std::string>& warnings)
{
    for (const auto& [key, value] : table)
    {
        const auto field =
            std::ranges::find_if(desc.fields, [&key](const FieldDesc& candidate) { return candidate.name == key; });
        if (field == desc.fields.end())
        {
            warnings.push_back(std::format("{} has no field '{}'; it's dropped", desc.name, key));
            continue;
        }
        if (Result<void> set = field->set(component, value, scene); !set)
        {
            return fail(set.error().code, std::format("{}.{}: {}", desc.name, key, set.error().message));
        }
    }
    return {};
}

Result<void> migrate(const ComponentDesc& desc, FieldTable& table, std::uint32_t from, std::uint32_t to)
{
    const auto step = [&desc](std::uint32_t version) -> const Migration*
    {
        const auto found = std::ranges::find_if(desc.migrations, [version](const Migration& migration)
                                                { return migration.from == version; });
        return found != desc.migrations.end() ? &*found : nullptr;
    };
    for (std::uint32_t version = from; version < to; ++version)
    {
        const Migration* migration = step(version);
        if (migration == nullptr || !migration->up)
        {
            return fail(ErrorCode::Unsupported,
                        std::format("{} can't be upgraded from version {} to {}", desc.name, version, version + 1));
        }
        migration->up(table);
    }
    for (std::uint32_t version = from; version > to; --version)
    {
        const Migration* migration = step(version - 1);
        if (migration == nullptr || !migration->down)
        {
            return fail(ErrorCode::Unsupported,
                        std::format("{} can't be downgraded from version {} to {}", desc.name, version, version - 1));
        }
        migration->down(table);
    }
    return {};
}

void ComponentRegistry::add(ComponentDesc desc)
{
    MEOW2_ASSERT(find(desc.name) == nullptr, "a component with this name is registered already");
    for ([[maybe_unused]] const std::string& alias : desc.aliases)
    {
        MEOW2_ASSERT(find(alias) == nullptr, "a component alias is taken already");
    }
    m_components.push_back(std::move(desc));
}

const ComponentDesc* ComponentRegistry::find(std::string_view name) const
{
    for (const ComponentDesc& desc : m_components)
    {
        if (desc.name == name || std::ranges::find(desc.aliases, name) != desc.aliases.end())
        {
            return &desc;
        }
    }
    return nullptr;
}

void ComponentRegistry::registerAll(Scene& scene) const
{
    for (const ComponentDesc& desc : m_components)
    {
        desc.registerStorage(scene);
    }
    scene.registerComponent<UnknownComponents>();
    scene.registerComponent<PrefabLink>();
    scene.registerComponent<MissingPrefab>();
}

void registerSceneComponents(ComponentRegistry& registry)
{
    registry.add(component<LocalTransform>(
        "LocalTransform", 1,
        {field<LocalTransform>("position", [](LocalTransform& c) -> auto& { return c.value.position; }),
         field<LocalTransform>("rotation", [](LocalTransform& c) -> auto& { return c.value.rotation; }),
         field<LocalTransform>("scale", [](LocalTransform& c) -> auto& { return c.value.scale; }),
         field<LocalTransform>("mobility", [](LocalTransform& c) -> auto& { return c.mobility; })}));
    registry.add(
        component<Parent>("Parent", 1, {field<Parent>("entity", [](Parent& c) -> auto& { return c.entity; })}));
    registry.add(component<Camera>(
        "Camera", 1,
        {field<Camera>("projection", [](Camera& c) -> auto& { return c.lens.type; }),
         field<Camera>("verticalFov", [](Camera& c) -> auto& { return c.lens.verticalFov; }),
         field<Camera>("orthographicHeight", [](Camera& c) -> auto& { return c.lens.orthographicHeight; }),
         field<Camera>("nearZ", [](Camera& c) -> auto& { return c.lens.nearZ; }),
         field<Camera>("farZ", [](Camera& c) -> auto& { return c.lens.farZ; }),
         field<Camera>("main", [](Camera& c) -> auto& { return c.main; })}));
    ComponentDesc lightDesc =
        component<Light>("Light", 4,
                         {field<Light>("type", [](Light& c) -> auto& { return c.type; }),
                          field<Light>("color", [](Light& c) -> auto& { return c.color; }),
                          field<Light>("intensity", [](Light& c) -> auto& { return c.intensity; }),
                          field<Light>("range", [](Light& c) -> auto& { return c.range; }),
                          field<Light>("innerAngle", [](Light& c) -> auto& { return c.innerAngle; }),
                          field<Light>("outerAngle", [](Light& c) -> auto& { return c.outerAngle; }),
                          field<Light>("enabled", [](Light& c) -> auto& { return c.enabled; }),
                          field<Light>("castShadows", [](Light& c) -> auto& { return c.castShadows; }),
                          field<Light>("size", [](Light& c) -> auto& { return c.size; }),
                          field<Light>("limitLayers", [](Light& c) -> auto& { return c.limitLayers; }),
                          field<Light>("firstLayer", [](Light& c) -> auto& { return c.firstLayer; }),
                          field<Light>("lastLayer", [](Light& c) -> auto& { return c.lastLayer; }),
                          field<Light>("fogStrength", [](Light& c) -> auto& { return c.fogStrength; })});
    // Version 2 added shadows, off in older files so they look as they did; an older build drops them.
    lightDesc.migrations.push_back({.from = 1,
                                    .up =
                                        [](FieldTable& table)
                                    {
                                        table.emplace("castShadows", false);
                                        table.emplace("size", static_cast<double>(Light{}.size));
                                    },
                                    .down =
                                        [](FieldTable& table)
                                    {
                                        table.erase("castShadows");
                                        table.erase("size");
                                    }});
    // Version 3 added 2D lighting: global lights and sorting layers. An older build sees a global light as a point
    // light that's off, since it would otherwise light 3D things around it.
    lightDesc.migrations.push_back({.from = 2,
                                    .up =
                                        [](FieldTable& table)
                                    {
                                        table.emplace("limitLayers", false);
                                        table.emplace("firstLayer", std::int64_t{0});
                                        table.emplace("lastLayer", std::int64_t{0});
                                    },
                                    .down =
                                        [](FieldTable& table)
                                    {
                                        table.erase("limitLayers");
                                        table.erase("firstLayer");
                                        table.erase("lastLayer");
                                        const auto type = table.find("type");
                                        if (type != table.end() && type->second == FieldValue{std::string{"global"}})
                                        {
                                            type->second = std::string{"point"};
                                            table.insert_or_assign("enabled", false);
                                        }
                                    }});
    // Version 4 added fog, in which every light shows; an older build drops it.
    lightDesc.migrations.push_back(
        {.from = 3,
         .up = [](FieldTable& table) { table.emplace("fogStrength", Detail::floatToDouble(Light{}.fogStrength)); },
         .down =
             [](FieldTable& table)
         {
             table.erase("fogStrength");
         }});
    registry.add(std::move(lightDesc));
    registry.add(component<Star>("Star", 1,
                                 {field<Star>("color", [](Star& c) -> auto& { return c.color; }),
                                  field<Star>("radius", [](Star& c) -> auto& { return c.radius; }),
                                  field<Star>("intensity", [](Star& c) -> auto& { return c.intensity; }),
                                  field<Star>("falloffDistance", [](Star& c) -> auto& { return c.falloffDistance; }),
                                  field<Star>("glow", [](Star& c) -> auto& { return c.glow; }),
                                  field<Star>("activity", [](Star& c) -> auto& { return c.activity; }),
                                  field<Star>("enabled", [](Star& c) -> auto& { return c.enabled; })}));
    // A scene setting (in the registry's context, Environment.h), described here like a component so files, the
    // Scene settings dock and agents read and write its fields the same way.
    ComponentDesc environmentDesc = component<Environment>(
        "Environment", 13,
        {field<Environment>("sunElevation", [](Environment& c) -> auto& { return c.sunElevation; }),
         field<Environment>("sunAzimuth", [](Environment& c) -> auto& { return c.sunAzimuth; }),
         field<Environment>("sunColor", [](Environment& c) -> auto& { return c.sunColor; }),
         field<Environment>("sunIntensity", [](Environment& c) -> auto& { return c.sunIntensity; }),
         field<Environment>("exposure", [](Environment& c) -> auto& { return c.exposure; }),
         field<Environment>("mode", [](Environment& c) -> auto& { return c.mode; }),
         field<Environment>("background", [](Environment& c) -> auto& { return c.background; }),
         field<Environment>("autoExposure", [](Environment& c) -> auto& { return c.autoExposure; }),
         field<Environment>("autoExposureMin", [](Environment& c) -> auto& { return c.autoExposureMin; }),
         field<Environment>("autoExposureMax", [](Environment& c) -> auto& { return c.autoExposureMax; }),
         field<Environment>("autoExposureToLight", [](Environment& c) -> auto& { return c.autoExposureToLight; }),
         field<Environment>("autoExposureToDark", [](Environment& c) -> auto& { return c.autoExposureToDark; }),
         field<Environment>("sunSize", [](Environment& c) -> auto& { return c.sunSize; }),
         field<Environment>("sunGlow", [](Environment& c) -> auto& { return c.sunGlow; }),
         field<Environment>("rayTracedShadows", [](Environment& c) -> auto& { return c.rayTracedShadows; }),
         field<Environment>("ambient", [](Environment& c) -> auto& { return c.ambient; }),
         field<Environment>("bloom", [](Environment& c) -> auto& { return c.bloom; }),
         field<Environment>("bloomIntensity", [](Environment& c) -> auto& { return c.bloomIntensity; }),
         field<Environment>("bloomThreshold", [](Environment& c) -> auto& { return c.bloomThreshold; }),
         field<Environment>("bloomSpread", [](Environment& c) -> auto& { return c.bloomSpread; }),
         field<Environment>("bouncedLight", [](Environment& c) -> auto& { return c.bouncedLight; }),
         field<Environment>("bounceIntensity", [](Environment& c) -> auto& { return c.bounceIntensity; }),
         field<Environment>("bounceQuality", [](Environment& c) -> auto& { return c.bounceQuality; }),
         field<Environment>("bounceTracing", [](Environment& c) -> auto& { return c.bounceTracing; }),
         field<Environment>("ambientOcclusion", [](Environment& c) -> auto& { return c.ambientOcclusion; }),
         field<Environment>("occlusionRadius", [](Environment& c) -> auto& { return c.occlusionRadius; }),
         field<Environment>("occlusionStrength", [](Environment& c) -> auto& { return c.occlusionStrength; }),
         field<Environment>("screenReflections", [](Environment& c) -> auto& { return c.screenReflections; }),
         field<Environment>("reflectionRoughness", [](Environment& c) -> auto& { return c.reflectionRoughness; }),
         field<Environment>("fog", [](Environment& c) -> auto& { return c.fog; }),
         field<Environment>("fogColor", [](Environment& c) -> auto& { return c.fogColor; }),
         field<Environment>("fogGlow", [](Environment& c) -> auto& { return c.fogGlow; }),
         field<Environment>("fogDensity", [](Environment& c) -> auto& { return c.fogDensity; }),
         field<Environment>("fogHeight", [](Environment& c) -> auto& { return c.fogHeight; }),
         field<Environment>("fogFalloff", [](Environment& c) -> auto& { return c.fogFalloff; }),
         field<Environment>("fogAnisotropy", [](Environment& c) -> auto& { return c.fogAnisotropy; }),
         field<Environment>("fogSky", [](Environment& c) -> auto& { return c.fogSky; }),
         field<Environment>("lightShafts", [](Environment& c) -> auto& { return c.lightShafts; }),
         field<Environment>("fogDistance", [](Environment& c) -> auto& { return c.fogDistance; }),
         field<Environment>("contrast", [](Environment& c) -> auto& { return c.contrast; }),
         field<Environment>("saturation", [](Environment& c) -> auto& { return c.saturation; }),
         field<Environment>("temperature", [](Environment& c) -> auto& { return c.temperature; }),
         field<Environment>("tint", [](Environment& c) -> auto& { return c.tint; }),
         field<Environment>("shadowTint", [](Environment& c) -> auto& { return c.shadowTint; }),
         field<Environment>("midtoneTint", [](Environment& c) -> auto& { return c.midtoneTint; }),
         field<Environment>("highlightTint", [](Environment& c) -> auto& { return c.highlightTint; }),
         field<Environment>("vignette", [](Environment& c) -> auto& { return c.vignette; }),
         field<Environment>("filmGrain", [](Environment& c) -> auto& { return c.filmGrain; }),
         field<Environment>("colorFringing", [](Environment& c) -> auto& { return c.colorFringing; }),
         field<Environment>("depthOfField", [](Environment& c) -> auto& { return c.depthOfField; }),
         field<Environment>("focusDistance", [](Environment& c) -> auto& { return c.focusDistance; }),
         field<Environment>("focusRange", [](Environment& c) -> auto& { return c.focusRange; }),
         field<Environment>("focusBlur", [](Environment& c) -> auto& { return c.focusBlur; }),
         field<Environment>("motionBlur", [](Environment& c) -> auto& { return c.motionBlur; }),
         field<Environment>("motionBlurAmount", [](Environment& c) -> auto& { return c.motionBlurAmount; }),
         field<Environment>("sky", [](Environment& c) -> auto& { return c.sky; }),
         field<Environment>("stars", [](Environment& c) -> auto& { return c.stars; }),
         field<Environment>("starDensity", [](Environment& c) -> auto& { return c.starDensity; }),
         field<Environment>("starTwinkle", [](Environment& c) -> auto& { return c.starTwinkle; }),
         field<Environment>("starTurn", [](Environment& c) -> auto& { return c.starTurn; }),
         field<Environment>("starTurnSpeed", [](Environment& c) -> auto& { return c.starTurnSpeed; }),
         field<Environment>("milkyWay", [](Environment& c) -> auto& { return c.milkyWay; }),
         field<Environment>("nebula", [](Environment& c) -> auto& { return c.nebula; }),
         field<Environment>("nebulaColor", [](Environment& c) -> auto& { return c.nebulaColor; }),
         field<Environment>("nebulaColor2", [](Environment& c) -> auto& { return c.nebulaColor2; }),
         field<Environment>("nebulaColor3", [](Environment& c) -> auto& { return c.nebulaColor3; }),
         field<Environment>("starColor", [](Environment& c) -> auto& { return c.starColor; }),
         field<Environment>("starColor2", [](Environment& c) -> auto& { return c.starColor2; }),
         field<Environment>("starColor3", [](Environment& c) -> auto& { return c.starColor3; }),
         field<Environment>("skySeed", [](Environment& c) -> auto& { return c.skySeed; }),
         field<Environment>("moon", [](Environment& c) -> auto& { return c.moon; }),
         field<Environment>("moonElevation", [](Environment& c) -> auto& { return c.moonElevation; }),
         field<Environment>("moonAzimuth", [](Environment& c) -> auto& { return c.moonAzimuth; }),
         field<Environment>("moonPhase", [](Environment& c) -> auto& { return c.moonPhase; }),
         field<Environment>("moonSize", [](Environment& c) -> auto& { return c.moonSize; }),
         field<Environment>("moonColor", [](Environment& c) -> auto& { return c.moonColor; }),
         field<Environment>("moonByDay", [](Environment& c) -> auto& { return c.moonByDay; })});
    // Version 2 added 2D scenes (`mode`, `background`): an older file is a 3D scene; an older build drops them, and
    // sees a 2D scene as a 3D one.
    environmentDesc.migrations.push_back({.from = 1,
                                          .up =
                                              [](FieldTable& table)
                                          {
                                              table.emplace("mode", std::string{"3d"});
                                              table.emplace("background", std::vector<double>{0.19, 0.3, 0.47, 1.0});
                                          },
                                          .down =
                                              [](FieldTable& table)
                                          {
                                              table.erase("mode");
                                              table.erase("background");
                                          }});
    // Version 3 added automatic exposure, off in older files so they look as they did; an older build drops it.
    environmentDesc.migrations.push_back(
        {.from = 2,
         .up =
             [](FieldTable& table)
         {
             const Environment defaults{};
             table.emplace("autoExposure", false);
             table.emplace("autoExposureMin", static_cast<double>(defaults.autoExposureMin));
             table.emplace("autoExposureMax", static_cast<double>(defaults.autoExposureMax));
             table.emplace("autoExposureToLight", static_cast<double>(defaults.autoExposureToLight));
             table.emplace("autoExposureToDark", static_cast<double>(defaults.autoExposureToDark));
         },
         .down =
             [](FieldTable& table)
         {
             for (const char* name :
                  {"autoExposure", "autoExposureMin", "autoExposureMax", "autoExposureToLight", "autoExposureToDark"})
             {
                 table.erase(name);
             }
         }});
    // Version 4 gave the sun a size, 0 in older files so their shadows keep their edges; an older build drops it.
    environmentDesc.migrations.push_back({.from = 3,
                                          .up = [](FieldTable& table) { table.emplace("sunSize", 0.0); },
                                          .down =
                                              [](FieldTable& table)
                                          {
                                              table.erase("sunSize");
                                          }});
    // Version 5 added ray-traced shadows, off in older files so they look as they did; an older build drops them.
    environmentDesc.migrations.push_back({.from = 4,
                                          .up = [](FieldTable& table) { table.emplace("rayTracedShadows", false); },
                                          .down =
                                              [](FieldTable& table)
                                          {
                                              table.erase("rayTracedShadows");
                                          }});
    // Version 6 added 2D ambient light (white: lit sprites look as unlit ones) and bloom, off in older files.
    environmentDesc.migrations.push_back(
        {.from = 5,
         .up =
             [](FieldTable& table)
         {
             const Environment defaults{};
             table.emplace("ambient", std::vector<double>{1.0, 1.0, 1.0, 1.0});
             table.emplace("bloom", false);
             table.emplace("bloomIntensity", Detail::floatToDouble(defaults.bloomIntensity));
             table.emplace("bloomThreshold", Detail::floatToDouble(defaults.bloomThreshold));
             table.emplace("bloomSpread", Detail::floatToDouble(defaults.bloomSpread));
         },
         .down =
             [](FieldTable& table)
         {
             for (const char* name : {"ambient", "bloom", "bloomIntensity", "bloomThreshold", "bloomSpread"})
             {
                 table.erase(name);
             }
         }});
    // Version 7 added 2D bounced light, off in older files so they look as they did; an older build drops it.
    environmentDesc.migrations.push_back({.from = 6,
                                          .up =
                                              [](FieldTable& table)
                                          {
                                              table.emplace("bouncedLight", false);
                                              table.emplace("bounceIntensity",
                                                            Detail::floatToDouble(Environment{}.bounceIntensity));
                                          },
                                          .down =
                                              [](FieldTable& table)
                                          {
                                              table.erase("bouncedLight");
                                              table.erase("bounceIntensity");
                                          }});
    // Version 8 added the quality and tracing of 3D bounced light: older files get the defaults; an older build drops
    // them.
    environmentDesc.migrations.push_back({.from = 7,
                                          .up =
                                              [](FieldTable& table)
                                          {
                                              table.emplace("bounceQuality", std::string{"medium"});
                                              table.emplace("bounceTracing", std::string{"auto"});
                                          },
                                          .down =
                                              [](FieldTable& table)
                                          {
                                              table.erase("bounceQuality");
                                              table.erase("bounceTracing");
                                          }});
    // Version 9 added ambient occlusion and reflections of the picture, off in older files so they look as they did; an
    // older build drops them.
    environmentDesc.migrations.push_back(
        {.from = 8,
         .up =
             [](FieldTable& table)
         {
             const Environment defaults{};
             table.emplace("ambientOcclusion", false);
             table.emplace("occlusionRadius", Detail::floatToDouble(defaults.occlusionRadius));
             table.emplace("occlusionStrength", Detail::floatToDouble(defaults.occlusionStrength));
             table.emplace("screenReflections", false);
             table.emplace("reflectionRoughness", Detail::floatToDouble(defaults.reflectionRoughness));
         },
         .down =
             [](FieldTable& table)
         {
             for (const char* name : {"ambientOcclusion", "occlusionRadius", "occlusionStrength", "screenReflections",
                                      "reflectionRoughness"})
             {
                 table.erase(name);
             }
         }});
    // Version 10 added fog, off in older files so they look as they did; an older build drops it. Fields a file doesn't
    // have keep their defaults, so only the switch needs saying.
    environmentDesc.migrations.push_back({.from = 9,
                                          .up = [](FieldTable& table) { table.emplace("fog", false); },
                                          .down =
                                              [](FieldTable& table)
                                          {
                                              for (const char* name : {"fog", "fogColor", "fogGlow", "fogDensity",
                                                                       "fogHeight", "fogFalloff", "fogAnisotropy",
                                                                       "fogSky", "lightShafts", "fogDistance"})
                                              {
                                                  table.erase(name);
                                              }
                                          }});
    // Version 11 added colour grading and camera effects, all neutral or off by default; an older build drops them.
    environmentDesc.migrations.push_back(
        {.from = 10,
         .up = [](FieldTable&) {},
         .down =
             [](FieldTable& table)
         {
             for (const char* name : {"contrast", "saturation", "temperature", "tint", "shadowTint", "midtoneTint",
                                      "highlightTint", "vignette", "filmGrain", "colorFringing", "depthOfField",
                                      "focusDistance", "focusRange", "focusBlur", "motionBlur", "motionBlurAmount"})
             {
                 table.erase(name);
             }
         }});
    // Version 12 added the night sky and space, off by default, so older scenes keep their sky; an older build drops
    // them.
    environmentDesc.migrations.push_back(
        {.from = 11,
         .up = [](FieldTable&) {},
         .down =
             [](FieldTable& table)
         {
             for (const char* name :
                  {"sky",        "stars",      "starDensity", "starTwinkle",  "starTurn",      "starTurnSpeed",
                   "milkyWay",   "nebula",     "nebulaColor", "nebulaColor2", "nebulaColor3",  "starColor",
                   "starColor2", "starColor3", "skySeed",     "moon",         "moonElevation", "moonAzimuth",
                   "moonPhase",  "moonSize",   "moonColor",   "moonByDay"})
             {
                 table.erase(name);
             }
         }});
    // Version 13 added the glow of the sun in space; before it was always 1, the default.
    environmentDesc.migrations.push_back({.from = 12,
                                          .up = [](FieldTable&) {},
                                          .down =
                                              [](FieldTable& table)
                                          {
                                              table.erase("sunGlow");
                                          }});
    environmentDesc.setting = true;
    environmentDesc.settingOf = [](Scene& scene) -> void*
    {
        return &scene.registry().ctx().emplace<Environment>();
    };
    environmentDesc.findSetting = [](const Scene& scene) -> const void*
    {
        return scene.registry().ctx().find<Environment>();
    };
    environmentDesc.settingDefault = []() -> const void*
    {
        static const Environment c_default{};
        return &c_default;
    };
    registry.add(std::move(environmentDesc));
}
} // namespace Meow2::Scene
