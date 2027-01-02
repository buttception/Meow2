/// @file
/// @brief The script API's table and functions (ScriptApi.h).

#include <Meow2/Ai/AiScene.h>
#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Audio/AudioComponents.h>
#include <Meow2/Audio/AudioScene.h>
#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/KeptSounds.h>
#include <Meow2/Core/Text/Regex.h>
#include <Meow2/Core/Time/TimeScale.h>
#include <Meow2/Effects/ComputeScene.h>
#include <Meow2/Effects/EffectScene.h>
#include <Meow2/Effects/NebulaScene.h>
#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/GameUi/UiWidgets.h>
#include <Meow2/Math/Camera.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Math/Transform.h>
#include <Meow2/Navigation/FlightScene.h>
#include <Meow2/Navigation/NavigationScene.h>
#include <Meow2/Physics/CollisionLayers.h>
#include <Meow2/Physics/PhysicsScene.h>
#include <Meow2/Physics/PhysicsWorld.h>
#include <Meow2/Physics2D/PhysicsScene2D.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>
#include <Meow2/Platform/Input/InputActions.h>
#include <Meow2/Platform/Input/InputSystem.h>
#include <Meow2/Scene/Camera.h>
#include <Meow2/Scene/CameraShake.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/TransformHierarchy.h>
#include <Meow2/Scripting/SaveFiles.h>
#include <Meow2/Scripting/ScriptApi.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <optional>
#include <utility>

namespace Meow2::Scripting
{
namespace
{
using Arguments = std::span<const ScriptValue>;

/// @brief A value as a parameter of a kind wants it, converting whole numbers and empty lists; nothing if it can't.
std::optional<ScriptValue> asKind(const ScriptValue& value, ValueKind kind)
{
    switch (kind)
    {
        case ValueKind::Any:
            return value;
        case ValueKind::Int:
            if (const auto* number = std::get_if<double>(&value))
            {
                // Only numbers without a fraction that fit: 2.0 is 2, 2.5 isn't a whole number.
                if (std::trunc(*number) == *number && *number >= -9.0e18 && *number <= 9.0e18)
                {
                    return static_cast<std::int64_t>(*number);
                }
                return std::nullopt;
            }
            break;
        case ValueKind::Number:
            if (const auto* whole = std::get_if<std::int64_t>(&value))
            {
                return static_cast<double>(*whole);
            }
            break;
        case ValueKind::Numbers:
            // An empty list is both; languages without typed lists (Lua) can't tell them apart.
            if (const auto* texts = std::get_if<std::vector<std::string>>(&value); texts != nullptr && texts->empty())
            {
                return std::vector<double>{};
            }
            break;
        case ValueKind::Strings:
            if (const auto* numbers = std::get_if<std::vector<double>>(&value); numbers != nullptr && numbers->empty())
            {
                return std::vector<std::string>{};
            }
            break;
        case ValueKind::Entities:
            // An empty table is an empty list of entities too.
            if (const auto* numbers = std::get_if<std::vector<double>>(&value); numbers != nullptr && numbers->empty())
            {
                return std::vector<ScriptEntity>{};
            }
            break;
        case ValueKind::Record:
            // And an empty record (options left empty: `{}` in Lua).
            if (const auto* numbers = std::get_if<std::vector<double>>(&value); numbers != nullptr && numbers->empty())
            {
                return ScriptRecord{};
            }
            break;
        case ValueKind::Records:
            if (const auto* numbers = std::get_if<std::vector<double>>(&value); numbers != nullptr && numbers->empty())
            {
                return std::vector<ScriptRecord>{};
            }
            break;
        case ValueKind::Nil:
        case ValueKind::Bool:
        case ValueKind::String:
        case ValueKind::Entity:
            break;
    }
    if (kindOf(value) == kind)
    {
        return value;
    }
    return std::nullopt;
}

// ---- Shared checks ----------------------------------------------------------------------------------------------

/// @brief The entity an argument names, if it still exists.
Result<entt::entity> liveEntity(const ApiContext& context, const ScriptValue& value)
{
    const entt::entity entity = std::get<ScriptEntity>(value).entity;
    if (entity == entt::null || !context.scene.contains(entity))
    {
        return fail(ErrorCode::NotFound, "the entity doesn't exist (it was destroyed)");
    }
    return entity;
}

/// @brief A component by name (not a scene setting).
Result<const Scene::ComponentDesc*> componentNamed(const ApiContext& context, std::string_view name)
{
    const Scene::ComponentDesc* desc = context.components.find(name);
    if (desc == nullptr || desc->setting)
    {
        return fail(ErrorCode::NotFound, std::format("there's no component '{}'", name));
    }
    return desc;
}

/// @brief A scene setting by name (Environment, MasterBus, …).
Result<const Scene::ComponentDesc*> settingNamed(const ApiContext& context, std::string_view name)
{
    const Scene::ComponentDesc* desc = context.components.find(name);
    if (desc == nullptr || !desc->setting || desc->settingOf == nullptr)
    {
        return fail(ErrorCode::NotFound, std::format("there's no scene setting '{}'", name));
    }
    return desc;
}

/// @brief Refuses Parent in the generic functions: the hierarchy checks cycles in setParent().
Result<void> notParent(const Scene::ComponentDesc& desc)
{
    if (desc.name == "Parent")
    {
        return fail(ErrorCode::InvalidArgument, "change the parent with entity:setParent()");
    }
    return {};
}

/// @brief A field of a component by name.
Result<const Scene::FieldDesc*> fieldNamed(const Scene::ComponentDesc& desc, std::string_view name)
{
    for (const Scene::FieldDesc& field : desc.fields)
    {
        if (field.name == name)
        {
            return &field;
        }
    }
    return fail(ErrorCode::NotFound, std::format("{} has no field '{}'", desc.name, name));
}

/// @brief A saved entity by its ID as text.
std::optional<entt::entity> entityById(const ApiContext& context, std::string_view text)
{
    Result<Uuid> uuid = Uuid::parse(text);
    Result<EntityId> id = uuid ? EntityId::fromUuid(*uuid) : Result<EntityId>{Unexpected<Error>{uuid.error()}};
    return id ? context.scene.find(*id) : std::nullopt;
}

/// @brief The entity's LocalTransform, which it must have.
Result<Scene::LocalTransform*> transformOf(ApiContext& context, entt::entity entity)
{
    auto* transform = context.scene.registry().try_get<Scene::LocalTransform>(entity);
    if (transform == nullptr)
    {
        return fail(ErrorCode::InvalidArgument, "the entity has no LocalTransform");
    }
    return transform;
}

// The functions. Each gets arguments already checked by callApi() against its ApiParams, so std::get never throws.
#define MEOW2_ENTITY_OR_FAIL(name, value)                                                                              \
    Result<entt::entity> name##Found = liveEntity(context, value);                                                     \
    if (!name##Found)                                                                                                  \
    {                                                                                                                  \
        return Unexpected<Error>{name##Found.error()};                                                                 \
    }                                                                                                                  \
    const entt::entity name = *name##Found

// ---- entity ------------------------------------------------------------------------------------------------------

Result<ScriptValue> entityValid(ApiContext& context, Arguments arguments)
{
    return liveEntity(context, arguments[0]).has_value();
}

Result<ScriptValue> entityId(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const EntityId id =
        context.scene.registry().all_of<Scene::IdComponent>(entity) ? context.scene.idOf(entity) : EntityId{};
    return id.isValid() ? id.uuid().toString() : std::string{};
}

Result<ScriptValue> entityName(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const auto* name = context.scene.registry().try_get<Scene::NameComponent>(entity);
    return name != nullptr ? name->name : std::string{};
}

Result<ScriptValue> entitySetName(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    context.scene.registry().emplace_or_replace<Scene::NameComponent>(entity, std::get<std::string>(arguments[1]));
    return ScriptValue{};
}

Result<ScriptValue> entityHas(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    Result<const Scene::ComponentDesc*> desc = componentNamed(context, std::get<std::string>(arguments[1]));
    if (!desc)
    {
        return Unexpected<Error>{desc.error()};
    }
    return (*desc)->has(context.scene.registry(), entity);
}

Result<ScriptValue> entityAdd(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    Result<const Scene::ComponentDesc*> desc = componentNamed(context, std::get<std::string>(arguments[1]));
    if (!desc)
    {
        return Unexpected<Error>{desc.error()};
    }
    if (Result<void> allowed = notParent(**desc); !allowed)
    {
        return Unexpected<Error>{allowed.error()};
    }
    Scene::Scene::Registry& registry = context.scene.registry();
    if (!(*desc)->has(registry, entity))
    {
        static_cast<void>((*desc)->getOrEmplace(registry, entity));
        if ((*desc)->name == "LocalTransform")
        {
            context.transforms.attach(entity); // its world transform, so update() places it
        }
    }
    return ScriptValue{};
}

Result<ScriptValue> entityRemove(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    Result<const Scene::ComponentDesc*> desc = componentNamed(context, std::get<std::string>(arguments[1]));
    if (!desc)
    {
        return Unexpected<Error>{desc.error()};
    }
    if (Result<void> allowed = notParent(**desc); !allowed)
    {
        return Unexpected<Error>{allowed.error()};
    }
    (*desc)->remove(context.scene.registry(), entity);
    return ScriptValue{};
}

Result<ScriptValue> entityGet(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    Result<const Scene::ComponentDesc*> desc = componentNamed(context, std::get<std::string>(arguments[1]));
    if (!desc)
    {
        return Unexpected<Error>{desc.error()};
    }
    Result<const Scene::FieldDesc*> field = fieldNamed(**desc, std::get<std::string>(arguments[2]));
    if (!field)
    {
        return Unexpected<Error>{field.error()};
    }
    const Scene::Scene::Registry& registry = context.scene.registry();
    if (!(*desc)->has(registry, entity))
    {
        return fail(ErrorCode::NotFound, std::format("the entity has no {}", (*desc)->name));
    }
    const Scene::FieldValue value = (*field)->get((*desc)->get(registry, entity), context.scene);
    if ((*field)->type == Scene::FieldType::Entity)
    {
        // References come back as entities (nil for none), not as the IDs files store.
        const std::optional<entt::entity> target = entityById(context, std::get<std::string>(value));
        return target ? ScriptValue{ScriptEntity{*target}} : ScriptValue{};
    }
    return std::visit([](const auto& held) -> ScriptValue { return held; }, value);
}

Result<ScriptValue> entitySet(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    Result<const Scene::ComponentDesc*> desc = componentNamed(context, std::get<std::string>(arguments[1]));
    if (!desc)
    {
        return Unexpected<Error>{desc.error()};
    }
    if (Result<void> allowed = notParent(**desc); !allowed)
    {
        return Unexpected<Error>{allowed.error()};
    }
    Result<const Scene::FieldDesc*> field = fieldNamed(**desc, std::get<std::string>(arguments[2]));
    if (!field)
    {
        return Unexpected<Error>{field.error()};
    }
    Scene::Scene::Registry& registry = context.scene.registry();
    if (!(*desc)->has(registry, entity))
    {
        return fail(ErrorCode::NotFound, std::format("the entity has no {} (entity:add() it first)", (*desc)->name));
    }
    const ScriptValue& given = arguments[3];
    Scene::FieldValue value;
    if (const auto* target = std::get_if<ScriptEntity>(&given))
    {
        value = Scene::Detail::entityRef(target->entity, context.scene);
    }
    else if (std::holds_alternative<std::monostate>(given))
    {
        if ((*field)->type != Scene::FieldType::Entity)
        {
            return fail(ErrorCode::InvalidArgument, std::format("{}.{} can't be nil", (*desc)->name, (*field)->name));
        }
        value = std::string{}; // no entity
    }
    else if (const auto* numbers = std::get_if<std::vector<double>>(&given);
             numbers != nullptr && numbers->empty() &&
             ((*field)->type == Scene::FieldType::AssetList || (*field)->type == Scene::FieldType::StringList))
    {
        value = std::vector<std::string>{}; // an empty table: no assets or texts
    }
    else
    {
        value = std::visit(
            [](const auto& held) -> Scene::FieldValue
            {
                using T = std::decay_t<decltype(held)>;
                if constexpr (std::is_same_v<T, std::monostate> || std::is_same_v<T, ScriptEntity> ||
                              std::is_same_v<T, std::vector<ScriptEntity>> || std::is_same_v<T, ScriptRecord> ||
                              std::is_same_v<T, std::vector<ScriptRecord>>)
                {
                    return Scene::FieldValue{}; // handled above, or not a kind fields hold
                }
                else
                {
                    return held;
                }
            },
            given);
    }
    if (Result<void> written = (*field)->set((*desc)->getOrEmplace(registry, entity), value, context.scene); !written)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}.{}: {}", (*desc)->name, (*field)->name, written.error().message));
    }
    if ((*desc)->name == "LocalTransform")
    {
        context.transforms.markDirty(entity);
    }
    return ScriptValue{};
}

/// @brief Where an entity is in the world now, from the local transforms at and above it: its WorldTransform is only
///        brought up to date once the scripts have run, so it wouldn't know what they just moved.
Math::Transform worldOf(const ApiContext& context, entt::entity entity)
{
    const auto& registry = context.scene.registry();
    Math::Transform world{};
    for (entt::entity at = entity; at != entt::null && registry.valid(at);)
    {
        if (const auto* local = registry.try_get<Scene::LocalTransform>(at); local != nullptr)
        {
            world = Math::combine(world, local->value);
        }
        const auto* parent = registry.try_get<Scene::Parent>(at);
        at = parent != nullptr ? parent->entity : entt::null;
    }
    return world;
}

/// @brief How an entity's parent is turned in the world; not at all for a root.
Math::Quat parentRotationOf(const ApiContext& context, entt::entity entity)
{
    const auto* parent = context.scene.registry().try_get<Scene::Parent>(entity);
    return parent != nullptr && parent->entity != entt::null ? worldOf(context, parent->entity).rotation : Math::Quat{};
}

/// @brief After a script moved or turned an entity: its children follow, and so does its dynamic body, which would
///        otherwise put the entity back with the next step.
void moved(ApiContext& context, entt::entity entity)
{
    context.transforms.markDirty(entity);
    const ScriptPhysics& physics = context.physics;
    if (physics.scene == nullptr && physics.scene2D == nullptr)
    {
        return;
    }
    const Math::Transform world = worldOf(context, entity);
    if (physics.scene != nullptr)
    {
        physics.scene->teleport(entity, world.position, world.rotation);
    }
    if (physics.scene2D != nullptr)
    {
        const Math::Vec3 x = Math::rotate(world.rotation, {1.0F, 0.0F, 0.0F});
        physics.scene2D->teleport(entity, {world.position.x, world.position.y}, std::atan2(x.y, x.x));
    }
}

Result<ScriptValue> entityPosition(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    Result<Scene::LocalTransform*> transform = transformOf(context, entity);
    if (!transform)
    {
        return Unexpected<Error>{transform.error()};
    }
    const Math::Vec3& position = (*transform)->value.position;
    return std::vector<double>{Scene::Detail::floatToDouble(position.x), Scene::Detail::floatToDouble(position.y),
                               Scene::Detail::floatToDouble(position.z)};
}

Result<ScriptValue> entitySetPosition(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    Result<Scene::LocalTransform*> transform = transformOf(context, entity);
    if (!transform)
    {
        return Unexpected<Error>{transform.error()};
    }
    (*transform)->value.position = {static_cast<float>(std::get<double>(arguments[1])),
                                    static_cast<float>(std::get<double>(arguments[2])),
                                    static_cast<float>(std::get<double>(arguments[3]))};
    moved(context, entity);
    return ScriptValue{};
}

/// @brief Three number arguments, one after the other (the last may be left out: 0).
Result<Math::Vec3> threeNumbers(Arguments arguments, std::string_view names)
{
    const Math::Vec3 vector{
        static_cast<float>(std::get<double>(arguments[0])), static_cast<float>(std::get<double>(arguments[1])),
        static_cast<float>(std::holds_alternative<double>(arguments[2]) ? std::get<double>(arguments[2]) : 0.0)};
    if (!std::isfinite(vector.x) || !std::isfinite(vector.y) || !std::isfinite(vector.z))
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} must be finite", names));
    }
    return vector;
}

/// @brief Three numbers for a script.
std::vector<double> numbersOf(const Math::Vec3& vector)
{
    return {Scene::Detail::floatToDouble(vector.x), Scene::Detail::floatToDouble(vector.y),
            Scene::Detail::floatToDouble(vector.z)};
}

/// @brief Degrees about X, Y and Z (the Inspector's) as a rotation.
Math::Quat rotationOf(const Math::Vec3& degrees)
{
    return Math::fromEuler({Math::toRadians(degrees.x), Math::toRadians(degrees.y), Math::toRadians(degrees.z)});
}

Result<ScriptValue> entityWorldPosition(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<Scene::LocalTransform*> transform = transformOf(context, entity); !transform)
    {
        return Unexpected<Error>{transform.error()};
    }
    return numbersOf(worldOf(context, entity).position);
}

Result<ScriptValue> entityRotation(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    Result<Scene::LocalTransform*> transform = transformOf(context, entity);
    if (!transform)
    {
        return Unexpected<Error>{transform.error()};
    }
    const Math::Vec3 radians = Math::toEuler((*transform)->value.rotation);
    return numbersOf({Math::toDegrees(radians.x), Math::toDegrees(radians.y), Math::toDegrees(radians.z)});
}

/// @brief setRotation (`added` false) and rotate (true: on top of the turn it has, about its own axes).
Result<ScriptValue> turn(ApiContext& context, Arguments arguments, bool added)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    Result<Scene::LocalTransform*> transform = transformOf(context, entity);
    const Result<Math::Vec3> degrees = threeNumbers(arguments.subspan(1), "x, y and z");
    if (!transform || !degrees)
    {
        return Unexpected<Error>{!transform ? transform.error() : degrees.error()};
    }
    Math::Quat& rotation = (*transform)->value.rotation;
    // The new turn first, then the old one: about the entity's own axes. Normalised, since thousands of small turns
    // would otherwise add up to a rotation that also scales.
    rotation = added ? Math::normalize(Math::combine(rotationOf(*degrees), rotation)) : rotationOf(*degrees);
    moved(context, entity);
    return ScriptValue{};
}

Result<ScriptValue> entitySetRotation(ApiContext& context, Arguments arguments)
{
    return turn(context, arguments, false);
}

Result<ScriptValue> entityRotate(ApiContext& context, Arguments arguments)
{
    return turn(context, arguments, true);
}

/// @brief One of an entity's own axes as a direction in the world.
Result<ScriptValue> axisOf(ApiContext& context, Arguments arguments, const Math::Vec3& axis)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    return numbersOf(Math::rotate(worldOf(context, entity).rotation, axis));
}

Result<ScriptValue> entityForward(ApiContext& context, Arguments arguments)
{
    return axisOf(context, arguments, {0.0F, 0.0F, 1.0F});
}

Result<ScriptValue> entityRight(ApiContext& context, Arguments arguments)
{
    return axisOf(context, arguments, {1.0F, 0.0F, 0.0F});
}

Result<ScriptValue> entityUp(ApiContext& context, Arguments arguments)
{
    return axisOf(context, arguments, {0.0F, 1.0F, 0.0F});
}

Result<ScriptValue> entityWorldDirection(ApiContext& context, Arguments arguments)
{
    const Result<Math::Vec3> direction = threeNumbers(arguments.subspan(1), "x, y and z");
    if (!direction)
    {
        return Unexpected<Error>{direction.error()};
    }
    return axisOf(context, arguments, *direction);
}

Result<ScriptValue> entityLocalDirection(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const Result<Math::Vec3> direction = threeNumbers(arguments.subspan(1), "x, y and z");
    if (!direction)
    {
        return Unexpected<Error>{direction.error()};
    }
    return numbersOf(Math::rotate(Math::inverse(worldOf(context, entity).rotation), *direction));
}

/// @brief The world rotation with which an entity faces a point: its front (+Z) in a 3D scene, kept upright; its right
///        side (+X) in a 2D one, where nothing turns but about Z. Nothing when the point is where the entity is.
std::optional<Math::Quat> facing(const ApiContext& context, const Math::Transform& world, const Math::Vec3& target)
{
    Math::Vec3 to{target.x - world.position.x, target.y - world.position.y, target.z - world.position.z};
    if (Scene::is2D(context.scene))
    {
        return std::hypot(to.x, to.y) > 1e-5F
                   ? std::optional{Math::fromAxisAngle({0.0F, 0.0F, 1.0F}, std::atan2(to.y, to.x))}
                   : std::nullopt;
    }
    const float length = std::hypot(to.x, to.y, to.z);
    if (length <= 1e-5F)
    {
        return std::nullopt;
    }
    to = {to.x / length, to.y / length, to.z / length};
    // Straight up or down, "upright" says nothing: keep the entity's own up, or what was its front if that's the
    // direction too, so it doesn't spin there.
    Math::Vec3 up{0.0F, 1.0F, 0.0F};
    if (std::abs(to.y) > 0.9999F)
    {
        const auto along = [&to](const Math::Vec3& axis)
        {
            return std::abs(axis.x * to.x + axis.y * to.y + axis.z * to.z);
        };
        up = Math::rotate(world.rotation, {0.0F, 1.0F, 0.0F});
        if (along(up) > 0.99F)
        {
            up = Math::rotate(world.rotation, {0.0F, 0.0F, to.y > 0.0F ? -1.0F : 1.0F});
        }
    }
    return Math::lookRotation(to, up);
}

/// @brief lookAt and turnTowards: turns an entity to face a point, by at most `most` radians.
/// @return The radians still missing afterwards.
Result<float> faceTowards(ApiContext& context, Arguments arguments, float most)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    Result<Scene::LocalTransform*> transform = transformOf(context, entity);
    const Result<Math::Vec3> target = threeNumbers(arguments.subspan(1), "x, y and z");
    if (!transform || !target)
    {
        return Unexpected<Error>{!transform ? transform.error() : target.error()};
    }
    const Math::Transform world = worldOf(context, entity);
    const std::optional<Math::Quat> wanted = facing(context, world, *target);
    if (!wanted)
    {
        return 0.0F; // it's there: every direction is as good
    }
    const float angle = Math::angleBetween(world.rotation, *wanted);
    const bool reached = angle <= most;
    const Math::Quat turned = reached ? *wanted : Math::slerp(world.rotation, *wanted, most / angle);
    (*transform)->value.rotation =
        Math::normalize(Math::combine(turned, Math::inverse(parentRotationOf(context, entity))));
    moved(context, entity);
    return reached ? 0.0F : angle - most;
}

Result<ScriptValue> entityLookAt(ApiContext& context, Arguments arguments)
{
    const Result<float> left = faceTowards(context, arguments, Math::c_twoPi);
    return left ? Result<ScriptValue>{ScriptValue{}} : Result<ScriptValue>{Unexpected<Error>{left.error()}};
}

Result<ScriptValue> entityTurnTowards(ApiContext& context, Arguments arguments)
{
    const double most = std::get<double>(arguments[4]);
    if (!std::isfinite(most) || most < 0.0)
    {
        return fail(ErrorCode::InvalidArgument, "maxDegrees must be a finite number ≥ 0");
    }
    const Result<float> left = faceTowards(context, arguments, Math::toRadians(static_cast<float>(most)));
    if (!left)
    {
        return Unexpected<Error>{left.error()};
    }
    return Scene::Detail::floatToDouble(Math::toDegrees(*left));
}

Result<ScriptValue> entityParent(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const auto* parent = context.scene.registry().try_get<Scene::Parent>(entity);
    if (parent == nullptr || parent->entity == entt::null || !context.scene.contains(parent->entity))
    {
        return ScriptValue{};
    }
    return ScriptEntity{parent->entity};
}

Result<ScriptValue> entitySetParent(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<Scene::LocalTransform*> transform = transformOf(context, entity); !transform)
    {
        return Unexpected<Error>{transform.error()};
    }
    entt::entity parent = entt::null;
    if (std::holds_alternative<ScriptEntity>(arguments[1]))
    {
        MEOW2_ENTITY_OR_FAIL(found, arguments[1]);
        if (Result<Scene::LocalTransform*> transform = transformOf(context, found); !transform)
        {
            return fail(ErrorCode::InvalidArgument, "the new parent has no LocalTransform");
        }
        // Not under itself: that would be a cycle (the hierarchy asserts it).
        for (entt::entity up = found; up != entt::null;)
        {
            if (up == entity)
            {
                return fail(ErrorCode::InvalidArgument, "an entity can't go under itself or its descendants");
            }
            const auto* next = context.scene.registry().try_get<Scene::Parent>(up);
            up = next != nullptr ? next->entity : entt::null;
        }
        parent = found;
    }
    else if (!std::holds_alternative<std::monostate>(arguments[1]))
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("parent must be an entity or nil, not {}", valueKindName(kindOf(arguments[1]))));
    }
    context.transforms.setParent(entity, parent);
    return ScriptValue{};
}

/// @brief Adds an entity's descendants to a list, children before their parents.
void collectChildFirst(const Scene::Scene::Registry& registry, entt::entity entity, std::vector<entt::entity>& out)
{
    for (const auto [child, parent] : registry.view<const Scene::Parent>().each())
    {
        if (parent.entity == entity)
        {
            collectChildFirst(registry, child, out);
        }
    }
    out.push_back(entity);
}

Result<ScriptValue> entityDestroy(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    // With its descendants, children first: a destroyed parent would leave them as roots where they are.
    std::vector<entt::entity> doomed;
    collectChildFirst(context.scene.registry(), entity, doomed);
    for (const entt::entity each : doomed)
    {
        context.scene.destroy(each);
    }
    return ScriptValue{};
}

// ---- scene -------------------------------------------------------------------------------------------------------

Result<ScriptValue> sceneFind(ApiContext& context, Arguments arguments)
{
    const std::string& name = std::get<std::string>(arguments[0]);
    // The saved one with the lowest EntityId, so every run finds the same one; then any transient one.
    std::optional<entt::entity> best;
    EntityId bestId{};
    const Scene::Scene::Registry& registry = context.scene.registry();
    for (const auto [entity, component] : registry.view<const Scene::NameComponent>().each())
    {
        if (component.name != name)
        {
            continue;
        }
        const auto* id = registry.try_get<Scene::IdComponent>(entity);
        if (id == nullptr)
        {
            if (!best)
            {
                best = entity;
            }
            continue;
        }
        if (!best || !bestId.isValid() || id->id.uuid() < bestId.uuid())
        {
            best = entity;
            bestId = id->id;
        }
    }
    return best ? ScriptValue{ScriptEntity{*best}} : ScriptValue{};
}

Result<ScriptValue> sceneFindById(ApiContext& context, Arguments arguments)
{
    const std::optional<entt::entity> entity = entityById(context, std::get<std::string>(arguments[0]));
    return entity ? ScriptValue{ScriptEntity{*entity}} : ScriptValue{};
}

Result<ScriptValue> sceneCreate(ApiContext& context, Arguments arguments)
{
    const entt::entity entity = context.scene.create(std::get<std::string>(arguments[0]));
    context.transforms.add(entity);
    return ScriptEntity{entity};
}

// ---- input -------------------------------------------------------------------------------------------------------

/// @brief What a script names: an action, or a control as an action of its own (so a stick named directly has the
///        usual dead zone too).
Result<Input::InputAction> inputNamed(const ApiContext& context, const ScriptValue& value)
{
    const auto& name = std::get<std::string>(value);
    if (context.actions != nullptr)
    {
        if (const Input::InputAction* action = context.actions->find(name))
        {
            return *action;
        }
    }
    if (const std::optional<Input::InputControl> control = Input::parseControl(name))
    {
        return Input::InputAction{.name = name, .controls = {*control}};
    }
    return fail(ErrorCode::InvalidArgument,
                std::format("there's no input action, key, mouse button or gamepad control '{}'", name));
}

/// @brief Since when edges and movements count for the running function: in a fixed step, what's latched for fixed
///        steps (techstack §9), so nothing is lost or seen twice.
Input::InputStep inputStep(const ApiContext& context)
{
    return context.phase == ScriptPhase::FixedUpdate || context.phase == ScriptPhase::Physics ? Input::InputStep::Fixed
                                                                                              : Input::InputStep::Frame;
}

/// @brief One of the yes-or-no queries on an action or control.
Result<ScriptValue> inputQuery(const ApiContext& context, Arguments arguments,
                               bool (*query)(const Input::InputSystem&, const Input::InputAction&, Input::InputStep))
{
    const Result<Input::InputAction> action = inputNamed(context, arguments[0]);
    if (!action)
    {
        return Unexpected<Error>{action.error()};
    }
    return context.input != nullptr && query(*context.input, *action, inputStep(context));
}

Result<ScriptValue> inputIsDown(ApiContext& context, Arguments arguments)
{
    return inputQuery(context, arguments, Input::actionDown);
}

Result<ScriptValue> inputWasPressed(ApiContext& context, Arguments arguments)
{
    return inputQuery(context, arguments, Input::actionPressed);
}

Result<ScriptValue> inputWasReleased(ApiContext& context, Arguments arguments)
{
    return inputQuery(context, arguments, Input::actionReleased);
}

/// @brief How far an action or control is pushed, 0..1.
Result<double> inputStrength(const ApiContext& context, const ScriptValue& name)
{
    const Result<Input::InputAction> action = inputNamed(context, name);
    if (!action)
    {
        return Unexpected<Error>{action.error()};
    }
    return context.input == nullptr
               ? 0.0
               : static_cast<double>(Input::actionStrength(*context.input, *action, inputStep(context)));
}

Result<ScriptValue> inputValue(ApiContext& context, Arguments arguments)
{
    const Result<double> strength = inputStrength(context, arguments[0]);
    if (!strength)
    {
        return Unexpected<Error>{strength.error()};
    }
    return *strength;
}

/// @brief Two opposite actions as one number, -1..1.
Result<double> inputAxisOf(const ApiContext& context, const ScriptValue& negative, const ScriptValue& positive)
{
    const Result<double> back = inputStrength(context, negative);
    if (!back)
    {
        return back;
    }
    const Result<double> ahead = inputStrength(context, positive);
    if (!ahead)
    {
        return ahead;
    }
    return *ahead - *back;
}

Result<ScriptValue> inputAxis(ApiContext& context, Arguments arguments)
{
    const Result<double> axis = inputAxisOf(context, arguments[0], arguments[1]);
    if (!axis)
    {
        return Unexpected<Error>{axis.error()};
    }
    return *axis;
}

Result<ScriptValue> inputVector(ApiContext& context, Arguments arguments)
{
    const Result<double> x = inputAxisOf(context, arguments[0], arguments[1]);
    const Result<double> y = inputAxisOf(context, arguments[2], arguments[3]);
    if (!x || !y)
    {
        return Unexpected<Error>{!x ? x.error() : y.error()};
    }
    // Two keys at once would be 1.41 long, and walking diagonally faster than straight.
    const double length = std::max(std::hypot(*x, *y), 1.0);
    return std::vector<double>{*x / length, *y / length};
}

Result<ScriptValue> inputMouseDelta(ApiContext& context, Arguments)
{
    const Input::Vec2 delta = context.input != nullptr ? context.input->mouseDelta(inputStep(context)) : Input::Vec2{};
    return std::vector<double>{static_cast<double>(delta.x), static_cast<double>(delta.y)};
}

Result<ScriptValue> inputWheel(ApiContext& context, Arguments)
{
    return context.input != nullptr ? static_cast<double>(context.input->wheelDelta(inputStep(context)).y) : 0.0;
}

Result<ScriptValue> inputLockMouse(ApiContext& context, Arguments arguments)
{
    if (context.input != nullptr)
    {
        context.input->setMouseLockWanted(std::get<bool>(arguments[0]));
    }
    return ScriptValue{};
}

Result<ScriptValue> inputIsMouseLocked(ApiContext& context, Arguments)
{
    return context.input != nullptr && context.input->mouseLockWanted();
}

Result<ScriptValue> inputGamepadConnected(ApiContext& context, Arguments)
{
    return context.input != nullptr && !context.input->connectedGamepads().empty();
}

Result<ScriptValue> inputUsingGamepad(ApiContext& context, Arguments)
{
    return context.input != nullptr && context.input->usingGamepad();
}

Result<ScriptValue> inputRumble(ApiContext& context, Arguments arguments)
{
    const double low = std::get<double>(arguments[0]);
    const double high = std::get<double>(arguments[1]);
    const double seconds = std::get<double>(arguments[2]);
    if (!std::isfinite(low) || !std::isfinite(high) || !std::isfinite(seconds))
    {
        return fail(ErrorCode::InvalidArgument, "the strengths and seconds must be finite numbers");
    }
    if (context.input != nullptr)
    {
        context.input->rumble(static_cast<float>(low), static_cast<float>(high), static_cast<float>(seconds));
    }
    return ScriptValue{};
}

/// @brief The project's actions, or an error naming the action asked for when there are none at all.
Result<Input::InputActions*> inputActions(const ApiContext& context, std::string_view name)
{
    if (context.actions == nullptr)
    {
        return fail(ErrorCode::NotFound, std::format("there's no action '{}'", name));
    }
    return context.actions;
}

Result<ScriptValue> inputControls(ApiContext& context, Arguments arguments)
{
    const auto& name = std::get<std::string>(arguments[0]);
    const Result<Input::InputActions*> actions = inputActions(context, name);
    if (!actions)
    {
        return Unexpected<Error>{actions.error()};
    }
    const Input::InputAction* action = (*actions)->find(name);
    if (action == nullptr)
    {
        return fail(ErrorCode::NotFound, std::format("there's no action '{}'", name));
    }
    return Input::controlNames(action->controls);
}

Result<ScriptValue> inputSetControls(ApiContext& context, Arguments arguments)
{
    const auto& name = std::get<std::string>(arguments[0]);
    const Result<Input::InputActions*> actions = inputActions(context, name);
    if (!actions)
    {
        return Unexpected<Error>{actions.error()};
    }
    Result<std::vector<Input::InputControl>> controls =
        Input::parseControls(std::get<std::vector<std::string>>(arguments[1]));
    if (!controls)
    {
        return Unexpected<Error>{controls.error()};
    }
    if (const Result<void> set = (*actions)->setControls(name, std::move(*controls)); !set)
    {
        return Unexpected<Error>{set.error()};
    }
    return ScriptValue{};
}

Result<ScriptValue> inputResetControls(ApiContext& context, Arguments arguments)
{
    const auto* name = std::get_if<std::string>(&arguments[0]);
    if (name == nullptr)
    {
        if (context.actions != nullptr)
        {
            context.actions->resetControls();
        }
        return ScriptValue{};
    }
    const Result<Input::InputActions*> actions = inputActions(context, *name);
    if (!actions)
    {
        return Unexpected<Error>{actions.error()};
    }
    if (const Result<void> reset = (*actions)->resetControls(*name); !reset)
    {
        return Unexpected<Error>{reset.error()};
    }
    return ScriptValue{};
}

Result<ScriptValue> inputPressedControl(ApiContext& context, Arguments)
{
    const std::optional<Input::InputControl> control =
        context.input != nullptr ? context.input->pressedControl() : std::nullopt;
    return std::string{control ? Input::controlName(*control) : std::string_view{}};
}

// ---- time and log ------------------------------------------------------------------------------------------------

Result<ScriptValue> timeDelta(ApiContext& context, Arguments /*arguments*/)
{
    return Scene::Detail::floatToDouble(context.delta);
}

Result<ScriptValue> timeSeconds(ApiContext& context, Arguments /*arguments*/)
{
    return context.seconds;
}

/// @brief Compiles a script's pattern with its optional flags ("i" ignore case, "m" multiline, "s" dot matches all).
Result<Text::Regex> scriptRegex(const ScriptValue& pattern, const ScriptValue& flags)
{
    Text::RegexOptions options;
    if (const auto* text = std::get_if<std::string>(&flags))
    {
        for (const char flag : *text)
        {
            if (flag == 'i')
            {
                options.ignoreCase = true;
            }
            else if (flag == 'm')
            {
                options.multiline = true;
            }
            else if (flag == 's')
            {
                options.dotAll = true;
            }
            else
            {
                return fail(ErrorCode::InvalidArgument, std::format("unknown regex flag '{}' (use i, m or s)", flag));
            }
        }
    }
    return Text::Regex::compile(std::get<std::string>(pattern), options);
}

/// @brief Compiles the regex in arguments[0] with the flags at `flagsAt`, or returns its error from the calling
/// function.
#define MEOW2_REGEX_OR_FAIL(name, flagsAt)                                                                             \
    Result<Text::Regex> name = scriptRegex(arguments[0], arguments[flagsAt]);                                          \
    if (!(name))                                                                                                       \
    {                                                                                                                  \
        return Unexpected<Error>{(name).error()};                                                                      \
    }

Result<ScriptValue> regexTest(ApiContext& /*context*/, Arguments arguments)
{
    MEOW2_REGEX_OR_FAIL(regex, 2);
    return regex->test(std::get<std::string>(arguments[1]));
}

Result<ScriptValue> regexMatch(ApiContext& /*context*/, Arguments arguments)
{
    MEOW2_REGEX_OR_FAIL(regex, 2);
    std::vector<std::string> groups;
    if (const std::optional<Text::RegexMatch> match = regex->search(std::get<std::string>(arguments[1])))
    {
        for (std::size_t i = 0; i < match->groupCount(); ++i)
        {
            groups.emplace_back(match->group(i)); // a group that took no part is empty
        }
    }
    return groups;
}

Result<ScriptValue> regexFindAll(ApiContext& /*context*/, Arguments arguments)
{
    MEOW2_REGEX_OR_FAIL(regex, 2);
    std::vector<std::string> found;
    for (const Text::RegexMatch& match : regex->findAll(std::get<std::string>(arguments[1])))
    {
        found.emplace_back(match.text());
    }
    return found;
}

Result<ScriptValue> regexReplace(ApiContext& /*context*/, Arguments arguments)
{
    MEOW2_REGEX_OR_FAIL(regex, 3);
    return regex->replace(std::get<std::string>(arguments[1]), std::get<std::string>(arguments[2]));
}

Result<ScriptValue> regexSplit(ApiContext& /*context*/, Arguments arguments)
{
    MEOW2_REGEX_OR_FAIL(regex, 2);
    std::vector<std::string> parts;
    for (const std::string_view part : regex->split(std::get<std::string>(arguments[1])))
    {
        parts.emplace_back(part);
    }
    return parts;
}

#undef MEOW2_REGEX_OR_FAIL

Result<ScriptValue> logInfo(ApiContext& context, Arguments arguments)
{
    MEOW2_LOG_INFO(context.log, "{}: {}", context.script, std::get<std::string>(arguments[0]));
    return ScriptValue{};
}

Result<ScriptValue> logWarn(ApiContext& context, Arguments arguments)
{
    MEOW2_LOG_WARN(context.log, "{}: {}", context.script, std::get<std::string>(arguments[0]));
    return ScriptValue{};
}

Result<ScriptValue> logError(ApiContext& context, Arguments arguments)
{
    MEOW2_LOG_ERROR(context.log, "{}: {}", context.script, std::get<std::string>(arguments[0]));
    return ScriptValue{};
}

// ---- prefabs -----------------------------------------------------------------------------------------------------

/// @brief A prefab argument: its asset's ID as text.
Result<AssetId> prefabArgument(const ScriptValue& value)
{
    const auto& text = std::get<std::string>(value);
    const Result<Uuid> id = Uuid::parse(text);
    if (!id || id->kind() != IdKind::Asset)
    {
        return fail(ErrorCode::InvalidArgument, std::format("\"{}\" isn't a prefab asset's ID", text));
    }
    return AssetId{*id};
}

/// @brief Where an entity is in the world now, from its local transforms: its WorldTransform is from the last update,
///        before what this step's scripts moved.
Math::Transform worldNow(const Scene::Scene& scene, entt::entity entity)
{
    const auto& registry = scene.registry();
    Math::Transform world{};
    for (entt::entity at = entity; at != entt::null && registry.valid(at);)
    {
        if (const auto* local = registry.try_get<Scene::LocalTransform>(at))
        {
            world = Math::combine(world, local->value);
        }
        const auto* parent = registry.try_get<Scene::Parent>(at);
        at = parent != nullptr ? parent->entity : entt::null;
    }
    return world;
}

/// @brief scene.spawn's options, read from a record: position, rotation, parent, at.
Result<PrefabPlace> placeOptions(const ApiContext& context, const ScriptValue& value)
{
    PrefabPlace place;
    const auto* record = std::get_if<ScriptRecord>(&value);
    if (record == nullptr)
    {
        return place;
    }
    entt::entity at = entt::null;
    for (const auto& [name, field] : record->fields)
    {
        if (name == "position" || name == "rotation")
        {
            const auto* numbers = std::get_if<std::vector<double>>(&field);
            const bool turn = name == "rotation" && numbers != nullptr && numbers->size() == 4;
            if (numbers == nullptr || (!turn && numbers->size() != 3) ||
                !std::ranges::all_of(*numbers, [](double number) { return std::isfinite(number); }))
            {
                return fail(ErrorCode::InvalidArgument,
                            name == "position" ? "option position must be a list of 3 numbers"
                                               : "option rotation must be 3 angles in degrees (pitch, yaw, roll) or "
                                                 "a quaternion's 4 numbers");
            }
            const auto part = [numbers](std::size_t i)
            {
                return static_cast<float>((*numbers)[i]);
            };
            if (name == "position")
            {
                place.position = Math::Vec3{part(0), part(1), part(2)};
            }
            else if (!turn)
            {
                place.rotation =
                    Math::fromEuler({Math::toRadians(part(0)), Math::toRadians(part(1)), Math::toRadians(part(2))});
            }
            else
            {
                const Math::Quat rotation{part(0), part(1), part(2), part(3)};
                if (rotation.x * rotation.x + rotation.y * rotation.y + rotation.z * rotation.z +
                        rotation.w * rotation.w <
                    1e-12F)
                {
                    return fail(ErrorCode::InvalidArgument, "option rotation must not be all zeros");
                }
                place.rotation = Math::normalize(rotation);
            }
            continue;
        }
        if (name != "parent" && name != "at")
        {
            return fail(ErrorCode::InvalidArgument, std::format("no option \"{}\"", name));
        }
        if (!std::holds_alternative<ScriptEntity>(field))
        {
            return fail(ErrorCode::InvalidArgument, std::format("option {} must be an entity", name));
        }
        MEOW2_ENTITY_OR_FAIL(entity, field);
        if (!context.scene.registry().all_of<Scene::LocalTransform>(entity))
        {
            return fail(ErrorCode::InvalidArgument, std::format("option {}: the entity has no LocalTransform", name));
        }
        (name == "at" ? at : place.parent) = entity;
    }
    if (at == entt::null)
    {
        return place;
    }
    if (place.parent != entt::null)
    {
        return fail(ErrorCode::InvalidArgument, "options at and parent don't go together");
    }
    // Position and rotation are then relative to that entity, but its scale isn't taken over: a missile from a ship
    // scaled up is still a missile's size.
    Math::Transform origin = worldNow(context.scene, at);
    origin.scale = {1.0F, 1.0F, 1.0F};
    place.position = Math::transformPoint(origin, place.position.value_or(Math::Vec3{}));
    place.rotation =
        place.rotation ? Math::normalize(Math::combine(*place.rotation, origin.rotation)) : origin.rotation;
    return place;
}

Result<ScriptValue> sceneSpawn(ApiContext& context, Arguments arguments)
{
    const Result<AssetId> prefab = prefabArgument(arguments[0]);
    if (!prefab)
    {
        return Unexpected<Error>{prefab.error()};
    }
    const Result<PrefabPlace> place = placeOptions(context, arguments[1]);
    if (!place)
    {
        return Unexpected<Error>{place.error()};
    }
    if (!context.prefabs.spawn)
    {
        return fail(ErrorCode::Unsupported, "prefabs are only spawned while a game runs");
    }
    const Result<entt::entity> root = context.prefabs.spawn(*prefab, *place);
    if (!root)
    {
        return Unexpected<Error>{root.error()};
    }
    return ScriptEntity{*root};
}

Result<ScriptValue> scenePreload(ApiContext& context, Arguments arguments)
{
    const Result<AssetId> prefab = prefabArgument(arguments[0]);
    if (!prefab)
    {
        return Unexpected<Error>{prefab.error()};
    }
    if (!context.prefabs.preload)
    {
        return fail(ErrorCode::Unsupported, "prefabs are only spawned while a game runs");
    }
    if (const Result<void> loaded = context.prefabs.preload(*prefab); !loaded)
    {
        return Unexpected<Error>{loaded.error()};
    }
    return ScriptValue{};
}

Result<ScriptValue> sceneOpen(ApiContext& context, Arguments arguments)
{
    std::optional<std::string> loading; // unset: the project's
    if (const auto* options = std::get_if<ScriptRecord>(&arguments[1]))
    {
        for (const ScriptField& option : options->fields)
        {
            const auto* text = std::get_if<std::string>(&option.value);
            if (option.name != "loading")
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("no option '{}' (there's only loading)", option.name));
            }
            const auto* flag = std::get_if<bool>(&option.value);
            if (flag != nullptr && !*flag)
            {
                loading = "";
                continue;
            }
            if (text == nullptr || text->empty())
            {
                return fail(ErrorCode::InvalidArgument, "loading must be a scene's path, or false for none");
            }
            loading = *text;
        }
    }
    if (!context.game.openScene)
    {
        return fail(ErrorCode::Unsupported, "scenes are only changed while a game runs");
    }
    if (const Result<void> asked = context.game.openScene(std::get<std::string>(arguments[0]), std::move(loading));
        !asked)
    {
        return Unexpected<Error>{asked.error()};
    }
    return ScriptValue{};
}

Result<ScriptValue> sceneCurrent(ApiContext& context, Arguments /*arguments*/)
{
    return context.game.currentScene ? context.game.currentScene() : std::string{};
}

Result<ScriptValue> sceneLoadingProgress(ApiContext& context, Arguments /*arguments*/)
{
    return context.game.loadingProgress ? context.game.loadingProgress() : 1.0;
}

Result<ScriptValue> sceneHoldLoading(ApiContext& context, Arguments arguments)
{
    if (!context.game.holdLoading)
    {
        return fail(ErrorCode::Unsupported, "scenes are only changed while a game runs");
    }
    context.game.holdLoading(std::get<bool>(arguments[0]));
    return ScriptValue{};
}

Result<ScriptValue> sceneSetting(ApiContext& context, Arguments arguments)
{
    Result<const Scene::ComponentDesc*> desc = settingNamed(context, std::get<std::string>(arguments[0]));
    if (!desc)
    {
        return Unexpected<Error>{desc.error()};
    }
    Result<const Scene::FieldDesc*> field = fieldNamed(**desc, std::get<std::string>(arguments[1]));
    if (!field)
    {
        return Unexpected<Error>{field.error()};
    }
    const Scene::FieldValue value =
        (*field)->get(Scene::settingValue(**desc, std::as_const(context.scene)), context.scene);
    return std::visit([](const auto& held) -> ScriptValue { return held; }, value);
}

Result<ScriptValue> sceneRandomizeSky(ApiContext& context, Arguments arguments)
{
    constexpr std::int64_t c_mostSeed = 0xFFFFFF;
    const std::int64_t seed = std::get<std::int64_t>(arguments[0]);
    if (seed < 0 || seed > c_mostSeed)
    {
        return fail(ErrorCode::InvalidArgument, std::format("a sky's seed goes from 0 to {}", c_mostSeed));
    }
    const bool* keepColors = arguments.size() > 1 ? std::get_if<bool>(&arguments[1]) : nullptr;
    Scene::setEnvironment(context.scene,
                          Scene::randomSky(static_cast<std::uint32_t>(seed), Scene::environment(context.scene),
                                           keepColors != nullptr && *keepColors));
    return ScriptValue{};
}

Result<ScriptValue> sceneSetSetting(ApiContext& context, Arguments arguments)
{
    Result<const Scene::ComponentDesc*> desc = settingNamed(context, std::get<std::string>(arguments[0]));
    if (!desc)
    {
        return Unexpected<Error>{desc.error()};
    }
    Result<const Scene::FieldDesc*> field = fieldNamed(**desc, std::get<std::string>(arguments[1]));
    if (!field)
    {
        return Unexpected<Error>{field.error()};
    }
    // Settings hold numbers, colours, switches and names; nothing that refers to an entity.
    const std::optional<Scene::FieldValue> value = std::visit(
        [](const auto& held) -> std::optional<Scene::FieldValue>
        {
            using T = std::decay_t<decltype(held)>;
            if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, std::int64_t> || std::is_same_v<T, double> ||
                          std::is_same_v<T, std::string> || std::is_same_v<T, std::vector<double>>)
            {
                return Scene::FieldValue{held};
            }
            else
            {
                return std::nullopt;
            }
        },
        arguments[2]);
    if (!value)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}.{} takes a number, a list of numbers, true or false, or text", (*desc)->name,
                                (*field)->name));
    }
    if (Result<void> written = (*field)->set((*desc)->settingOf(context.scene), *value, context.scene); !written)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}.{}: {}", (*desc)->name, (*field)->name, written.error().message));
    }
    return ScriptValue{};
}

// ---- game --------------------------------------------------------------------------------------------------------

/// @brief The values that outlive a scene, or why there are none.
Result<ScriptRecord*> keptValues(const ApiContext& context)
{
    if (context.game.values == nullptr)
    {
        return fail(ErrorCode::Unsupported, "values are only kept while a game runs");
    }
    return context.game.values;
}

Result<ScriptValue> gameSet(ApiContext& context, Arguments arguments)
{
    const Result<ScriptRecord*> values = keptValues(context);
    if (!values)
    {
        return Unexpected<Error>{values.error()};
    }
    const auto& name = std::get<std::string>(arguments[0]);
    if (holdsEntity(arguments[1]))
    {
        return fail(
            ErrorCode::InvalidArgument,
            std::format("'{}' holds an entity, which goes with its scene (keep its name or values instead)", name));
    }
    std::vector<ScriptField>& fields = (*values)->fields;
    const auto place = std::ranges::lower_bound(fields, name, {}, &ScriptField::name);
    const bool found = place != fields.end() && place->name == name;
    if (std::holds_alternative<std::monostate>(arguments[1]))
    {
        if (found)
        {
            fields.erase(place);
        }
    }
    else if (found)
    {
        place->value = arguments[1];
    }
    else
    {
        fields.insert(place, ScriptField{.name = name, .value = arguments[1]});
    }
    return ScriptValue{};
}

Result<ScriptValue> gameGet(ApiContext& context, Arguments arguments)
{
    const Result<ScriptRecord*> values = keptValues(context);
    if (!values)
    {
        return Unexpected<Error>{values.error()};
    }
    const ScriptValue* value = findField(**values, std::get<std::string>(arguments[0]));
    return value != nullptr ? *value : arguments[1];
}

Result<ScriptValue> gameClear(ApiContext& context, Arguments /*arguments*/)
{
    const Result<ScriptRecord*> values = keptValues(context);
    if (!values)
    {
        return Unexpected<Error>{values.error()};
    }
    (*values)->fields.clear();
    return ScriptValue{};
}

Result<ScriptValue> gameQuit(ApiContext& context, Arguments /*arguments*/)
{
    if (!context.game.quit)
    {
        return fail(ErrorCode::Unsupported, "there's no running game to end");
    }
    context.game.quit();
    return ScriptValue{};
}

// ---- save --------------------------------------------------------------------------------------------------------

/// @brief Returns why there are no saved games from the function it's used in.
#define MEOW2_SAVES_OR_FAIL(name)                                                                                      \
    if (context.game.saves == nullptr)                                                                                 \
    {                                                                                                                  \
        return fail(ErrorCode::Unsupported, "games are only saved while one runs");                                    \
    }                                                                                                                  \
    SaveFiles& name = *context.game.saves

Result<ScriptValue> saveWrite(ApiContext& context, Arguments arguments)
{
    MEOW2_SAVES_OR_FAIL(saves);
    const auto* version = std::get_if<std::int64_t>(&arguments[2]);
    const Result<void> written =
        saves.write(std::get<std::string>(arguments[0]),
                    {.version = version != nullptr ? *version : 1, .values = std::get<ScriptRecord>(arguments[1])});
    return written ? Result<ScriptValue>{ScriptValue{}} : Result<ScriptValue>{Unexpected<Error>{written.error()}};
}

Result<ScriptValue> saveRead(ApiContext& context, Arguments arguments)
{
    MEOW2_SAVES_OR_FAIL(saves);
    Result<std::optional<SaveFile>> save = saves.read(std::get<std::string>(arguments[0]));
    if (!save)
    {
        return Unexpected<Error>{save.error()};
    }
    return *save ? ScriptValue{std::move((*save)->values)} : ScriptValue{};
}

Result<ScriptValue> saveVersion(ApiContext& context, Arguments arguments)
{
    MEOW2_SAVES_OR_FAIL(saves);
    const Result<std::optional<SaveFile>> save = saves.read(std::get<std::string>(arguments[0]));
    if (!save)
    {
        return Unexpected<Error>{save.error()};
    }
    return *save ? (*save)->version : std::int64_t{0};
}

Result<ScriptValue> saveExists(ApiContext& context, Arguments arguments)
{
    MEOW2_SAVES_OR_FAIL(saves);
    const Result<bool> found = saves.exists(std::get<std::string>(arguments[0]));
    return found ? Result<ScriptValue>{*found} : Result<ScriptValue>{Unexpected<Error>{found.error()}};
}

Result<ScriptValue> saveDelete(ApiContext& context, Arguments arguments)
{
    MEOW2_SAVES_OR_FAIL(saves);
    const Result<bool> removed = saves.remove(std::get<std::string>(arguments[0]));
    return removed ? Result<ScriptValue>{*removed} : Result<ScriptValue>{Unexpected<Error>{removed.error()}};
}

Result<ScriptValue> saveList(ApiContext& context, Arguments /*arguments*/)
{
    MEOW2_SAVES_OR_FAIL(saves);
    Result<std::vector<std::string>> names = saves.list();
    return names ? Result<ScriptValue>{std::move(*names)} : Result<ScriptValue>{Unexpected<Error>{names.error()}};
}

#undef MEOW2_SAVES_OR_FAIL

// ---- physics -----------------------------------------------------------------------------------------------------

/// @brief A point or direction from a list argument: three numbers, or two for the 2D functions (z is then 0).
Result<Math::Vec3> vectorArgument(const ScriptValue& value, std::string_view name, bool planar)
{
    const auto& numbers = std::get<std::vector<double>>(value);
    if (numbers.size() != 3 && !(planar && numbers.size() == 2))
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{} must be a list of {} numbers", name, planar ? "2 (or 3)" : "3"));
    }
    if (!std::ranges::all_of(numbers, [](double number) { return std::isfinite(number); }))
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} must hold finite numbers", name));
    }
    return Math::Vec3{static_cast<float>(numbers[0]), static_cast<float>(numbers[1]),
                      numbers.size() == 3 ? static_cast<float>(numbers[2]) : 0.0F};
}

/// @brief The body an entity owns: one of the 3D world's, or one of the 2D world's. Plain data.
struct EntityBody
{
    std::optional<Physics::BodyId> body{};     ///< In the 3D world, or
    std::optional<Physics2D::BodyId> body2D{}; ///< in the 2D one.
};

/// @brief The body an entity owns (a RigidBody, or a Collider of its own), 3D first.
Result<EntityBody> bodyOf(const ApiContext& context, entt::entity entity)
{
    const ScriptPhysics& physics = context.physics;
    if (physics.scene != nullptr && physics.world != nullptr)
    {
        if (const std::optional<Physics::BodyId> body = physics.scene->bodyOf(entity))
        {
            return EntityBody{.body = *body, .body2D = std::nullopt};
        }
    }
    if (physics.scene2D != nullptr && physics.world2D != nullptr)
    {
        if (const std::optional<Physics2D::BodyId> body = physics.scene2D->bodyOf(entity))
        {
            return EntityBody{.body = std::nullopt, .body2D = *body};
        }
    }
    return fail(ErrorCode::InvalidArgument,
                "the entity has no physics body (a RigidBody or RigidBody2D, or a Collider of its own) while playing");
}

/// @brief The entity a body was made for: PhysicsScene and PhysicsScene2D keep it in the body's user data. Null when
///        it has been destroyed since.
ScriptEntity entityOfBody(const ApiContext& context, std::uint64_t userData)
{
    const auto entity = static_cast<entt::entity>(static_cast<entt::id_type>(userData));
    return ScriptEntity{context.scene.contains(entity) ? entity : entt::null};
}

/// @brief Where a ray hit something, for a script: `{entity, point, normal, distance}`.
ScriptValue hitRecord(ScriptEntity entity, const Math::Vec3& point, const Math::Vec3& normal, float distance)
{
    return ScriptRecord{{{"entity", entity},
                         {"point", numbersOf(point)},
                         {"normal", numbersOf(normal)},
                         {"distance", Scene::Detail::floatToDouble(distance)}}};
}

/// @brief The entities of bodies, each once, in the bodies' order.
template <class BodyIds, class World>
std::vector<ScriptEntity> entitiesOf(const ApiContext& context, const BodyIds& bodies, const World& world)
{
    std::vector<ScriptEntity> entities;
    for (const auto& body : bodies)
    {
        const ScriptEntity entity = entityOfBody(context, world.userData(body));
        if (entity.entity != entt::null && std::ranges::find(entities, entity) == entities.end())
        {
            entities.push_back(entity);
        }
    }
    return entities;
}

/// @brief What a body function changes: its movement, or its spin.
enum class BodyChange : std::uint8_t
{
    Force,
    Impulse,
    Velocity,
    Torque,
    AngularImpulse,
    AngularVelocity, ///< Given in degrees per second.
};

/// @brief Applies a change to an entity's body, in whichever world it's in. 2D bodies ignore z when they move, and all
///        but z when they spin.
Result<ScriptValue> changeBody(ApiContext& context, Arguments arguments, BodyChange change)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    Result<EntityBody> found = bodyOf(context, entity);
    if (!found)
    {
        return Unexpected<Error>{found.error()};
    }
    const Result<Math::Vec3> given = threeNumbers(arguments.subspan(1), "x, y and z");
    if (!given)
    {
        return Unexpected<Error>{given.error()};
    }
    const Math::Vec3 vector = *given;
    const Math::Vec3 radians{Math::toRadians(vector.x), Math::toRadians(vector.y), Math::toRadians(vector.z)};
    if (found->body)
    {
        Physics::PhysicsWorld& world = *context.physics.world;
        switch (change)
        {
            case BodyChange::Force:
                world.addForce(*found->body, vector);
                break;
            case BodyChange::Impulse:
                world.addImpulse(*found->body, vector);
                break;
            case BodyChange::Velocity:
                world.setLinearVelocity(*found->body, vector);
                break;
            case BodyChange::Torque:
                world.addTorque(*found->body, vector);
                break;
            case BodyChange::AngularImpulse:
                world.addAngularImpulse(*found->body, vector);
                break;
            case BodyChange::AngularVelocity:
                world.setAngularVelocity(*found->body, radians);
                break;
        }
        return ScriptValue{};
    }
    Physics2D::PhysicsWorld2D& world = *context.physics.world2D;
    const Math::Vec2 planar{vector.x, vector.y};
    switch (change)
    {
        case BodyChange::Force:
            world.addForce(*found->body2D, planar);
            break;
        case BodyChange::Impulse:
            world.addImpulse(*found->body2D, planar);
            break;
        case BodyChange::Velocity:
            world.setLinearVelocity(*found->body2D, planar);
            break;
        case BodyChange::Torque:
            world.addTorque(*found->body2D, vector.z);
            break;
        case BodyChange::AngularImpulse:
            world.addAngularImpulse(*found->body2D, vector.z);
            break;
        case BodyChange::AngularVelocity:
            world.setAngularVelocity(*found->body2D, radians.z);
            break;
    }
    return ScriptValue{};
}

Result<ScriptValue> entityAddForce(ApiContext& context, Arguments arguments)
{
    return changeBody(context, arguments, BodyChange::Force);
}

Result<ScriptValue> entityAddImpulse(ApiContext& context, Arguments arguments)
{
    return changeBody(context, arguments, BodyChange::Impulse);
}

Result<ScriptValue> entitySetVelocity(ApiContext& context, Arguments arguments)
{
    return changeBody(context, arguments, BodyChange::Velocity);
}

Result<ScriptValue> entityAddTorque(ApiContext& context, Arguments arguments)
{
    return changeBody(context, arguments, BodyChange::Torque);
}

Result<ScriptValue> entityAddAngularImpulse(ApiContext& context, Arguments arguments)
{
    return changeBody(context, arguments, BodyChange::AngularImpulse);
}

Result<ScriptValue> entitySetAngularVelocity(ApiContext& context, Arguments arguments)
{
    return changeBody(context, arguments, BodyChange::AngularVelocity);
}

Result<ScriptValue> entityAngularVelocity(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const Result<EntityBody> found = bodyOf(context, entity);
    if (!found)
    {
        return Unexpected<Error>{found.error()};
    }
    const Math::Vec3 spin = found->body
                                ? context.physics.world->angularVelocity(*found->body)
                                : Math::Vec3{0.0F, 0.0F, context.physics.world2D->angularVelocity(*found->body2D)};
    return numbersOf({Math::toDegrees(spin.x), Math::toDegrees(spin.y), Math::toDegrees(spin.z)});
}

/// @brief The character an entity's controller made: one of the 3D world's, or one of the 2D world's. Plain data.
struct EntityCharacter
{
    std::optional<Physics::CharacterId> character{};     ///< In the 3D world, or
    std::optional<Physics2D::CharacterId> character2D{}; ///< in the 2D one.
};

/// @brief The character of an entity with a CharacterController or CharacterController2D, 3D first.
Result<EntityCharacter> characterOf(const ApiContext& context, entt::entity entity)
{
    const ScriptPhysics& physics = context.physics;
    if (physics.scene != nullptr && physics.world != nullptr)
    {
        if (const std::optional<Physics::CharacterId> character = physics.scene->characterOf(entity))
        {
            return EntityCharacter{.character = *character, .character2D = std::nullopt};
        }
    }
    if (physics.scene2D != nullptr && physics.world2D != nullptr)
    {
        if (const std::optional<Physics2D::CharacterId> character = physics.scene2D->characterOf(entity))
        {
            return EntityCharacter{.character = std::nullopt, .character2D = *character};
        }
    }
    return fail(
        ErrorCode::InvalidArgument,
        "the entity is no character (it needs a CharacterController or CharacterController2D when Play starts)");
}

Result<ScriptValue> entityWalk(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const Result<EntityCharacter> found = characterOf(context, entity);
    if (!found)
    {
        return Unexpected<Error>{found.error()};
    }
    const auto x = static_cast<float>(std::get<double>(arguments[1]));
    const auto z =
        static_cast<float>(std::holds_alternative<double>(arguments[2]) ? std::get<double>(arguments[2]) : 0.0);
    if (!std::isfinite(x) || !std::isfinite(z))
    {
        return fail(ErrorCode::InvalidArgument, "x and z must be finite");
    }
    if (found->character)
    {
        context.physics.scene->setCharacterVelocity(entity, {x, 0.0F, z});
    }
    else
    {
        context.physics.scene2D->setCharacterVelocity(entity, x);
    }
    return ScriptValue{};
}

Result<ScriptValue> entityJump(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const Result<EntityCharacter> found = characterOf(context, entity);
    if (!found)
    {
        return Unexpected<Error>{found.error()};
    }
    if (found->character)
    {
        context.physics.scene->jumpCharacter(entity);
    }
    else
    {
        context.physics.scene2D->jumpCharacter(entity);
    }
    return ScriptValue{};
}

Result<ScriptValue> entityIsOnGround(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const Result<EntityCharacter> found = characterOf(context, entity);
    if (!found)
    {
        return Unexpected<Error>{found.error()};
    }
    return found->character
               ? context.physics.world->characterGround(*found->character) == Physics::GroundState::OnGround
               : context.physics.world2D->characterGround(*found->character2D) == Physics2D::GroundState::OnGround;
}

Result<ScriptValue> entityVelocity(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    // A character's: what it really moved at, so one held by a wall reads as standing still.
    if (const Result<EntityCharacter> walker = characterOf(context, entity))
    {
        if (walker->character)
        {
            return numbersOf(context.physics.world->characterVelocity(*walker->character));
        }
        const Math::Vec2 planar = context.physics.world2D->characterVelocity(*walker->character2D);
        return numbersOf({planar.x, planar.y, 0.0F});
    }
    Result<EntityBody> found = bodyOf(context, entity);
    if (!found)
    {
        return Unexpected<Error>{found.error()};
    }
    if (found->body)
    {
        return numbersOf(context.physics.world->linearVelocity(*found->body));
    }
    const Math::Vec2 velocity = context.physics.world2D->linearVelocity(*found->body2D);
    return numbersOf({velocity.x, velocity.y, 0.0F});
}

/// @brief A unit direction and a length, checked. Plain data.
struct Travel
{
    Math::Vec3 direction{}; ///< Unit length.
    float distance = 0.0F;  ///< Metres, ≥ 0.
};

/// @brief Reads `(direction, distance)`.
Result<Travel> travelArguments(const ScriptValue& directionValue, const ScriptValue& distanceValue, bool planar)
{
    const Result<Math::Vec3> direction = vectorArgument(directionValue, "direction", planar);
    if (!direction)
    {
        return Unexpected<Error>{direction.error()};
    }
    const Math::Vec3 d = planar ? Math::Vec3{direction->x, direction->y, 0.0F} : *direction;
    const float length = std::hypot(d.x, d.y, d.z);
    const double distance = std::get<double>(distanceValue);
    if (length < 1e-6F)
    {
        return fail(ErrorCode::InvalidArgument, "direction must not be zero");
    }
    if (!std::isfinite(distance) || distance < 0.0)
    {
        return fail(ErrorCode::InvalidArgument, "distance must be a finite number ≥ 0");
    }
    return Travel{.direction = {d.x / length, d.y / length, d.z / length}, .distance = static_cast<float>(distance)};
}

/// @brief The layers a query may hit, from a list of names; all of them without a list.
Result<std::uint32_t> layerMaskOf(const ApiContext& context, const ScriptValue& value)
{
    const auto* names = std::get_if<std::vector<std::string>>(&value);
    if (names == nullptr)
    {
        return Physics::c_allLayers;
    }
    const Physics::CollisionLayers onlyDefault;
    const Physics::CollisionLayers& layers = context.physics.layers != nullptr ? *context.physics.layers : onlyDefault;
    std::uint32_t mask = 0;
    for (const std::string& name : *names)
    {
        const std::optional<Physics::CollisionLayer> layer = layers.find(name);
        if (!layer)
        {
            return fail(ErrorCode::NotFound, std::format("the project has no collision layer '{}'", name));
        }
        mask |= 1U << *layer;
    }
    return mask;
}

/// @brief What a 3D query skips, from its `ignore` and `layers` arguments.
Result<Physics::QueryFilter> filterOf(const ApiContext& context, const ScriptValue& ignore, const ScriptValue& layers)
{
    const Result<std::uint32_t> mask = layerMaskOf(context, layers);
    if (!mask)
    {
        return Unexpected<Error>{mask.error()};
    }
    Physics::QueryFilter filter{};
    filter.layerMask = *mask;
    const auto* skipped = std::get_if<ScriptEntity>(&ignore);
    if (skipped != nullptr && context.physics.scene != nullptr)
    {
        if (const std::optional<Physics::BodyId> body = context.physics.scene->bodyOf(skipped->entity))
        {
            filter.ignore = *body;
        }
    }
    return filter;
}

/// @brief What a 2D query skips, from its `ignore` and `layers` arguments.
Result<Physics2D::QueryFilter> filterOf2D(const ApiContext& context, const ScriptValue& ignore,
                                          const ScriptValue& layers)
{
    const Result<std::uint32_t> mask = layerMaskOf(context, layers);
    if (!mask)
    {
        return Unexpected<Error>{mask.error()};
    }
    Physics2D::QueryFilter filter{};
    filter.layerMask = *mask;
    const auto* skipped = std::get_if<ScriptEntity>(&ignore);
    if (skipped != nullptr && context.physics.scene2D != nullptr)
    {
        if (const std::optional<Physics2D::BodyId> body = context.physics.scene2D->bodyOf(skipped->entity))
        {
            filter.ignore = *body;
        }
    }
    return filter;
}

/// @brief A radius argument, checked.
Result<float> radiusArgument(const ScriptValue& value)
{
    const auto radius = static_cast<float>(std::get<double>(value));
    if (!std::isfinite(radius) || radius <= 0.0F)
    {
        return fail(ErrorCode::InvalidArgument, "radius must be a finite number > 0");
    }
    return radius;
}

/// @brief Half a box's size, from the full size scripts give.
Result<Math::Vec3> halfSizeArgument(const ScriptValue& value, bool planar)
{
    const Result<Math::Vec3> size = vectorArgument(value, "size", planar);
    if (!size)
    {
        return Unexpected<Error>{size.error()};
    }
    if (size->x <= 0.0F || size->y <= 0.0F || (!planar && size->z <= 0.0F))
    {
        return fail(ErrorCode::InvalidArgument, "size must be above 0 along each axis");
    }
    return Math::Vec3{size->x * 0.5F, size->y * 0.5F, size->z * 0.5F};
}

/// @brief An angle in degrees as radians, checked.
Result<float> angleArgument(const ScriptValue& value)
{
    const auto degrees = static_cast<float>(std::get<double>(value));
    if (!std::isfinite(degrees))
    {
        return fail(ErrorCode::InvalidArgument, "angle must be finite");
    }
    return Math::toRadians(degrees);
}

Result<ScriptValue> physicsRaycast(ApiContext& context, Arguments arguments)
{
    const Result<Math::Vec3> origin = vectorArgument(arguments[0], "origin", false);
    if (!origin)
    {
        return Unexpected<Error>{origin.error()};
    }
    const Result<Travel> travel = travelArguments(arguments[1], arguments[2], false);
    if (!travel)
    {
        return Unexpected<Error>{travel.error()};
    }
    const Result<Physics::QueryFilter> filter = filterOf(context, arguments[3], arguments[4]);
    if (!filter)
    {
        return Unexpected<Error>{filter.error()};
    }
    if (context.physics.world == nullptr)
    {
        return ScriptValue{}; // no 3D physics: nothing to hit
    }
    const Math::Vec3& d = travel->direction;
    const std::optional<Physics::RayHit> hit = context.physics.world->castRay(
        *origin, {d.x * travel->distance, d.y * travel->distance, d.z * travel->distance}, *filter);
    if (!hit)
    {
        return ScriptValue{};
    }
    return hitRecord(entityOfBody(context, hit->userData), hit->point, hit->normal, hit->fraction * travel->distance);
}

/// @brief Moves a shape from a point and says what it touches first: the 3D sweeps.
/// @param rest `(direction, distance, ignore, layers)`.
Result<ScriptValue> sweep(const ApiContext& context, const Physics::ShapeDesc& shape, const ScriptValue& originValue,
                          const Math::Quat& rotation, Arguments rest)
{
    const Result<Math::Vec3> origin = vectorArgument(originValue, "origin", false);
    if (!origin)
    {
        return Unexpected<Error>{origin.error()};
    }
    const Result<Travel> travel = travelArguments(rest[0], rest[1], false);
    if (!travel)
    {
        return Unexpected<Error>{travel.error()};
    }
    const Result<Physics::QueryFilter> filter = filterOf(context, rest[2], rest[3]);
    if (!filter)
    {
        return Unexpected<Error>{filter.error()};
    }
    if (context.physics.world == nullptr)
    {
        return ScriptValue{};
    }
    const Math::Vec3& d = travel->direction;
    const Result<std::optional<Physics::ShapeHit>> hit = context.physics.world->castShape(
        shape, *origin, rotation, {d.x * travel->distance, d.y * travel->distance, d.z * travel->distance}, *filter);
    if (!hit)
    {
        return Unexpected<Error>{hit.error()};
    }
    if (!*hit)
    {
        return ScriptValue{};
    }
    const Physics::ShapeHit& found = **hit;
    return hitRecord(entityOfBody(context, found.userData), found.point, found.normal,
                     found.fraction * travel->distance);
}

Result<ScriptValue> physicsSweepSphere(ApiContext& context, Arguments arguments)
{
    const Result<float> radius = radiusArgument(arguments[1]);
    if (!radius)
    {
        return Unexpected<Error>{radius.error()};
    }
    return sweep(context, Physics::SphereShape{.radius = *radius}, arguments[0], Math::Quat{}, arguments.subspan(2));
}

Result<ScriptValue> physicsSweepBox(ApiContext& context, Arguments arguments)
{
    const Result<Math::Vec3> half = halfSizeArgument(arguments[1], false);
    const Result<Math::Vec3> degrees = vectorArgument(arguments[2], "rotation", false);
    if (!half || !degrees)
    {
        return Unexpected<Error>{!half ? half.error() : degrees.error()};
    }
    return sweep(context, Physics::BoxShape{.halfExtents = *half}, arguments[0], rotationOf(*degrees),
                 arguments.subspan(3));
}

/// @brief The entities a shape touches where it stands: the 3D overlaps.
/// @param rest `(ignore, layers)`.
Result<ScriptValue> overlapping(const ApiContext& context, const Physics::ShapeDesc& shape,
                                const ScriptValue& centerValue, const Math::Quat& rotation, Arguments rest)
{
    const Result<Math::Vec3> center = vectorArgument(centerValue, "center", false);
    if (!center)
    {
        return Unexpected<Error>{center.error()};
    }
    const Result<Physics::QueryFilter> filter = filterOf(context, rest[0], rest[1]);
    if (!filter)
    {
        return Unexpected<Error>{filter.error()};
    }
    if (context.physics.world == nullptr)
    {
        return std::vector<ScriptEntity>{};
    }
    const Result<std::vector<Physics::BodyId>> bodies =
        context.physics.world->overlap(shape, *center, rotation, *filter);
    if (!bodies)
    {
        return Unexpected<Error>{bodies.error()};
    }
    return entitiesOf(context, *bodies, *context.physics.world);
}

Result<ScriptValue> physicsOverlapSphere(ApiContext& context, Arguments arguments)
{
    const Result<float> radius = radiusArgument(arguments[1]);
    if (!radius)
    {
        return Unexpected<Error>{radius.error()};
    }
    return overlapping(context, Physics::SphereShape{.radius = *radius}, arguments[0], Math::Quat{},
                       arguments.subspan(2));
}

Result<ScriptValue> physicsOverlapBox(ApiContext& context, Arguments arguments)
{
    const Result<Math::Vec3> half = halfSizeArgument(arguments[1], false);
    const Result<Math::Vec3> degrees = vectorArgument(arguments[2], "rotation", false);
    if (!half || !degrees)
    {
        return Unexpected<Error>{!half ? half.error() : degrees.error()};
    }
    return overlapping(context, Physics::BoxShape{.halfExtents = *half}, arguments[0], rotationOf(*degrees),
                       arguments.subspan(3));
}

Result<ScriptValue> physicsRaycast2D(ApiContext& context, Arguments arguments)
{
    const Result<Math::Vec3> origin = vectorArgument(arguments[0], "origin", true);
    if (!origin)
    {
        return Unexpected<Error>{origin.error()};
    }
    const Result<Travel> travel = travelArguments(arguments[1], arguments[2], true);
    if (!travel)
    {
        return Unexpected<Error>{travel.error()};
    }
    const Result<Physics2D::QueryFilter> filter = filterOf2D(context, arguments[3], arguments[4]);
    if (!filter)
    {
        return Unexpected<Error>{filter.error()};
    }
    if (context.physics.world2D == nullptr)
    {
        return ScriptValue{};
    }
    const std::optional<Physics2D::RayHit> hit = context.physics.world2D->castRay(
        {origin->x, origin->y}, {travel->direction.x * travel->distance, travel->direction.y * travel->distance},
        *filter);
    if (!hit)
    {
        return ScriptValue{};
    }
    return hitRecord(entityOfBody(context, hit->userData), {hit->point.x, hit->point.y, 0.0F},
                     {hit->normal.x, hit->normal.y, 0.0F}, hit->fraction * travel->distance);
}

/// @brief The 2D sweeps, as sweep().
/// @param angle Radians, counter-clockwise.
/// @param rest  `(direction, distance, ignore, layers)`.
Result<ScriptValue> sweep2D(const ApiContext& context, const Physics2D::ShapeDesc& shape,
                            const ScriptValue& originValue, float angle, Arguments rest)
{
    const Result<Math::Vec3> origin = vectorArgument(originValue, "origin", true);
    if (!origin)
    {
        return Unexpected<Error>{origin.error()};
    }
    const Result<Travel> travel = travelArguments(rest[0], rest[1], true);
    if (!travel)
    {
        return Unexpected<Error>{travel.error()};
    }
    const Result<Physics2D::QueryFilter> filter = filterOf2D(context, rest[2], rest[3]);
    if (!filter)
    {
        return Unexpected<Error>{filter.error()};
    }
    if (context.physics.world2D == nullptr)
    {
        return ScriptValue{};
    }
    const Result<std::optional<Physics2D::ShapeHit>> hit = context.physics.world2D->castShape(
        shape, {origin->x, origin->y}, angle,
        {travel->direction.x * travel->distance, travel->direction.y * travel->distance}, *filter);
    if (!hit)
    {
        return Unexpected<Error>{hit.error()};
    }
    if (!*hit)
    {
        return ScriptValue{};
    }
    const Physics2D::ShapeHit& found = **hit;
    return hitRecord(entityOfBody(context, found.userData), {found.point.x, found.point.y, 0.0F},
                     {found.normal.x, found.normal.y, 0.0F}, found.fraction * travel->distance);
}

Result<ScriptValue> physicsSweepCircle(ApiContext& context, Arguments arguments)
{
    const Result<float> radius = radiusArgument(arguments[1]);
    if (!radius)
    {
        return Unexpected<Error>{radius.error()};
    }
    return sweep2D(context, Physics2D::CircleShape{.radius = *radius}, arguments[0], 0.0F, arguments.subspan(2));
}

Result<ScriptValue> physicsSweepBox2D(ApiContext& context, Arguments arguments)
{
    const Result<Math::Vec3> half = halfSizeArgument(arguments[1], true);
    const Result<float> angle = angleArgument(arguments[2]);
    if (!half || !angle)
    {
        return Unexpected<Error>{!half ? half.error() : angle.error()};
    }
    return sweep2D(context, Physics2D::BoxShape{.halfExtents = {half->x, half->y}}, arguments[0], *angle,
                   arguments.subspan(3));
}

/// @brief The 2D overlaps, as overlapping().
/// @param angle Radians, counter-clockwise.
/// @param rest  `(ignore, layers)`.
Result<ScriptValue> overlapping2D(const ApiContext& context, const Physics2D::ShapeDesc& shape,
                                  const ScriptValue& centerValue, float angle, Arguments rest)
{
    const Result<Math::Vec3> center = vectorArgument(centerValue, "center", true);
    if (!center)
    {
        return Unexpected<Error>{center.error()};
    }
    const Result<Physics2D::QueryFilter> filter = filterOf2D(context, rest[0], rest[1]);
    if (!filter)
    {
        return Unexpected<Error>{filter.error()};
    }
    if (context.physics.world2D == nullptr)
    {
        return std::vector<ScriptEntity>{};
    }
    const Result<std::vector<Physics2D::BodyId>> bodies =
        context.physics.world2D->overlap(shape, {center->x, center->y}, angle, *filter);
    if (!bodies)
    {
        return Unexpected<Error>{bodies.error()};
    }
    return entitiesOf(context, *bodies, *context.physics.world2D);
}

Result<ScriptValue> physicsOverlapCircle(ApiContext& context, Arguments arguments)
{
    const Result<float> radius = radiusArgument(arguments[1]);
    if (!radius)
    {
        return Unexpected<Error>{radius.error()};
    }
    return overlapping2D(context, Physics2D::CircleShape{.radius = *radius}, arguments[0], 0.0F, arguments.subspan(2));
}

Result<ScriptValue> physicsOverlapBox2D(ApiContext& context, Arguments arguments)
{
    const Result<Math::Vec3> half = halfSizeArgument(arguments[1], true);
    const Result<float> angle = angleArgument(arguments[2]);
    if (!half || !angle)
    {
        return Unexpected<Error>{!half ? half.error() : angle.error()};
    }
    return overlapping2D(context, Physics2D::BoxShape{.halfExtents = {half->x, half->y}}, arguments[0], *angle,
                         arguments.subspan(3));
}

// ---- audio -------------------------------------------------------------------------------------------------------

/// @brief An optional number argument (nil: `fallback`).
float numberOr(const ScriptValue& value, float fallback)
{
    if (const auto* whole = std::get_if<std::int64_t>(&value)) // what "8" is in Lua, where "8.0" is a double
    {
        return static_cast<float>(*whole);
    }
    const double* number = std::get_if<double>(&value);
    return number != nullptr ? static_cast<float>(*number) : fallback;
}

/// @brief A voice id from a script (ids are positive; anything else names no voice).
Audio::VoiceId voiceOf(const ScriptValue& value)
{
    const std::int64_t id = std::get<std::int64_t>(value);
    return Audio::VoiceId{.value = id > 0 ? static_cast<std::uint64_t>(id) : 0U};
}

/// @brief A voice id for a script.
std::int64_t voiceValue(Audio::VoiceId voice)
{
    return static_cast<std::int64_t>(voice.value);
}

/// @brief A bus by name: "music", "effects", "ui" (or "master" where `master` is allowed).
Result<Audio::Bus> busNamed(std::string_view name, bool master)
{
    const std::optional<Audio::Bus> bus = Audio::busFromName(name);
    if (!bus || (!master && *bus == Audio::Bus::Master))
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("unknown bus \"{}\": expected {}\"music\", \"effects\", \"ui\" or \"voice\"", name,
                                master ? "\"master\", " : ""));
    }
    return *bus;
}

/// @brief A number among a record's options.
Result<float> numberOption(const ScriptField& field)
{
    if (const auto* real = std::get_if<double>(&field.value))
    {
        return static_cast<float>(*real);
    }
    if (const auto* whole = std::get_if<std::int64_t>(&field.value))
    {
        return static_cast<float>(*whole);
    }
    return fail(ErrorCode::InvalidArgument, std::format("option {} must be a number", field.name));
}

/// @brief What audio.play's options give: how the voice plays, and its random variations. Plain data.
struct PlayOptions
{
    Audio::PlayDesc desc;         ///< How it plays.
    float volumeVariation = 0.0F; ///< 0..1.
    float pitchVariation = 0.0F;  ///< 0..1.
};

/// @brief audio.play's options, read from a record: bus, volume, pitch, loop, position or at (spatial), minDistance,
///        maxDistance, rolloff, fadeIn, volumeVariation, pitchVariation. Unknown names are refused, so a typo doesn't
///        go unnoticed.
Result<PlayOptions> playOptions(const ApiContext& context, const ScriptValue& value)
{
    PlayOptions options;
    Audio::PlayDesc& desc = options.desc;
    const auto* record = std::get_if<ScriptRecord>(&value);
    if (record == nullptr)
    {
        return options;
    }
    for (const ScriptField& field : record->fields)
    {
        const std::string_view name = field.name;
        if (name == "bus")
        {
            const auto* text = std::get_if<std::string>(&field.value);
            Result<Audio::Bus> bus =
                text != nullptr ? busNamed(*text, false)
                                : Result<Audio::Bus>{fail(ErrorCode::InvalidArgument, "option bus must be a name")};
            if (!bus)
            {
                return Unexpected<Error>{bus.error()};
            }
            desc.bus = *bus;
        }
        else if (name == "loop")
        {
            const auto* flag = std::get_if<bool>(&field.value);
            if (flag == nullptr)
            {
                return fail(ErrorCode::InvalidArgument, "option loop must be true or false");
            }
            desc.loop = *flag;
        }
        else if (name == "position")
        {
            if (!std::holds_alternative<std::vector<double>>(field.value))
            {
                return fail(ErrorCode::InvalidArgument, "option position must be a list of 3 numbers");
            }
            Result<Math::Vec3> position = vectorArgument(field.value, "option position", false);
            if (!position)
            {
                return Unexpected<Error>{position.error()};
            }
            desc.spatial = true;
            desc.position = *position;
        }
        else if (name == "at")
        {
            if (!std::holds_alternative<ScriptEntity>(field.value))
            {
                return fail(ErrorCode::InvalidArgument, "option at must be an entity");
            }
            Result<entt::entity> entity = liveEntity(context, field.value);
            if (!entity)
            {
                return Unexpected<Error>{entity.error()};
            }
            const auto* world = context.scene.registry().try_get<Scene::WorldTransform>(*entity);
            desc.spatial = true;
            desc.position =
                world != nullptr ? Math::Vec3{world->matrix._41, world->matrix._42, world->matrix._43} : Math::Vec3{};
        }
        else
        {
            float* target = name == "volume"            ? &desc.volume
                            : name == "pitch"           ? &desc.pitch
                            : name == "minDistance"     ? &desc.minDistance
                            : name == "maxDistance"     ? &desc.maxDistance
                            : name == "rolloff"         ? &desc.rolloff
                            : name == "fadeIn"          ? &desc.fadeInSeconds
                            : name == "volumeVariation" ? &options.volumeVariation
                            : name == "pitchVariation"  ? &options.pitchVariation
                                                        : nullptr;
            if (target == nullptr)
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("unknown option \"{}\" (bus, volume, pitch, loop, position, at, minDistance, "
                                        "maxDistance, rolloff, fadeIn, volumeVariation, pitchVariation)",
                                        name));
            }
            Result<float> read = numberOption(field);
            if (!read)
            {
                return Unexpected<Error>{read.error()};
            }
            *target = *read;
        }
    }
    return options;
}

Result<ScriptValue> entityPlaySound(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (context.audio.scene == nullptr)
    {
        return std::int64_t{0}; // no sound in this game: nothing plays
    }
    if (!context.scene.registry().all_of<Audio::AudioSource>(entity))
    {
        return fail(ErrorCode::NotFound, "the entity has no AudioSource");
    }
    Result<Audio::VoiceId> voice = context.audio.scene->play(entity, numberOr(arguments[1], 0.0F));
    if (!voice)
    {
        return Unexpected<Error>{voice.error()};
    }
    return voiceValue(*voice);
}

Result<ScriptValue> entityStopSound(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (context.audio.scene != nullptr)
    {
        context.audio.scene->stop(entity, numberOr(arguments[1], 0.0F));
    }
    return ScriptValue{};
}

Result<ScriptValue> entityIsPlayingSound(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    return context.audio.scene != nullptr && context.audio.scene->isPlaying(entity);
}

// ---- behaviour trees ---------------------------------------------------------------------------------------------

/// @brief What runs the trees, or why nothing does.
Result<Ai::AiScene*> aiOf(const ApiContext& context)
{
    if (context.ai == nullptr)
    {
        return fail(ErrorCode::Unsupported, "nothing runs behaviour trees here");
    }
    return context.ai;
}

Result<ScriptValue> entityBlackboard(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const Result<Ai::AiScene*> ai = aiOf(context);
    return ai ? (*ai)->blackboardValue(entity, std::get<std::string>(arguments[1]))
              : Result<ScriptValue>{Unexpected<Error>{ai.error()}};
}

Result<ScriptValue> entitySetBlackboard(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const Result<Ai::AiScene*> ai = aiOf(context);
    const Result<void> written =
        ai ? (*ai)->setBlackboardValue(entity, std::get<std::string>(arguments[1]), arguments[2])
           : Result<void>{Unexpected<Error>{ai.error()}};
    return written ? Result<ScriptValue>{ScriptValue{}} : Result<ScriptValue>{Unexpected<Error>{written.error()}};
}

Result<ScriptValue> entityRestartBehavior(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const Result<Ai::AiScene*> ai = aiOf(context);
    const Result<void> restarted = ai ? (*ai)->restart(entity) : Result<void>{Unexpected<Error>{ai.error()}};
    return restarted ? Result<ScriptValue>{ScriptValue{}} : Result<ScriptValue>{Unexpected<Error>{restarted.error()}};
}

// ---- navigation --------------------------------------------------------------------------------------------------

/// @brief What finds ways, its mesh made if it wasn't yet, or why nothing does.
Result<Navigation::NavigationScene*> navigationOf(const ApiContext& context)
{
    if (context.navigation == nullptr)
    {
        return fail(ErrorCode::Unsupported, "nothing finds ways here");
    }
    const Result<void> ready = context.navigation->prepare();
    return ready ? Result<Navigation::NavigationScene*>{context.navigation}
                 : Result<Navigation::NavigationScene*>{Unexpected<Error>{ready.error()}};
}

/// @brief How an order to go somewhere stands, as behaviour tree actions answer.
std::string_view moveResult(Navigation::NavMoveStatus status)
{
    switch (status)
    {
        case Navigation::NavMoveStatus::Moving:
            return "running";
        case Navigation::NavMoveStatus::Arrived:
            return "success";
        case Navigation::NavMoveStatus::Idle:
        case Navigation::NavMoveStatus::Failed:
            break;
    }
    return "failure";
}

Result<ScriptValue> entityMoveTo(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const bool planar = Scene::is2D(context.scene);
    if (!planar && !std::holds_alternative<double>(arguments[3]))
    {
        return fail(ErrorCode::InvalidArgument, "a 3D scene needs x, y and z");
    }
    const Math::Vec3 target{
        static_cast<float>(std::get<double>(arguments[1])), static_cast<float>(std::get<double>(arguments[2])),
        static_cast<float>(std::holds_alternative<double>(arguments[3]) ? std::get<double>(arguments[3]) : 0.0)};
    if (!std::isfinite(target.x) || !std::isfinite(target.y) || !std::isfinite(target.z))
    {
        return fail(ErrorCode::InvalidArgument, "the place must be finite");
    }
    const Result<Navigation::NavigationScene*> navigation = navigationOf(context);
    if (!navigation)
    {
        return Unexpected<Error>{navigation.error()};
    }
    const Result<Navigation::NavMoveStatus> status = (*navigation)->moveTo(entity, target);
    return status ? Result<ScriptValue>{std::string{moveResult(*status)}}
                  : Result<ScriptValue>{Unexpected<Error>{status.error()}};
}

Result<ScriptValue> entityStopMoving(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (context.navigation != nullptr)
    {
        context.navigation->stopMoving(entity);
    }
    return ScriptValue{};
}

Result<ScriptValue> entityIsMoving(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    return context.navigation != nullptr && context.navigation->status(entity) == Navigation::NavMoveStatus::Moving;
}

Result<ScriptValue> navigationFindPath(ApiContext& context, Arguments arguments)
{
    const bool planar = Scene::is2D(context.scene);
    const Result<Math::Vec3> from = vectorArgument(arguments[0], "from", planar);
    const Result<Math::Vec3> to = vectorArgument(arguments[1], "to", planar);
    if (!from || !to)
    {
        return Unexpected<Error>{!from ? from.error() : to.error()};
    }
    const Result<Navigation::NavigationScene*> navigation = navigationOf(context);
    if (!navigation)
    {
        return Unexpected<Error>{navigation.error()};
    }
    const Result<Navigation::NavPath> path = (*navigation)->findPath(*from, *to);
    if (!path)
    {
        return ScriptValue{}; // nowhere to stand at one end: no way, not a mistake
    }
    std::vector<double> points;
    for (const Navigation::NavPathPoint& point : path->points)
    {
        const std::vector<double> numbers = numbersOf(point.position);
        points.insert(points.end(), numbers.begin(), numbers.end());
    }
    return ScriptRecord{{{"points", std::move(points)},
                         {"complete", path->complete},
                         {"length", Scene::Detail::floatToDouble(path->length)}}};
}

Result<ScriptValue> navigationNearestPoint(ApiContext& context, Arguments arguments)
{
    const Result<Math::Vec3> position = vectorArgument(arguments[0], "position", Scene::is2D(context.scene));
    if (!position)
    {
        return Unexpected<Error>{position.error()};
    }
    const double reach = std::holds_alternative<double>(arguments[1]) ? std::get<double>(arguments[1]) : 0.0;
    if (!std::isfinite(reach) || reach < 0.0)
    {
        return fail(ErrorCode::InvalidArgument, "distance must be a finite number ≥ 0");
    }
    const Result<Navigation::NavigationScene*> navigation = navigationOf(context);
    if (!navigation)
    {
        return Unexpected<Error>{navigation.error()};
    }
    const std::optional<Math::Vec3> point = (*navigation)->nearestPoint(*position, static_cast<float>(reach));
    return point ? ScriptValue{numbersOf(*point)} : ScriptValue{};
}

Result<ScriptValue> navigationRaycast(ApiContext& context, Arguments arguments)
{
    const bool planar = Scene::is2D(context.scene);
    const Result<Math::Vec3> from = vectorArgument(arguments[0], "from", planar);
    const Result<Math::Vec3> to = vectorArgument(arguments[1], "to", planar);
    if (!from || !to)
    {
        return Unexpected<Error>{!from ? from.error() : to.error()};
    }
    const Result<Navigation::NavigationScene*> navigation = navigationOf(context);
    if (!navigation)
    {
        return Unexpected<Error>{navigation.error()};
    }
    const Result<Navigation::NavRaycast> ray = (*navigation)->raycast(*from, *to);
    if (!ray || !ray->hit)
    {
        return ScriptValue{};
    }
    return ScriptRecord{{{"point", numbersOf(ray->position)}, {"normal", numbersOf(ray->normal)}}};
}

Result<ScriptValue> navigationRandomPoint(ApiContext& context, Arguments arguments)
{
    const Result<Math::Vec3> around = vectorArgument(arguments[0], "around", Scene::is2D(context.scene));
    if (!around)
    {
        return Unexpected<Error>{around.error()};
    }
    const double radius = std::get<double>(arguments[1]);
    if (!std::isfinite(radius) || radius <= 0.0)
    {
        return fail(ErrorCode::InvalidArgument, "radius must be a finite number > 0");
    }
    const Result<Navigation::NavigationScene*> navigation = navigationOf(context);
    if (!navigation)
    {
        return Unexpected<Error>{navigation.error()};
    }
    const std::optional<Math::Vec3> point = (*navigation)->randomPoint(*around, static_cast<float>(radius));
    return point ? ScriptValue{numbersOf(*point)} : ScriptValue{};
}

// ---- flight (#370) ------------------------------------------------------------------------------------------------

/// @brief An entity's FlightAgent, or why it can't fly.
Result<Navigation::FlightAgent*> flightAgentOf(ApiContext& context, entt::entity entity)
{
    if (context.flight == nullptr)
    {
        return fail(ErrorCode::Unsupported, "nothing flies here");
    }
    if (Scene::is2D(context.scene))
    {
        return fail(ErrorCode::Unsupported, "FlightAgents fly in 3D scenes only");
    }
    auto* agent = context.scene.registry().try_get<Navigation::FlightAgent>(entity);
    return agent != nullptr ? Result<Navigation::FlightAgent*>{agent}
                            : fail(ErrorCode::InvalidArgument, "the entity has no FlightAgent");
}

/// @brief How an entity's flight order stands, as behaviour tree actions answer.
ScriptValue flightResult(const ApiContext& context, entt::entity entity)
{
    switch (context.flight->status(entity))
    {
        case Navigation::FlightStatus::Flying:
            return std::string{"running"};
        case Navigation::FlightStatus::Arrived:
            return std::string{"success"};
        case Navigation::FlightStatus::Idle:
            break;
    }
    return std::string{"failure"};
}

Result<ScriptValue> entityFlyTo(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const Result<Navigation::FlightAgent*> agent = flightAgentOf(context, entity);
    if (!agent)
    {
        return Unexpected<Error>{agent.error()};
    }
    const Math::Vec3 place{static_cast<float>(std::get<double>(arguments[1])),
                           static_cast<float>(std::get<double>(arguments[2])),
                           static_cast<float>(std::get<double>(arguments[3]))};
    if (!std::isfinite(place.x) || !std::isfinite(place.y) || !std::isfinite(place.z))
    {
        return fail(ErrorCode::InvalidArgument, "the place must be finite");
    }
    (*agent)->order = Navigation::FlightOrder::GoTo;
    (*agent)->destination = place;
    return flightResult(context, entity);
}

/// @brief Gives an order about another entity, and the distance from it if there is one.
Result<ScriptValue> flightOrder(ApiContext& context, Arguments arguments, Navigation::FlightOrder order)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    MEOW2_ENTITY_OR_FAIL(target, arguments[1]);
    const Result<Navigation::FlightAgent*> agent = flightAgentOf(context, entity);
    if (!agent)
    {
        return Unexpected<Error>{agent.error()};
    }
    if (target == entity)
    {
        return fail(ErrorCode::InvalidArgument, "the other entity must be another one");
    }
    if (const auto* distance = std::get_if<double>(&arguments[2]))
    {
        if (!std::isfinite(*distance) || *distance < 0.0)
        {
            return fail(ErrorCode::InvalidArgument, "distance must be a finite number ≥ 0");
        }
        (*agent)->distance = static_cast<float>(*distance);
    }
    (*agent)->order = order;
    (*agent)->target = target;
    return flightResult(context, entity);
}

Result<ScriptValue> entityChase(ApiContext& context, Arguments arguments)
{
    return flightOrder(context, arguments, Navigation::FlightOrder::Chase);
}

Result<ScriptValue> entityFlee(ApiContext& context, Arguments arguments)
{
    return flightOrder(context, arguments, Navigation::FlightOrder::Flee);
}

Result<ScriptValue> entityOrbit(ApiContext& context, Arguments arguments)
{
    return flightOrder(context, arguments, Navigation::FlightOrder::Orbit);
}

Result<ScriptValue> entityFollow(ApiContext& context, Arguments arguments)
{
    std::optional<Math::Vec3> offset;
    if (std::holds_alternative<std::vector<double>>(arguments[2]))
    {
        const Result<Math::Vec3> given = vectorArgument(arguments[2], "offset", false);
        if (!given)
        {
            return Unexpected<Error>{given.error()};
        }
        offset = *given;
    }
    const std::array<ScriptValue, 3> order{arguments[0], arguments[1], ScriptValue{}};
    Result<ScriptValue> given = flightOrder(context, order, Navigation::FlightOrder::Follow);
    if (given && offset)
    {
        const entt::entity entity = std::get<ScriptEntity>(arguments[0]).entity;
        context.scene.registry().get<Navigation::FlightAgent>(entity).offset = *offset;
    }
    return given;
}

Result<ScriptValue> entityStopFlying(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (auto* agent = context.scene.registry().try_get<Navigation::FlightAgent>(entity))
    {
        agent->order = Navigation::FlightOrder::None;
    }
    return ScriptValue{};
}

Result<ScriptValue> entityIsFlying(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    return context.flight != nullptr && context.flight->status(entity) == Navigation::FlightStatus::Flying;
}

Result<ScriptValue> entityFlightVelocity(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const Result<Navigation::FlightAgent*> agent = flightAgentOf(context, entity);
    if (!agent)
    {
        return Unexpected<Error>{agent.error()};
    }
    return numbersOf(context.flight->velocity(entity));
}

Result<ScriptValue> entitySetFlightVelocity(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const Result<Navigation::FlightAgent*> agent = flightAgentOf(context, entity);
    if (!agent)
    {
        return Unexpected<Error>{agent.error()};
    }
    const Result<Math::Vec3> velocity = vectorArgument(arguments[1], "velocity", false);
    if (!velocity)
    {
        return Unexpected<Error>{velocity.error()};
    }
    const Result<void> set = context.flight->setVelocity(entity, *velocity);
    return set ? Result<ScriptValue>{ScriptValue{}} : Result<ScriptValue>{Unexpected<Error>{set.error()}};
}

// ---- animation ---------------------------------------------------------------------------------------------------

/// @brief Fails when an entity can't play animations here.
Result<void> needAnimator(const ApiContext& context, entt::entity entity)
{
    if (context.animation.system == nullptr || context.animation.library == nullptr)
    {
        return fail(ErrorCode::Unsupported, "nothing plays animations here");
    }
    if (!context.scene.registry().all_of<Animation::Animator>(entity))
    {
        return fail(ErrorCode::NotFound, "the entity has no Animator");
    }
    return {};
}

/// @brief The animation a script names: an animation asset's ID, or a name in the file, first of the entity's model.
Result<AssetId> animationNamed(const ApiContext& context, entt::entity entity, const std::string& name)
{
    if (const Result<Uuid> id = Uuid::parse(name); id && id->kind() == IdKind::Asset)
    {
        return AssetId{*id};
    }
    return context.animation.library->findClip(name, context.animation.system->rigOf(entity).get());
}

/// @brief Refuses effect functions outside a running game.
Result<void> needEffects(const ApiContext& context)
{
    return context.effects != nullptr ? Result<void>{} : fail(ErrorCode::Unsupported, "effects need a running game");
}

constexpr std::string_view c_noEffects = "it has no ParticleEmitter, Trail or Beam, and neither has anything under it";

Result<ScriptValue> entityPlayEffect(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needEffects(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    if (!context.effects->play(context.scene, entity))
    {
        return fail(ErrorCode::NotFound, std::string{c_noEffects});
    }
    return ScriptValue{};
}

Result<ScriptValue> entityStopEffect(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needEffects(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    if (!context.effects->stop(context.scene, entity))
    {
        return fail(ErrorCode::NotFound, std::string{c_noEffects});
    }
    return ScriptValue{};
}

Result<ScriptValue> entityIsPlayingEffect(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needEffects(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    return context.effects->isPlaying(context.scene, entity);
}

Result<ScriptValue> entityEmitParticles(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needEffects(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    const float count = numberOr(arguments[1], 0.0F);
    if (!(count >= 1.0F && count <= 100'000.0F))
    {
        return fail(ErrorCode::InvalidArgument, "count must be 1 to 100000");
    }
    if (!context.effects->emitParticles(context.scene, entity, static_cast<std::uint32_t>(count)))
    {
        return fail(ErrorCode::NotFound, "it has no ParticleEmitter, and neither has anything under it");
    }
    return ScriptValue{};
}

/// @brief entity:playAnimation's options, read from a record: fade, speed, loop, restart, returnToBlend.
Result<Animation::PlayOptions> animationOptions(const ScriptValue& value)
{
    Animation::PlayOptions options;
    const auto* record = std::get_if<ScriptRecord>(&value);
    if (record == nullptr)
    {
        return options;
    }
    for (const auto& [name, field] : record->fields)
    {
        if (name == "fade" || name == "speed")
        {
            const auto* whole = std::get_if<std::int64_t>(&field);
            const auto* number = std::get_if<double>(&field);
            const double read = whole != nullptr ? static_cast<double>(*whole) : (number != nullptr ? *number : 0.0);
            if ((whole == nullptr && number == nullptr) || !std::isfinite(read) || (name == "fade" && read < 0.0))
            {
                return fail(ErrorCode::InvalidArgument, name == "fade" ? "option fade must be seconds, 0 or more"
                                                                       : "option speed must be a number");
            }
            if (name == "fade")
            {
                options.fade = static_cast<float>(read);
            }
            else
            {
                options.speed = static_cast<float>(read);
            }
            continue;
        }
        bool* flag = name == "loop"            ? &options.loop
                     : name == "restart"       ? &options.restart
                     : name == "returnToBlend" ? &options.returnToBlend
                                               : nullptr;
        if (flag == nullptr)
        {
            return fail(ErrorCode::InvalidArgument, std::format("no option \"{}\"", name));
        }
        const auto* set = std::get_if<bool>(&field);
        if (set == nullptr)
        {
            return fail(ErrorCode::InvalidArgument, std::format("option {} must be true or false", name));
        }
        *flag = *set;
    }
    return options;
}

Result<ScriptValue> entityPlayAnimation(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needAnimator(context, entity); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    const Result<AssetId> animation = animationNamed(context, entity, std::get<std::string>(arguments[1]));
    if (!animation)
    {
        return Unexpected<Error>{animation.error()};
    }
    const Result<Animation::PlayOptions> options = animationOptions(arguments[2]);
    if (!options)
    {
        return Unexpected<Error>{options.error()};
    }
    context.animation.system->play(entity, *animation, *options);
    return ScriptValue{};
}

Result<ScriptValue> entityStopAnimation(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needAnimator(context, entity); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    const auto* fade = std::get_if<double>(&arguments[1]);
    if (fade != nullptr && !(*fade >= 0.0))
    {
        return fail(ErrorCode::InvalidArgument, "fade must be 0 or more");
    }
    context.animation.system->stop(entity, fade != nullptr ? std::optional{static_cast<float>(*fade)} : std::nullopt);
    return ScriptValue{};
}

Result<ScriptValue> entityIsPlayingAnimation(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needAnimator(context, entity); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    const auto& animator = context.scene.registry().get<Animation::Animator>(entity);
    const auto* name = std::get_if<std::string>(&arguments[1]);
    if (!animator.playing || !animator.animation.isValid() || name == nullptr)
    {
        return animator.playing && animator.animation.isValid();
    }
    const Result<AssetId> animation = animationNamed(context, entity, *name);
    if (!animation)
    {
        return Unexpected<Error>{animation.error()};
    }
    return *animation == animator.animation;
}

Result<ScriptValue> entityAnimationLength(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needAnimator(context, entity); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    const Result<AssetId> animation = animationNamed(context, entity, std::get<std::string>(arguments[1]));
    if (!animation)
    {
        return Unexpected<Error>{animation.error()};
    }
    const std::shared_ptr<const Animation::Clip> clip = context.animation.library->clip(*animation);
    if (clip == nullptr)
    {
        return fail(ErrorCode::NotFound, "the animation isn't loaded");
    }
    return static_cast<double>(clip->duration);
}

Result<ScriptValue> entitySetAnimationBlend(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    auto* blend = context.scene.registry().try_get<Animation::AnimationBlend>(entity);
    if (blend == nullptr)
    {
        return fail(ErrorCode::NotFound, "the entity has no AnimationBlend");
    }
    const double value = std::get<double>(arguments[1]);
    if (!std::isfinite(value))
    {
        return fail(ErrorCode::InvalidArgument, "the value must be a number");
    }
    blend->value = static_cast<float>(value);
    return ScriptValue{};
}

// ---- compute shaders (#366) ---------------------------------------------------------------------------------------

/// @brief Whether an entity's compute functions can work here.
Result<void> needCompute(const ApiContext& context)
{
    return context.compute != nullptr ? Result<void>{}
                                      : fail(ErrorCode::Unsupported, "compute shaders need a running game");
}

Result<ScriptValue> entitySetComputeValue(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needCompute(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    std::vector<double> numbers;
    if (const auto* list = std::get_if<std::vector<double>>(&arguments[2]))
    {
        numbers = *list;
    }
    else if (const auto* number = std::get_if<double>(&arguments[2]))
    {
        numbers = {*number};
    }
    else if (const auto* whole = std::get_if<std::int64_t>(&arguments[2]))
    {
        numbers = {static_cast<double>(*whole)};
    }
    else if (const auto* flag = std::get_if<bool>(&arguments[2]))
    {
        numbers = {*flag ? 1.0 : 0.0};
    }
    else
    {
        return fail(ErrorCode::InvalidArgument, "value must be a number or a list of numbers");
    }
    if (Result<void> set =
            context.compute->setValue(context.scene, entity, std::get<std::string>(arguments[1]), numbers);
        !set)
    {
        return Unexpected<Error>{set.error()};
    }
    return ScriptValue{};
}

Result<ScriptValue> entityReadCompute(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needCompute(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    Result<std::vector<double>> numbers =
        context.compute->read(context.scene, entity, std::get<std::string>(arguments[1]));
    if (!numbers)
    {
        return Unexpected<Error>{numbers.error()};
    }
    return numbers->empty() ? ScriptValue{} : ScriptValue{std::move(*numbers)};
}

Result<ScriptValue> entityComputeAge(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needCompute(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    const Result<std::optional<double>> age =
        context.compute->age(context.scene, entity, std::get<std::string>(arguments[1]));
    if (!age)
    {
        return Unexpected<Error>{age.error()};
    }
    return age->has_value() ? ScriptValue{**age} : ScriptValue{};
}

Result<ScriptValue> entityWriteCompute(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needCompute(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    const double element = std::get<double>(arguments[2]);
    const double first = std::holds_alternative<double>(arguments[4]) ? std::get<double>(arguments[4]) : 0.0;
    for (const double index : {element, first})
    {
        if (!(index >= 0.0 && index < 4294967296.0) || std::floor(index) != index)
        {
            return fail(ErrorCode::InvalidArgument, "index and first must be whole numbers ≥ 0");
        }
    }
    const Result<void> written = context.compute->write(
        context.scene, entity, std::get<std::string>(arguments[1]), static_cast<std::int64_t>(element),
        std::get<std::vector<double>>(arguments[3]), static_cast<std::int64_t>(first));
    return written ? Result<ScriptValue>{ScriptValue{}} : Result<ScriptValue>{Unexpected<Error>{written.error()}};
}

Result<ScriptValue> entityRestartCompute(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (Result<void> able = needCompute(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    if (!context.compute->restart(context.scene, entity))
    {
        return fail(ErrorCode::NotFound, "it has no ComputeEffect with a program");
    }
    return ScriptValue{};
}

// ---- nebulas (#360) -----------------------------------------------------------------------------------------------

/// @brief Refuses nebula functions outside a running game.
Result<void> needNebulas(const ApiContext& context)
{
    return context.nebulas != nullptr ? Result<void>{} : fail(ErrorCode::Unsupported, "nebulas need a running game");
}

Result<ScriptValue> nebulaDensityAt(ApiContext& context, Arguments arguments)
{
    if (Result<void> able = needNebulas(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    const Result<Math::Vec3> point = vectorArgument(arguments[0], "point", false);
    if (!point)
    {
        return Unexpected<Error>{point.error()};
    }
    return static_cast<double>(context.nebulas->density(*point));
}

Result<ScriptValue> nebulaVisibilityBetween(ApiContext& context, Arguments arguments)
{
    if (Result<void> able = needNebulas(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    const Result<Math::Vec3> from = vectorArgument(arguments[0], "from", false);
    const Result<Math::Vec3> to = vectorArgument(arguments[1], "to", false);
    if (!from || !to)
    {
        return Unexpected<Error>{!from ? from.error() : to.error()};
    }
    return static_cast<double>(context.nebulas->visibility(*from, *to));
}

Result<ScriptValue> nebulaStrike(ApiContext& context, Arguments arguments)
{
    if (Result<void> able = needNebulas(context); !able)
    {
        return Unexpected<Error>{able.error()};
    }
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    return context.nebulas->strike(context.scene, entity);
}

// ---- slow motion and camera shake (#356) --------------------------------------------------------------------------

/// @brief A speed or a number of seconds from an argument (optional ones: `otherwise`), refused outside its range.
Result<float> rangedArgument(const ScriptValue& value, std::string_view name, float otherwise, float largest)
{
    const float number = numberOr(value, otherwise);
    if (!(number >= 0.0F && number <= largest))
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} must be from 0 to {}", name, largest));
    }
    return number;
}

/// @brief The longest slow-down, shake or fade in seconds: longer ones are mistakes (milliseconds, say).
constexpr float c_longestFeel = 60.0F;

Result<ScriptValue> timeSlow(ApiContext& context, Arguments arguments)
{
    if (context.time == nullptr)
    {
        return fail(ErrorCode::Unsupported, "time is only slowed while a game runs");
    }
    const Result<float> scale = rangedArgument(arguments[0], "scale", 1.0F, 1.0F);
    const Result<float> seconds = rangedArgument(arguments[1], "seconds", 0.0F, c_longestFeel);
    const Result<float> fade = rangedArgument(arguments[2], "fade", 0.2F, c_longestFeel);
    for (const Result<float>* argument : {&scale, &seconds, &fade})
    {
        if (!*argument)
        {
            return Unexpected<Error>{argument->error()};
        }
    }
    context.time->slow(*scale, *seconds, *fade);
    return ScriptValue{};
}

Result<ScriptValue> timeSetScale(ApiContext& context, Arguments arguments)
{
    if (context.time == nullptr)
    {
        return fail(ErrorCode::Unsupported, "time is only slowed while a game runs");
    }
    const Result<float> scale = rangedArgument(arguments[0], "scale", 1.0F, 1.0F);
    const Result<float> fade = rangedArgument(arguments[1], "fade", 0.0F, c_longestFeel);
    for (const Result<float>* argument : {&scale, &fade})
    {
        if (!*argument)
        {
            return Unexpected<Error>{argument->error()};
        }
    }
    context.time->setScale(*scale, *fade);
    return ScriptValue{};
}

Result<ScriptValue> timeScale(ApiContext& context, Arguments /*arguments*/)
{
    return Scene::Detail::floatToDouble(context.time != nullptr ? context.time->scale() : 1.0F);
}

Result<ScriptValue> timeRealDelta(ApiContext& context, Arguments /*arguments*/)
{
    return Scene::Detail::floatToDouble(context.time != nullptr ? context.time->realSeconds() : context.delta);
}

/// @brief camera.shake's options, read from a record: seconds, frequency, position, radius. Unknown names are refused,
///        so a typo doesn't go unnoticed.
Result<Scene::ShakeDesc> shakeOptions(const ScriptValue& value)
{
    Scene::ShakeDesc shake;
    const auto* record = std::get_if<ScriptRecord>(&value);
    if (record == nullptr)
    {
        return shake;
    }
    bool hasRadius = false;
    for (const auto& [name, field] : record->fields)
    {
        if (name == "position")
        {
            if (!std::holds_alternative<std::vector<double>>(field))
            {
                return fail(ErrorCode::InvalidArgument, "option position must be a list of 3 numbers (2 in 2D)");
            }
            const Result<Math::Vec3> position = vectorArgument(field, "option position", true);
            if (!position)
            {
                return Unexpected<Error>{position.error()};
            }
            shake.position = *position;
            continue;
        }
        float* number = name == "seconds"     ? &shake.seconds
                        : name == "frequency" ? &shake.frequency
                        : name == "radius"    ? &shake.radius
                                              : nullptr;
        if (number == nullptr)
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("no option \"{}\" (use seconds, frequency, position or radius)", name));
        }
        const float largest = name == "radius" ? 1.0e6F : c_longestFeel;
        *number = numberOr(field, -1.0F); // anything but a number is refused with those out of range
        if (!(*number > 0.0F && *number <= largest))
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("option {} must be a number above 0, at most {}", name, largest));
        }
        hasRadius = hasRadius || name == "radius";
    }
    if (hasRadius && !shake.position)
    {
        return fail(ErrorCode::InvalidArgument, "option radius needs a position");
    }
    return shake;
}

Result<ScriptValue> cameraShake(ApiContext& context, Arguments arguments)
{
    if (context.cameraShake == nullptr)
    {
        return fail(ErrorCode::Unsupported, "the camera is only shaken while a game runs");
    }
    const Result<float> strength = rangedArgument(arguments[0], "strength", 0.0F, 1.0F);
    if (!strength)
    {
        return Unexpected<Error>{strength.error()};
    }
    Result<Scene::ShakeDesc> shake = shakeOptions(arguments[1]);
    if (!shake)
    {
        return Unexpected<Error>{shake.error()};
    }
    shake->strength = *strength;
    context.cameraShake->add(*shake);
    return ScriptValue{};
}

Result<ScriptValue> cameraWorldToScreen(ApiContext& context, Arguments arguments)
{
    const Result<Math::Vec3> point = vectorArgument(arguments[0], "position", true);
    const Result<float> margin = rangedArgument(arguments[1], "margin", 0.0F, 0.5F);
    if (!point || !margin)
    {
        return Unexpected<Error>{!point ? point.error() : margin.error()};
    }
    const std::optional<entt::entity> camera = Scene::findMainCamera(context.scene);
    if (!camera)
    {
        return ScriptValue{};
    }
    // As the picture shows it but for the shake: a marker that trembled against its target would be worse.
    const Math::Transform eye = worldOf(context, *camera);
    const Math::CameraLens& lens = context.scene.registry().get<Scene::Camera>(*camera).lens;
    const float aspect = context.viewAspect ? context.viewAspect() : 16.0F / 9.0F;
    const Math::ScreenPlace place = Math::placeOnScreen(eye, lens, aspect, *point, *margin, *margin);
    const auto number = [](float value)
    {
        return Scene::Detail::floatToDouble(value);
    };
    return ScriptRecord{{{"x", number(place.x)},
                         {"y", number(place.y)},
                         {"visible", place.visible},
                         {"behind", place.behind},
                         {"distance", number(place.distance)},
                         {"edgeX", number(place.edgeX)},
                         {"edgeY", number(place.edgeY)},
                         {"angle", number(Math::toDegrees(place.angle))}}};
}

// ---- game UI -----------------------------------------------------------------------------------------------------

Result<ScriptValue> entityText(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    // An input field's text is what's typed (its text element shows it, masked for passwords).
    if (const auto* field = context.scene.registry().try_get<GameUi::UiInputField>(entity))
    {
        return field->text;
    }
    const auto* text = context.scene.registry().try_get<GameUi::UiText>(entity);
    if (text == nullptr)
    {
        return fail(ErrorCode::InvalidArgument, "the entity has no UiText or UiInputField");
    }
    return text->text;
}

Result<ScriptValue> entitySetText(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    if (auto* field = context.scene.registry().try_get<GameUi::UiInputField>(entity))
    {
        field->text = std::get<std::string>(arguments[1]); // set from code: no onTextChanged
        return ScriptValue{};
    }
    auto* text = context.scene.registry().try_get<GameUi::UiText>(entity);
    if (text == nullptr)
    {
        return fail(ErrorCode::InvalidArgument, "the entity has no UiText or UiInputField");
    }
    text->text = std::get<std::string>(arguments[1]);
    return ScriptValue{};
}

Result<ScriptValue> entityUiValue(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const std::optional<double> value = GameUi::widgetValue(context.scene, entity);
    if (!value)
    {
        return fail(ErrorCode::InvalidArgument, "the entity has no UiSlider, UiToggle, UiProgressBar or UiDropdown");
    }
    return *value;
}

Result<ScriptValue> entitySetUiValue(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    // Set from code, so no onValueChanged: a script reacting to its own change would loop (as Unity's
    // SetValueWithoutNotify).
    if (!GameUi::setWidgetValue(context.scene, entity, std::get<double>(arguments[1])))
    {
        return fail(ErrorCode::InvalidArgument, "the entity has no UiSlider, UiToggle, UiProgressBar or UiDropdown");
    }
    return ScriptValue{};
}

Result<ScriptValue> entityOptions(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const auto* dropdown = context.scene.registry().try_get<GameUi::UiDropdown>(entity);
    if (dropdown == nullptr)
    {
        return fail(ErrorCode::InvalidArgument, "the entity has no UiDropdown");
    }
    return dropdown->options;
}

Result<ScriptValue> entitySetOptions(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    auto* dropdown = context.scene.registry().try_get<GameUi::UiDropdown>(entity);
    if (dropdown == nullptr)
    {
        return fail(ErrorCode::InvalidArgument, "the entity has no UiDropdown");
    }
    dropdown->options = std::get<std::vector<std::string>>(arguments[1]);
    // The chosen index stays in range, as setUiValue keeps it.
    const auto last = static_cast<std::int32_t>(std::max<std::size_t>(dropdown->options.size(), 1) - 1);
    dropdown->value = std::clamp(dropdown->value, 0, last);
    return ScriptValue{};
}

Result<ScriptValue> entitySetInteractable(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    auto& registry = context.scene.registry();
    const bool on = std::get<bool>(arguments[1]);
    if (auto* button = registry.try_get<GameUi::UiButton>(entity))
    {
        button->interactable = on;
    }
    else if (auto* toggle = registry.try_get<GameUi::UiToggle>(entity))
    {
        toggle->interactable = on;
    }
    else if (auto* slider = registry.try_get<GameUi::UiSlider>(entity))
    {
        slider->interactable = on;
    }
    else if (auto* field = registry.try_get<GameUi::UiInputField>(entity))
    {
        field->interactable = on;
    }
    else if (auto* dropdown = registry.try_get<GameUi::UiDropdown>(entity))
    {
        dropdown->interactable = on;
    }
    else
    {
        return fail(ErrorCode::InvalidArgument,
                    "the entity has no UiButton, UiToggle, UiSlider, UiInputField or UiDropdown");
    }
    return ScriptValue{};
}

Result<ScriptValue> entitySetSoundVolume(ApiContext& context, Arguments arguments)
{
    MEOW2_ENTITY_OR_FAIL(entity, arguments[0]);
    const auto volume = static_cast<float>(std::get<double>(arguments[1]));
    if (!(volume >= 0.0F))
    {
        return fail(ErrorCode::InvalidArgument, "the volume must be 0 or more");
    }
    if (context.audio.scene != nullptr)
    {
        context.audio.scene->setVolume(entity, volume, numberOr(arguments[2], 0.0F));
    }
    return ScriptValue{};
}

/// @brief The sound asset an argument names by its ID.
Result<AssetId> soundArgument(const ScriptValue& argument)
{
    const auto& text = std::get<std::string>(argument);
    const Result<Uuid> parsed = Uuid::parse(text);
    if (!parsed || parsed->kind() != IdKind::Asset)
    {
        return fail(ErrorCode::InvalidArgument, std::format("\"{}\" isn't a sound asset's ID", text));
    }
    return AssetId{*parsed};
}

Result<ScriptValue> audioPlay(ApiContext& context, Arguments arguments)
{
    const Result<AssetId> sound = soundArgument(arguments[0]);
    if (!sound)
    {
        return Unexpected<Error>{sound.error()};
    }
    Result<PlayOptions> desc = playOptions(context, arguments[1]);
    if (!desc)
    {
        return Unexpected<Error>{desc.error()};
    }
    if (context.audio.scene == nullptr)
    {
        return std::int64_t{0};
    }
    Result<Audio::VoiceId> voice =
        context.audio.scene->playSound(*sound, desc->desc, desc->volumeVariation, desc->pitchVariation);
    if (!voice)
    {
        return Unexpected<Error>{voice.error()};
    }
    return voiceValue(*voice);
}

Result<ScriptValue> audioPlayMusic(ApiContext& context, Arguments arguments)
{
    const Result<AssetId> sound = soundArgument(arguments[0]);
    if (!sound)
    {
        return Unexpected<Error>{sound.error()};
    }
    Audio::PlayDesc desc{.bus = Audio::Bus::Music, .loop = true};
    std::optional<float> fade;
    bool restart = false;
    if (const auto* record = std::get_if<ScriptRecord>(&arguments[1]))
    {
        for (const ScriptField& field : record->fields)
        {
            if (field.name == "loop" || field.name == "restart")
            {
                const auto* flag = std::get_if<bool>(&field.value);
                if (flag == nullptr)
                {
                    return fail(ErrorCode::InvalidArgument, std::format("option {} must be true or false", field.name));
                }
                (field.name == "loop" ? desc.loop : restart) = *flag;
                continue;
            }
            if (field.name != "volume" && field.name != "fade")
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("unknown option \"{}\" (volume, loop, fade, restart)", field.name));
            }
            const Result<float> number = numberOption(field);
            if (!number)
            {
                return Unexpected<Error>{number.error()};
            }
            if (!(*number >= 0.0F))
            {
                return fail(ErrorCode::InvalidArgument, std::format("option {} must be 0 or more", field.name));
            }
            if (field.name == "volume")
            {
                desc.volume = *number;
            }
            else
            {
                fade = *number;
            }
        }
    }
    if (context.audio.scene == nullptr)
    {
        return std::int64_t{0};
    }
    Result<Audio::VoiceId> voice = context.audio.scene->playKept(*sound, desc, fade, restart);
    if (!voice)
    {
        return Unexpected<Error>{voice.error()};
    }
    return voiceValue(*voice);
}

Result<ScriptValue> audioStopMusic(ApiContext& context, Arguments arguments)
{
    if (context.audio.scene != nullptr)
    {
        context.audio.scene->kept().stop(Audio::Bus::Music, numberOr(arguments[0], Audio::KeptSounds::c_fadeSeconds));
    }
    return ScriptValue{};
}

Result<ScriptValue> audioMusic(ApiContext& context, Arguments /*arguments*/)
{
    const AssetId music =
        context.audio.scene != nullptr ? context.audio.scene->kept().current(Audio::Bus::Music) : AssetId{};
    return music.isValid() ? music.uuid().toString() : std::string{};
}

Result<ScriptValue> audioStop(ApiContext& context, Arguments arguments)
{
    if (context.audio.system != nullptr)
    {
        context.audio.system->stop(voiceOf(arguments[0]), numberOr(arguments[1], 0.0F));
    }
    return ScriptValue{};
}

Result<ScriptValue> audioSetVolume(ApiContext& context, Arguments arguments)
{
    const auto volume = static_cast<float>(std::get<double>(arguments[1]));
    if (!(volume >= 0.0F))
    {
        return fail(ErrorCode::InvalidArgument, "the volume must be 0 or more");
    }
    if (context.audio.scene != nullptr)
    {
        context.audio.scene->setVoiceVolume(voiceOf(arguments[0]), volume, numberOr(arguments[2], 0.0F));
    }
    else if (context.audio.system != nullptr)
    {
        context.audio.system->setVolume(voiceOf(arguments[0]), volume, numberOr(arguments[2], 0.0F));
    }
    return ScriptValue{};
}

Result<ScriptValue> audioIsPlaying(ApiContext& context, Arguments arguments)
{
    return context.audio.system != nullptr && context.audio.system->isPlaying(voiceOf(arguments[0]));
}

Result<ScriptValue> audioSetBusVolume(ApiContext& context, Arguments arguments)
{
    Result<Audio::Bus> bus = busNamed(std::get<std::string>(arguments[0]), true);
    if (!bus)
    {
        return Unexpected<Error>{bus.error()};
    }
    if (context.audio.system != nullptr)
    {
        context.audio.system->setBusVolume(*bus, static_cast<float>(std::get<double>(arguments[1])));
    }
    return ScriptValue{};
}

Result<ScriptValue> audioBusVolume(ApiContext& context, Arguments arguments)
{
    Result<Audio::Bus> bus = busNamed(std::get<std::string>(arguments[0]), true);
    if (!bus)
    {
        return Unexpected<Error>{bus.error()};
    }
    return context.audio.system != nullptr ? static_cast<double>(context.audio.system->busVolume(*bus)) : 1.0;
}

/// @brief BusMix's number fields by name, for audio.setBusMix and audio.busMix.
constexpr std::array<std::pair<std::string_view, float Audio::BusMix::*>, 11> c_busMixNumbers{{
    {"duckVolume", &Audio::BusMix::duckVolume},
    {"duckAttack", &Audio::BusMix::duckAttack},
    {"duckRelease", &Audio::BusMix::duckRelease},
    {"lowPassCutoff", &Audio::BusMix::lowPassCutoff},
    {"highPassCutoff", &Audio::BusMix::highPassCutoff},
    {"echoDelay", &Audio::BusMix::echoDelay},
    {"echoDecay", &Audio::BusMix::echoDecay},
    {"echoWet", &Audio::BusMix::echoWet},
    {"reverbRoomSize", &Audio::BusMix::reverbRoomSize},
    {"reverbDamping", &Audio::BusMix::reverbDamping},
    {"reverbWet", &Audio::BusMix::reverbWet},
}};

/// @brief BusMix's flags by name.
constexpr std::array<std::pair<std::string_view, bool Audio::BusMix::*>, 4> c_busMixFlags{{
    {"lowPass", &Audio::BusMix::lowPass},
    {"highPass", &Audio::BusMix::highPass},
    {"echo", &Audio::BusMix::echo},
    {"reverb", &Audio::BusMix::reverb},
}};

/// @brief DuckBy's names (as in scene files).
constexpr std::array<std::string_view, 5> c_duckByNames{"none", "music", "effects", "ui", "voice"};

Result<ScriptValue> audioFadeBus(ApiContext& context, Arguments arguments)
{
    Result<Audio::Bus> bus = busNamed(std::get<std::string>(arguments[0]), true);
    if (!bus)
    {
        return Unexpected<Error>{bus.error()};
    }
    if (context.audio.system != nullptr)
    {
        context.audio.system->fadeBus(*bus, static_cast<float>(std::get<double>(arguments[1])),
                                      numberOr(arguments[2], 0.0F));
    }
    return ScriptValue{};
}

Result<ScriptValue> audioBusLevel(ApiContext& context, Arguments arguments)
{
    Result<Audio::Bus> bus = busNamed(std::get<std::string>(arguments[0]), true);
    if (!bus)
    {
        return Unexpected<Error>{bus.error()};
    }
    return context.audio.system != nullptr ? static_cast<double>(context.audio.system->busLevel(*bus)) : 1.0;
}

Result<ScriptValue> audioSetBusMix(ApiContext& context, Arguments arguments)
{
    Result<Audio::Bus> bus = busNamed(std::get<std::string>(arguments[0]), true);
    if (!bus)
    {
        return Unexpected<Error>{bus.error()};
    }
    // Only the fields given change: start from the bus's mix now.
    Audio::BusMix mix = context.audio.system != nullptr ? context.audio.system->busMix(*bus) : Audio::BusMix{};
    for (const ScriptField& field : std::get<ScriptRecord>(arguments[1]).fields)
    {
        if (const auto number = std::ranges::find(c_busMixNumbers, std::string_view{field.name},
                                                  &decltype(c_busMixNumbers)::value_type::first);
            number != c_busMixNumbers.end())
        {
            const auto* real = std::get_if<double>(&field.value);
            const auto* whole = std::get_if<std::int64_t>(&field.value);
            if (real == nullptr && whole == nullptr)
            {
                return fail(ErrorCode::InvalidArgument, std::format("{} must be a number", field.name));
            }
            mix.*(number->second) = real != nullptr ? static_cast<float>(*real) : static_cast<float>(*whole);
        }
        else if (const auto flag = std::ranges::find(c_busMixFlags, std::string_view{field.name},
                                                     &decltype(c_busMixFlags)::value_type::first);
                 flag != c_busMixFlags.end())
        {
            const auto* value = std::get_if<bool>(&field.value);
            if (value == nullptr)
            {
                return fail(ErrorCode::InvalidArgument, std::format("{} must be true or false", field.name));
            }
            mix.*(flag->second) = *value;
        }
        else if (field.name == "duckedBy")
        {
            const auto* text = std::get_if<std::string>(&field.value);
            const auto found = text != nullptr ? std::ranges::find(c_duckByNames, *text) : c_duckByNames.end();
            if (found == c_duckByNames.end())
            {
                return fail(ErrorCode::InvalidArgument,
                            "duckedBy must be \"none\", \"music\", \"effects\", \"ui\" or \"voice\"");
            }
            mix.duckedBy = static_cast<Audio::DuckBy>(found - c_duckByNames.begin());
        }
        else
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("unknown bus mix field \"{}\" (duckedBy, duckVolume, duckAttack, duckRelease, "
                                    "lowPass, lowPassCutoff, highPass, highPassCutoff, echo, echoDelay, echoDecay, "
                                    "echoWet, reverb, reverbRoomSize, reverbDamping, reverbWet)",
                                    field.name));
        }
    }
    if (context.audio.system != nullptr)
    {
        context.audio.system->setBusMix(*bus, mix);
    }
    return ScriptValue{};
}

Result<ScriptValue> audioBusMix(ApiContext& context, Arguments arguments)
{
    Result<Audio::Bus> bus = busNamed(std::get<std::string>(arguments[0]), true);
    if (!bus)
    {
        return Unexpected<Error>{bus.error()};
    }
    const Audio::BusMix mix = context.audio.system != nullptr ? context.audio.system->busMix(*bus) : Audio::BusMix{};
    ScriptRecord record;
    record.fields.push_back(
        {.name = "duckedBy", .value = std::string{c_duckByNames[static_cast<std::size_t>(mix.duckedBy)]}});
    for (const auto& [name, member] : c_busMixFlags)
    {
        record.fields.push_back({.name = std::string{name}, .value = mix.*member});
    }
    for (const auto& [name, member] : c_busMixNumbers)
    {
        record.fields.push_back({.name = std::string{name}, .value = static_cast<double>(mix.*member)});
    }
    return record;
}

#undef MEOW2_ENTITY_OR_FAIL

/// @brief The `entity` parameter every entity function starts with.
constexpr ApiParam c_self{.name = "entity", .kind = ValueKind::Entity};
} // namespace

std::string_view valueKindName(ValueKind kind)
{
    switch (kind)
    {
        case ValueKind::Nil:
            return "nil";
        case ValueKind::Bool:
            return "bool";
        case ValueKind::Int:
            return "int";
        case ValueKind::Number:
            return "number";
        case ValueKind::String:
            return "string";
        case ValueKind::Numbers:
            return "numbers";
        case ValueKind::Strings:
            return "strings";
        case ValueKind::Entity:
            return "entity";
        case ValueKind::Entities:
            return "entities";
        case ValueKind::Record:
            return "record";
        case ValueKind::Records:
            return "records";
        case ValueKind::Any:
            return "any";
    }
    return "any";
}

std::string_view scriptPhaseFunction(ScriptPhase phase)
{
    switch (phase)
    {
        case ScriptPhase::Start:
            return "onStart";
        case ScriptPhase::FixedUpdate:
            return "onFixedUpdate";
        case ScriptPhase::Update:
            return "onUpdate";
        case ScriptPhase::Destroy:
            return "onDestroy";
        case ScriptPhase::Physics:
            return "";
    }
    return "";
}

std::span<const ApiFunction> scriptApi()
{
    using enum ValueKind;
    // A const table built once: no mutable state (techstack §18).
    static const std::vector<ApiFunction> c_api{
        {"entity", "valid", "Whether the entity still exists.", {c_self}, Bool, entityValid},
        {"entity", "id", "Its EntityId as text; \"\" for an entity that isn't saved.", {c_self}, String, entityId},
        {"entity", "name", "Its name; \"\" without one.", {c_self}, String, entityName},
        {"entity", "setName", "Renames it.", {c_self, {"name", String}}, Nil, entitySetName},
        {"entity", "has", "Whether it has a component.", {c_self, {"component", String}}, Bool, entityHas},
        {"entity",
         "add",
         "Adds a component with its default values (nothing if it has one already).",
         {c_self, {"component", String}},
         Nil,
         entityAdd},
        {"entity",
         "remove",
         "Removes a component (nothing if it has none).",
         {c_self, {"component", String}},
         Nil,
         entityRemove},
        {"entity",
         "get",
         "A component's field: a number, a flag, text, a list of numbers (vectors and colours), a list of asset IDs, "
         "or "
         "an entity (nil for none).",
         {c_self, {"component", String}, {"field", String}},
         Any,
         entityGet},
        {"entity",
         "set",
         "Sets a component's field (the same kinds get() returns; nil clears an entity field).",
         {c_self, {"component", String}, {"field", String}, {"value", Any}},
         Nil,
         entitySet},
        {"entity", "position", "Its position relative to its parent: {x, y, z}.", {c_self}, Numbers, entityPosition},
        {"entity",
         "setPosition",
         "Moves it, relative to its parent.",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number}},
         Nil,
         entitySetPosition},
        {"entity",
         "worldPosition",
         "Its position in the world, whatever it's under: {x, y, z}.",
         {c_self},
         Numbers,
         entityWorldPosition},
        {"entity",
         "rotation",
         "How it's turned relative to its parent, as the Inspector shows it: degrees about X (pitch), Y (yaw) and Z "
         "(roll).",
         {c_self},
         Numbers,
         entityRotation},
        {"entity",
         "setRotation",
         "Turns it, relative to its parent, to degrees about X, Y and Z.",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number}},
         Nil,
         entitySetRotation},
        {"entity",
         "rotate",
         "Turns it further by degrees about its own axes: call it with speed × dt to spin something without a body.",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number}},
         Nil,
         entityRotate},
        {"entity", "forward", "The direction its front (+Z) points in the world.", {c_self}, Numbers, entityForward},
        {"entity", "right", "The direction its right side (+X) points in the world.", {c_self}, Numbers, entityRight},
        {"entity", "up", "The direction its top (+Y) points in the world.", {c_self}, Numbers, entityUp},
        {"entity",
         "worldDirection",
         "A direction given as the entity sees it ({0, 0, 1} is its front), as a direction in the world.",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number}},
         Numbers,
         entityWorldDirection},
        {"entity",
         "localDirection",
         "A direction in the world as the entity sees it: z > 0 is ahead, x > 0 to its right, y > 0 above.",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number}},
         Numbers,
         entityLocalDirection},
        {"entity",
         "lookAt",
         "Turns it to face a point of the world, upright. In a 2D scene its right side (+X) faces the point (z may be "
         "left out).",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number, true}},
         Nil,
         entityLookAt},
        {"entity",
         "turnTowards",
         "As lookAt, but by at most maxDegrees (a speed × dt): for turrets and missiles. Returns how many degrees are "
         "left, 0 once it faces the point. In a 2D scene z is ignored.",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number}, {"maxDegrees", Number}},
         Number,
         entityTurnTowards},
        {"entity", "parent", "Its parent; nil for a root.", {c_self}, Entity, entityParent},
        {"entity",
         "setParent",
         "Moves it under another entity (nil: makes it a root), keeping its local transform.",
         {c_self, {"parent", Any}},
         Nil,
         entitySetParent},
        {"entity", "destroy", "Destroys it and its descendants.", {c_self}, Nil, entityDestroy},
        {"entity",
         "addForce",
         "Pushes its body (RigidBody or RigidBody2D) during this step, in newtons (z may be left out, and 2D bodies "
         "ignore it); call "
         "it every fixed step for a steady push.",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number, true}},
         Nil,
         entityAddForce},
        {"entity",
         "addImpulse",
         "Changes its body's momentum at once, in newton-seconds (a jump, a hit).",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number, true}},
         Nil,
         entityAddImpulse},
        {"entity",
         "addTorque",
         "Spins its body up during this step, in newton-metres about the world's axes (2D bodies use only z); call it "
         "every fixed step for a steady turn.",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number, true}},
         Nil,
         entityAddTorque},
        {"entity",
         "addAngularImpulse",
         "Changes its body's spin at once, as a hit at its side would (2D bodies use only z).",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number, true}},
         Nil,
         entityAddAngularImpulse},
        {"entity",
         "angularVelocity",
         "How fast its body spins: {x, y, z}, degrees per second about the world's axes.",
         {c_self},
         Numbers,
         entityAngularVelocity},
        {"entity",
         "setAngularVelocity",
         "Sets its body's spin in degrees per second about the world's axes (2D bodies use only z).",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number, true}},
         Nil,
         entitySetAngularVelocity},
        {"entity",
         "velocity",
         "Its body's or character's velocity in m/s: {x, y, z}.",
         {c_self},
         Numbers,
         entityVelocity},
        {"entity",
         "playSound",
         "Plays its AudioSource (from the start, if it was playing), reaching its volume after `fadeIn` seconds "
         "(optional). Returns the voice (0 in a game without sound).",
         {c_self, {"fadeIn", Number, true}},
         Int,
         entityPlaySound},
        {"entity",
         "stopSound",
         "Stops its AudioSource, fading out over `fade` seconds (optional).",
         {c_self, {"fade", Number, true}},
         Nil,
         entityStopSound},
        {"entity", "isPlayingSound", "Whether its AudioSource is playing.", {c_self}, Bool, entityIsPlayingSound},
        {"entity",
         "setSoundVolume",
         "Changes its playing AudioSource's volume (linear, 1 as recorded), over `fade` seconds (optional).",
         {c_self, {"volume", Number}, {"fade", Number, true}},
         Nil,
         entitySetSoundVolume},
        {"entity",
         "blackboard",
         "A value its behaviour tree remembers, by key; nil for an entity key that names none.",
         {c_self, {"key", String}},
         Any,
         entityBlackboard},
        {"entity",
         "setBlackboard",
         "Changes a value its behaviour tree remembers, by key: of the type the tree declares, or nil for that "
         "type's empty value (false, 0, \"\", no numbers, no entity).",
         {c_self, {"key", String}, {"value", Any}},
         Nil,
         entitySetBlackboard},
        {"entity",
         "restartBehavior",
         "Makes its behaviour tree start again at the next step, interrupting what runs. The remembered values stay.",
         {c_self},
         Nil,
         entityRestartBehavior},
        {"entity",
         "moveTo",
         "Sends it to a place around the walls (it needs a NavAgent), and says how that stands: \"running\", "
         "\"success\" once there, \"failure\" when there's no way. Call it every step, as a behaviour tree action "
         "does, or once and look at isMoving(). In a 2D scene x and y are enough.",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number, true}},
         String,
         entityMoveTo},
        {"entity", "stopMoving", "Ends moveTo() where it is.", {c_self}, Nil, entityStopMoving},
        {"entity",
         "isMoving",
         "Whether moveTo(), or its NavAgent's target, is moving it.",
         {c_self},
         Bool,
         entityIsMoving},
        {"entity",
         "flyTo",
         "Sends it to a place through open space (it needs a FlightAgent), around others and colliders, and says how "
         "that stands: \"running\", \"success\" once there. Call it every step, as a behaviour tree action does, or "
         "once and look at isFlying().",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number}},
         String,
         entityFlyTo},
        {"entity",
         "chase",
         "Flies after another entity, to meet it where it's going, up to `distance` metres from it (its "
         "FlightAgent's without one). Answers as flyTo() does.",
         {c_self, {"target", Entity}, {"distance", Number, true}},
         String,
         entityChase},
        {"entity",
         "flee",
         "Flies away from another entity until `distance` metres from it (its FlightAgent's without one). Answers as "
         "flyTo() does.",
         {c_self, {"target", Entity}, {"distance", Number, true}},
         String,
         entityFlee},
        {"entity",
         "orbit",
         "Circles another entity at `distance` metres (its FlightAgent's without one), until told otherwise. Answers "
         "\"running\".",
         {c_self, {"target", Entity}, {"distance", Number, true}},
         String,
         entityOrbit},
        {"entity",
         "follow",
         "Keeps its place in another entity's formation: `offset` metres to its right, above and in front of it "
         "(its FlightAgent's without one). Answers \"success\" while it's in its place, else \"running\".",
         {c_self, {"leader", Entity}, {"offset", Numbers, true}},
         String,
         entityFollow},
        {"entity", "stopFlying", "Ends its flight order: it brakes, and stays.", {c_self}, Nil, entityStopFlying},
        {"entity",
         "isFlying",
         "Whether its flight order still moves it: false once it's there, has no order, or its target is gone.",
         {c_self},
         Bool,
         entityIsFlying},
        {"entity",
         "flightVelocity",
         "Its FlightAgent's velocity as x, y and z, in metres per second.",
         {c_self},
         Numbers,
         entityFlightVelocity},
        {"entity",
         "setFlightVelocity",
         "Sets its FlightAgent's velocity (x, y and z, metres per second), such as that of a ship that appears in full "
         "flight.",
         {c_self, {"velocity", Numbers}},
         Nil,
         entitySetFlightVelocity},
        {"entity",
         "playAnimation",
         "Plays an animation on its Animator, fading from the pose shown: by its name in the model's file, or an "
         "animation asset's ID. One that already plays goes on, so this may be called every frame. Options: fade "
         "(seconds), loop (true), speed (1), restart (false), returnToBlend (true: an animation that doesn't loop goes "
         "back to its AnimationBlend at the end).",
         {c_self, {"animation", String}, {"options", Record, true}},
         Nil,
         entityPlayAnimation},
        {"entity",
         "stopAnimation",
         "Ends its Animator's animation: fades back to its AnimationBlend over `fade` seconds (optional), or "
         "without one stops in the pose shown.",
         {c_self, {"fade", Number, true}},
         Nil,
         entityStopAnimation},
        {"entity",
         "isPlayingAnimation",
         "Whether its Animator is playing an animation, or the one given (optional). Its AnimationBlend doesn't count.",
         {c_self, {"animation", String, true}},
         Bool,
         entityIsPlayingAnimation},
        {"entity",
         "animationLength",
         "An animation's length in seconds, at speed 1.",
         {c_self, {"animation", String}},
         Number,
         entityAnimationLength},
        {"entity",
         "setAnimationBlend",
         "Sets its AnimationBlend's value, such as the speed that mixes idle, walk and run.",
         {c_self, {"value", Number}},
         Nil,
         entitySetAnimationBlend},
        {"entity",
         "playEffect",
         "Starts its particles, trail and beam, and those of the entities under it, from the beginning.",
         {c_self},
         Nil,
         entityPlayEffect},
        {"entity",
         "stopEffect",
         "Stops them: no new particles, and those there live out their time. Beams go at once.",
         {c_self},
         Nil,
         entityStopEffect},
        {"entity",
         "isPlayingEffect",
         "Whether anything of its effects, or of those under it, is still made or seen.",
         {c_self},
         Bool,
         entityIsPlayingEffect},
        {"entity",
         "emitParticles",
         "Makes this many particles now, from its emitter and each one under it, whether they play or not.",
         {c_self, {"count", Number}},
         Nil,
         entityEmitParticles},
        {"entity",
         "setComputeValue",
         "Sets a value of its ComputeEffect's compute shader until the game stops: a number, or a list of as many "
         "numbers as the value has. An error names what's wrong.",
         {c_self, {"name", String}, {"value", Any}},
         Nil,
         entitySetComputeValue},
        {"entity",
         "readCompute",
         "What a buffer of its ComputeEffect's compute shader held two or three frames ago, as a list of numbers; nil "
         "until the first has arrived. The .m2compute file must give the buffer a `read`.",
         {c_self, {"buffer", String}},
         Numbers,
         entityReadCompute},
        {"entity",
         "computeAge",
         "How many seconds ago readCompute()'s numbers for this buffer were written; nil until the first have arrived. "
         "Multiply a velocity by it to know where something is now.",
         {c_self, {"buffer", String}},
         Number,
         entityComputeAge},
        {"entity",
         "writeCompute",
         "Puts numbers into one element of a buffer of its ComputeEffect's compute shader, before the next frame's "
         "steps. The index counts from 0, as in the shader; `first` (optional) is the number in the element they start "
         "at, from 0. The .m2compute file must give the buffer a `write`.",
         {c_self, {"buffer", String}, {"index", Number}, {"numbers", Numbers}, {"first", Number, true}},
         Nil,
         entityWriteCompute},
        {"entity",
         "restartCompute",
         "Starts its ComputeEffect's compute shader from the beginning: its buffers are emptied and its `once` steps "
         "run again. Values set by scripts stay.",
         {c_self},
         Nil,
         entityRestartCompute},
        {"entity",
         "text",
         "Its UiInputField's typed text, or its UiText's text (an error without either).",
         {c_self},
         String,
         entityText},
        {"entity",
         "setText",
         "Changes its UiInputField's text (without calling onTextChanged) or its UiText's text (an error without "
         "either); a newline in it breaks the line.",
         {c_self, {"text", String}},
         Nil,
         entitySetText},
        {"entity",
         "uiValue",
         "Its UI widget's value: a UiSlider's, a UiToggle's 1 or 0, a UiProgressBar's 0..1, a UiDropdown's chosen "
         "index (an error without one).",
         {c_self},
         Number,
         entityUiValue},
        {"entity",
         "setUiValue",
         "Sets its UI widget's value (clamped to its range; a toggle is on when non-zero) without calling "
         "onValueChanged.",
         {c_self, {"value", Number}},
         Nil,
         entitySetUiValue},
        {"entity",
         "setInteractable",
         "Turns its UiButton, UiToggle, UiSlider, UiInputField or UiDropdown on or off; off, it ignores the pointer "
         "and focus.",
         {c_self, {"interactable", Bool}},
         Nil,
         entitySetInteractable},
        {"entity", "options", "Its UiDropdown's options.", {c_self}, Strings, entityOptions},
        {"entity",
         "setOptions",
         "Replaces its UiDropdown's options; the chosen index is kept in range.",
         {c_self, {"options", Strings}},
         Nil,
         entitySetOptions},
        {"entity",
         "walk",
         "Walks its CharacterController at a velocity in m/s along the ground, until called again: it's stopped by "
         "walls, climbs steps and falls. Turning the entity is up to the script. A CharacterController2D walks along "
         "x.",
         {c_self, {"x", Number}, {"z", Number, true}},
         Nil,
         entityWalk},
        {"entity",
         "jump",
         "Makes its CharacterController (or CharacterController2D) jump, if it stands on the ground.",
         {c_self},
         Nil,
         entityJump},
        {"entity",
         "isOnGround",
         "Whether its CharacterController (or CharacterController2D) stands on something.",
         {c_self},
         Bool,
         entityIsOnGround},
        {"entity",
         "setVelocity",
         "Sets its body's velocity in m/s.",
         {c_self, {"x", Number}, {"y", Number}, {"z", Number, true}},
         Nil,
         entitySetVelocity},
        {"scene",
         "find",
         "The entity with a name (the saved one with the lowest ID when several have it); nil if none.",
         {{"name", String}},
         Entity,
         sceneFind},
        {"scene",
         "findById",
         "The entity with an EntityId (as text); nil if none.",
         {{"id", String}},
         Entity,
         sceneFindById},
        {"scene",
         "create",
         "Creates an entity with a name and a transform at the origin.",
         {{"name", String}},
         Entity,
         sceneCreate},
        {"scene",
         "spawn",
         "Makes a copy of a prefab (its asset ID) and returns its root: its bodies are there at once, its scripts "
         "start after the running functions. Options (a record, optional): position {x, y, z}, rotation (degrees "
         "{pitch, yaw, roll} or a quaternion {x, y, z, w}), parent (an entity to put it under, position and rotation "
         "then in its space) or at (an entity whose place and rotation it starts from, position and rotation then "
         "relative to it).",
         {{"prefab", String}, {"options", Record, true}},
         Entity,
         sceneSpawn},
        {"scene",
         "preload",
         "Loads what a prefab's copies need (models, scripts, sounds), so the first one appears without a hitch. Call "
         "it in onStart.",
         {{"prefab", String}},
         Nil,
         scenePreload},
        {"scene",
         "open",
         "Opens another scene of the project once this frame is over: \"Scenes/Level2.m2scene\", or just \"Level2\" "
         "or \"Boss/Arena\" for one in Scenes/. Everything in this scene ends (onDestroy runs); what game.set keeps "
         "stays. Options (a "
         "record, optional): loading (a scene shown while the next one loads in the background; false for none). "
         "Without "
         "it, the project's loading scene is used, if it has one. With a loading scene this one plays on for the "
         "moment "
         "until that is ready. Opening the current scene starts it again. An error if there's no such scene.",
         {{"scene", String}, {"options", Record, true}},
         Nil,
         sceneOpen},
        {"scene",
         "current",
         "The playing scene's path in the project (\"Scenes/Level2.m2scene\"); \"\" for one that was never saved.",
         {},
         String,
         sceneCurrent},
        {"scene",
         "loadingProgress",
         "How much of the next scene is loaded, from 0 to 1, for a loading screen's bar; 1 when none is loading.",
         {},
         Number,
         sceneLoadingProgress},
        {"scene",
         "holdLoading",
         "Whether the next scene waits once it's loaded, for a loading screen that fades out or asks for a key: true "
         "in "
         "its onStart, false when it's done (loadingProgress is 1 from the moment the scene is ready). Off again in "
         "every scene.",
         {{"hold", Bool}},
         Nil,
         sceneHoldLoading},
        {"scene",
         "setting",
         "A field of a scene setting, as Scene settings shows it: (\"Environment\", \"sunElevation\").",
         {{"setting", String}, {"field", String}},
         Any,
         sceneSetting},
        {"scene",
         "setSetting",
         "Changes a field of a scene setting until the scene ends: (\"Environment\", \"sky\", \"space\"). Colours are "
         "{r, g, b, a}, linear.",
         {{"setting", String}, {"field", String}, {"value", Any}},
         Nil,
         sceneSetSetting},
        {"scene",
         "randomizeSky",
         "Makes up the stars and nebulas from a whole number: the same number, the same sky. With true as well, only "
         "their places change and the colours stay.",
         {{"seed", Int}, {"keepColors", Bool, true}},
         Nil,
         sceneRandomizeSky},
        {"game",
         "set",
         "Keeps a value under a name until the game ends, across scenes (score, chosen ship). Nil removes it; an "
         "entity can't be kept, since it goes with its scene.",
         {{"name", String}, {"value", Any, true}},
         Nil,
         gameSet},
        {"game",
         "get",
         "A value game.set kept, or the default (nil without one) if there's none of that name.",
         {{"name", String}, {"default", Any, true}},
         Any,
         gameGet},
        {"game", "clear", "Forgets every value game.set kept, e.g. for a new game.", {}, Nil, gameClear},
        {"game",
         "quit",
         "Ends the game once this frame is over: a game's window closes, the editor stops playing.",
         {},
         Nil,
         gameQuit},
        {"save",
         "write",
         "Saves a record of values (flags, numbers, texts, lists, records) under a name in the player's folder, "
         "replacing the one of that name only once it's written. The version (1 if left out) is the game's own, for "
         "when it changes what it saves.",
         {{"name", String}, {"values", Record}, {"version", Int, true}},
         Nil,
         saveWrite},
        {"save",
         "read",
         "The values of a saved game; nil if there's none of that name. An error if the file is damaged.",
         {{"name", String}},
         Record,
         saveRead},
        {"save",
         "version",
         "The version a saved game was written with; 0 if there's none of that name.",
         {{"name", String}},
         Int,
         saveVersion},
        {"save", "exists", "Whether there's a saved game of a name.", {{"name", String}}, Bool, saveExists},
        {"save",
         "delete",
         "Deletes a saved game for good. Returns whether there was one.",
         {{"name", String}},
         Bool,
         saveDelete},
        {"save", "list", "The names of the saved games, sorted.", {}, Strings, saveList},
        {"input",
         "isDown",
         "Whether an action (\"Fire\") or a control is held: a key (\"W\", \"Space\"), mouse button (\"MouseLeft\"), "
         "gamepad button (\"PadSouth\"), trigger or stick direction (\"PadLeftStickUp\", from half way).",
         {{"name", String}},
         Bool,
         inputIsDown},
        {"input",
         "wasPressed",
         "Whether an action or control went down: since the last frame in onUpdate, since the last fixed step in "
         "onFixedUpdate.",
         {{"name", String}},
         Bool,
         inputWasPressed},
        {"input",
         "wasReleased",
         "Whether an action or control went up (as wasPressed).",
         {{"name", String}},
         Bool,
         inputWasReleased},
        {"input",
         "value",
         "How far an action or control is pushed: 0 to 1 past its dead zone; a key is 0 or 1.",
         {{"name", String}},
         Number,
         inputValue},
        {"input",
         "axis",
         "Two opposite actions or controls as one number: -1 (all of the first) to 1 (all of the second).",
         {{"negative", String}, {"positive", String}},
         Number,
         inputAxis},
        {"input",
         "vector",
         "Four actions or controls as a direction {x, y}, x to the right and y up, never longer than 1.",
         {{"left", String}, {"right", String}, {"down", String}, {"up", String}},
         Numbers,
         inputVector},
        {"input",
         "mouseDelta",
         "How far the mouse moved, {x, y} in screen units, y down: since the last frame, or the last fixed step in "
         "onFixedUpdate.",
         {},
         Numbers,
         inputMouseDelta},
        {"input",
         "wheel",
         "How far the mouse wheel turned, in notches, positive away from the player (as mouseDelta).",
         {},
         Number,
         inputWheel},
        {"input",
         "lockMouse",
         "Hides the mouse and holds it in the game, for aiming with mouseDelta (true), or gives it back (false).",
         {{"locked", Bool}},
         Nil,
         inputLockMouse},
        {"input", "isMouseLocked", "Whether lockMouse(true) holds the mouse.", {}, Bool, inputIsMouseLocked},
        {"input", "gamepadConnected", "Whether a gamepad is connected.", {}, Bool, inputGamepadConnected},
        {"input",
         "usingGamepad",
         "Whether the player last used a gamepad rather than the keyboard and mouse, to show the right hints.",
         {},
         Bool,
         inputUsingGamepad},
        {"input",
         "rumble",
         "Shakes the gamepad used last: the strengths of its low, heavy motor and its high, light one, 0 to 1, for "
         "some seconds (at most 10).",
         {{"low", Number}, {"high", Number}, {"seconds", Number}},
         Nil,
         inputRumble},
        {"input",
         "controls",
         "The names of the controls an action has now.",
         {{"action", String}},
         Strings,
         inputControls},
        {"input",
         "setControls",
         "Gives an action other controls, by name, as the player chose. Kept for the next time the game runs.",
         {{"action", String}, {"controls", Strings}},
         Nil,
         inputSetControls},
        {"input",
         "resetControls",
         "Gives an action the game's own controls back; without a name, every action.",
         {{"action", String, true}},
         Nil,
         inputResetControls},
        {"input",
         "pressedControl",
         "The name of the control pressed in the last frame, for \"press a key\"; \"\" when none was.",
         {},
         String,
         inputPressedControl},
        {"time",
         "delta",
         "This step's seconds: the fixed step in onFixedUpdate, the frame's in onUpdate. Slow motion makes it "
         "shorter; it's 0 in a freeze frame.",
         {},
         Number,
         timeDelta},
        {"time",
         "seconds",
         "Seconds played so far in this scene, as the game sees them: slow motion counts for less.",
         {},
         Number,
         timeSeconds},
        {"time",
         "slow",
         "Slow motion for a moment: the whole game runs at `scale` (0 to 1; 0 is a freeze frame) for `seconds` real "
         "seconds, then goes back to normal over `fade` real seconds (optional, 0.2). The slowest of several wins. "
         "Sounds and the game UI keep their speed.",
         {{"scale", Number}, {"seconds", Number}, {"fade", Number, true}},
         Nil,
         timeSlow},
        {"time",
         "setScale",
         "Runs the whole game at `scale` (0 to 1, normal) until it's set again, changing over `fade` real seconds "
         "(optional, at once). At 0 only onUpdate still runs, with a delta of 0. A new scene starts at 1.",
         {{"scale", Number}, {"fade", Number, true}},
         Nil,
         timeSetScale},
        {"time", "scale", "How fast the game runs now: 1 is normal, 0 stands still.", {}, Number, timeScale},
        {"time",
         "realDelta",
         "This step's seconds as they really passed, whatever the slow motion: for what mustn't slow down.",
         {},
         Number,
         timeRealDelta},
        {"camera",
         "shake",
         "Shakes the game's camera, dying down by itself. strength: 0.3 a hit, 1 an explosion next to it. Options (a "
         "record, optional): seconds (0.5), frequency (changes per second, 15), position {x, y, z} to make it weaker "
         "with the camera's distance, radius (metres it reaches, 50). Only the picture shakes: the camera's entity "
         "stays where it is.",
         {{"strength", Number}, {"options", Record, true}},
         Nil,
         cameraShake},
        {"camera",
         "worldToScreen",
         "Where a point of the world is on the screen: {x, y, visible, behind, distance, edgeX, edgeY, angle}. x and y "
         "go from 0 to 1 from the bottom left, as UI anchors do (outside that, or behind, it isn't visible). edgeX and "
         "edgeY are where a marker for it goes: the point itself, or the place at the screen's edge nearest its "
         "direction, `margin` (0 to 0.5, optional) from the edge; angle is the way an arrow there points, in degrees "
         "counter-clockwise from right. Nil without a camera.",
         {{"position", Numbers}, {"margin", Number, true}},
         Record,
         cameraWorldToScreen},
        {"nebula",
         "density",
         "How thick the nebulas are at a point {x, y, z} of the world: 0 (clear) to 1 (their thickest parts).",
         {{"point", Numbers}},
         Number,
         nebulaDensityAt},
        {"nebula",
         "visibility",
         "How much of one point is seen from another through the nebulas between them: 1 (clear) to 0 (hidden). For "
         "missiles that lose a ship in the clouds.",
         {{"from", Numbers}, {"to", Numbers}},
         Number,
         nebulaVisibilityBetween},
        {"nebula",
         "strike",
         "Strikes the entity with lightning now, whatever the chances: its scripts hear onLightning(point, strength, "
         "nebula) next frame. False if it isn't inside a nebula.",
         {{"entity", Entity}},
         Bool,
         nebulaStrike},
        {"regex",
         "test",
         "Whether the pattern matches anywhere in the text. Patterns are the engine's linear-time regex (no "
         "backreferences); flags: \"i\" ignore case, \"m\" multiline, \"s\" dot matches newlines.",
         {{"pattern", String}, {"text", String}, {"flags", String, true}},
         Bool,
         regexTest},
        {"regex",
         "match",
         "The first match: the whole match, then each group (empty when it took no part); an empty list if none.",
         {{"pattern", String}, {"text", String}, {"flags", String, true}},
         Strings,
         regexMatch},
        {"regex",
         "findAll",
         "Every match, left to right, not overlapping.",
         {{"pattern", String}, {"text", String}, {"flags", String, true}},
         Strings,
         regexFindAll},
        {"regex",
         "replace",
         "The text with every match replaced; in the replacement $0 is the match, $1 a group, ${name} a named "
         "group, $ a dollar.",
         {{"pattern", String}, {"text", String}, {"replacement", String}, {"flags", String, true}},
         String,
         regexReplace},
        {"regex",
         "split",
         "The text split at each match.",
         {{"pattern", String}, {"text", String}, {"flags", String, true}},
         Strings,
         regexSplit},
        {"log", "info", "Writes a line to the log (and the editor's console).", {{"message", String}}, Nil, logInfo},
        {"log", "warn", "Writes a warning.", {{"message", String}}, Nil, logWarn},
        {"log", "error", "Writes an error (the script goes on).", {{"message", String}}, Nil, logError},
        {"physics",
         "raycast",
         "The first 3D body a ray hits: {entity, point, normal, distance}, or nil. Sensors aren't hit; the body of "
         "`ignore` (an entity, optional) is skipped, and with `layers` (names of collision layers, optional) only "
         "bodies in those are hit.",
         {{"origin", Numbers},
          {"direction", Numbers},
          {"distance", Number},
          {"ignore", Entity, true},
          {"layers", Strings, true}},
         Record,
         physicsRaycast},
        {"physics",
         "sweepSphere",
         "As raycast, with a sphere moved along the ray instead: for wide shots, and aim that forgives a near miss. "
         "distance is how far its centre got.",
         {{"origin", Numbers},
          {"radius", Number},
          {"direction", Numbers},
          {"distance", Number},
          {"ignore", Entity, true},
          {"layers", Strings, true}},
         Record,
         physicsSweepSphere},
        {"physics",
         "sweepBox",
         "As sweepSphere, with a box: its full size and its rotation, degrees about X, Y and Z.",
         {{"origin", Numbers},
          {"size", Numbers},
          {"rotation", Numbers},
          {"direction", Numbers},
          {"distance", Number},
          {"ignore", Entity, true},
          {"layers", Strings, true}},
         Record,
         physicsSweepBox},
        {"physics",
         "overlapSphere",
         "The entities whose 3D bodies a sphere touches (sensors left out), without `ignore` and only those in "
         "`layers` (both optional).",
         {{"center", Numbers}, {"radius", Number}, {"ignore", Entity, true}, {"layers", Strings, true}},
         Entities,
         physicsOverlapSphere},
        {"physics",
         "overlapBox",
         "As overlapSphere, with a box: its full size and its rotation, degrees about X, Y and Z.",
         {{"center", Numbers},
          {"size", Numbers},
          {"rotation", Numbers},
          {"ignore", Entity, true},
          {"layers", Strings, true}},
         Entities,
         physicsOverlapBox},
        {"navigation",
         "findPath",
         "The shortest walk between two places: {points, complete, length}, points being x, y, z of each corner one "
         "after the other. Not complete: it ends as near as one can get. Nil when nobody can stand at an end.",
         {{"from", Numbers}, {"to", Numbers}},
         Record,
         navigationFindPath},
        {"navigation",
         "nearestPoint",
         "The nearest place one can stand, within a distance (metres, optional: about the agent's size), or nil.",
         {{"position", Numbers}, {"distance", Number, true}},
         Numbers,
         navigationNearestPoint},
        {"navigation",
         "raycast",
         "Where walking straight from one place to another is stopped: {point, normal}, or nil when it isn't.",
         {{"from", Numbers}, {"to", Numbers}},
         Record,
         navigationRaycast},
        {"navigation",
         "randomPoint",
         "A random place one can walk to from another, within a radius, or nil.",
         {{"around", Numbers}, {"radius", Number}},
         Numbers,
         navigationRandomPoint},
        {"physics2d",
         "raycast",
         "The first 2D body a ray in the XY plane hits ({x, y}; a z is ignored): {entity, point, normal, distance}, "
         "or nil. ignore and layers as in 3D.",
         {{"origin", Numbers},
          {"direction", Numbers},
          {"distance", Number},
          {"ignore", Entity, true},
          {"layers", Strings, true}},
         Record,
         physicsRaycast2D},
        {"physics2d",
         "sweepCircle",
         "As raycast, with a circle moved along the ray. distance is how far its centre got.",
         {{"origin", Numbers},
          {"radius", Number},
          {"direction", Numbers},
          {"distance", Number},
          {"ignore", Entity, true},
          {"layers", Strings, true}},
         Record,
         physicsSweepCircle},
        {"physics2d",
         "sweepBox",
         "As sweepCircle, with a box: its full size {x, y} and its angle in degrees, counter-clockwise.",
         {{"origin", Numbers},
          {"size", Numbers},
          {"angle", Number},
          {"direction", Numbers},
          {"distance", Number},
          {"ignore", Entity, true},
          {"layers", Strings, true}},
         Record,
         physicsSweepBox2D},
        {"physics2d",
         "overlapCircle",
         "The entities whose 2D bodies a circle touches (sensors left out), without `ignore` and only those in "
         "`layers` (both optional).",
         {{"center", Numbers}, {"radius", Number}, {"ignore", Entity, true}, {"layers", Strings, true}},
         Entities,
         physicsOverlapCircle},
        {"physics2d",
         "overlapBox",
         "As overlapCircle, with a box: its full size {x, y} and its angle in degrees, counter-clockwise.",
         {{"center", Numbers},
          {"size", Numbers},
          {"angle", Number},
          {"ignore", Entity, true},
          {"layers", Strings, true}},
         Entities,
         physicsOverlapBox2D},
        {"audio",
         "play",
         "Plays a sound asset (its ID) once and returns the voice (0 in a game without sound). Options (a record, "
         "optional): bus (\"effects\", \"music\", \"ui\", \"voice\"), volume, pitch, loop, position {x, y, z} or at "
         "(an entity) to place it in the world, minDistance, maxDistance, rolloff, fadeIn (seconds), volumeVariation "
         "and pitchVariation (0 to 1: random ± per play). A sound group asset picks one of its sounds.",
         {{"sound", String}, {"options", Record, true}},
         Int,
         audioPlay},
        {"audio",
         "playMusic",
         "Plays a sound asset (its ID) as the game's music, which goes on when the scene changes, and returns the "
         "voice. One at a time: when it's already playing it goes on, and another one is faded out. Options (a "
         "record, optional): volume, loop (true unless set), fade (seconds; 1 from other music and none from silence "
         "unless set), restart (true: from the beginning even when it's already playing).",
         {{"sound", String}, {"options", Record, true}},
         Int,
         audioPlayMusic},
        {"audio",
         "stopMusic",
         "Stops the music playMusic (or an AudioSource that keeps playing on the music bus) started, fading out over "
         "`fade` seconds (1 unless given).",
         {{"fade", Number, true}},
         Nil,
         audioStopMusic},
        {"audio",
         "music",
         "The ID of the sound asset playing as music; empty text when none is.",
         {},
         String,
         audioMusic},
        {"audio",
         "stop",
         "Stops a voice, fading out over `fade` seconds (optional). Nothing for a voice that has ended.",
         {{"voice", Int}, {"fade", Number, true}},
         Nil,
         audioStop},
        {"audio",
         "setVolume",
         "Changes a voice's volume (linear), over `fade` seconds (optional).",
         {{"voice", Int}, {"volume", Number}, {"fade", Number, true}},
         Nil,
         audioSetVolume},
        {"audio", "isPlaying", "Whether a voice is still playing.", {{"voice", Int}}, Bool, audioIsPlaying},
        {"audio",
         "setBusVolume",
         "Sets a bus's volume, 0 to 1: \"master\", \"music\", \"effects\", \"ui\" or \"voice\" (a game's sound "
         "settings).",
         {{"bus", String}, {"volume", Number}},
         Nil,
         audioSetBusVolume},
        {"audio", "busVolume", "A bus's volume, 0 to 1.", {{"bus", String}}, Number, audioBusVolume},
        {"audio",
         "fadeBus",
         "Fades a bus to a level, 0 to 1, over `seconds` (optional): a multiplier on top of its volume, for gameplay "
         "(a cutscene, a pause menu) without touching the player's sound settings.",
         {{"bus", String}, {"level", Number}, {"seconds", Number, true}},
         Nil,
         audioFadeBus},
        {"audio",
         "busLevel",
         "How loud a bus is now beyond its volume: its fade times its ducking, 0 to 1.",
         {{"bus", String}},
         Number,
         audioBusLevel},
        {"audio",
         "setBusMix",
         "Changes a bus's ducking and effects; only the fields given change. Fields: duckedBy (\"none\", "
         "\"music\", \"effects\", \"ui\", \"voice\"), duckVolume, duckAttack, duckRelease (seconds), lowPass, "
         "lowPassCutoff (Hz), highPass, highPassCutoff, echo, echoDelay (seconds), echoDecay, echoWet, reverb, "
         "reverbRoomSize, reverbDamping, reverbWet.",
         {{"bus", String}, {"mix", Record}},
         Nil,
         audioSetBusMix},
        {"audio",
         "busMix",
         "A bus's ducking and effects, as a record (setBusMix's fields).",
         {{"bus", String}},
         Record,
         audioBusMix},
    };
    return c_api;
}

const ApiFunction* findApi(std::string_view module, std::string_view name)
{
    for (const ApiFunction& function : scriptApi())
    {
        if (function.module == module && function.name == name)
        {
            return &function;
        }
    }
    return nullptr;
}

Result<ScriptValue> callApi(const ApiFunction& function, ApiContext& context, std::span<const ScriptValue> arguments)
{
    const std::size_t total = function.params.size();
    const auto required = static_cast<std::size_t>(
        std::ranges::count_if(function.params, [](const ApiParam& param) { return !param.optional; }));
    if (arguments.size() < required || arguments.size() > total)
    {
        const std::string count =
            required == total ? std::format("{}", total) : std::format("{} to {}", required, total);
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}.{} takes {} argument{}, not {}", function.module, function.name, count,
                                total == 1 ? "" : "s", arguments.size()));
    }
    std::vector<ScriptValue> checked;
    checked.reserve(total);
    for (std::size_t i = 0; i < total; ++i)
    {
        // A left-out optional argument is nil, and so may be one passed as nil.
        if (function.params[i].optional &&
            (i >= arguments.size() || std::holds_alternative<std::monostate>(arguments[i])))
        {
            checked.emplace_back();
            continue;
        }
        std::optional<ScriptValue> value = asKind(arguments[i], function.params[i].kind);
        if (!value)
        {
            return fail(ErrorCode::InvalidArgument,
                        std::format("{}.{}: {} must be {}, not {}", function.module, function.name,
                                    function.params[i].name, valueKindName(function.params[i].kind),
                                    valueKindName(kindOf(arguments[i]))));
        }
        checked.push_back(std::move(*value));
    }
    Result<ScriptValue> result = function.call(context, checked);
    if (!result)
    {
        return fail(result.error().code,
                    std::format("{}.{}: {}", function.module, function.name, result.error().message));
    }
    return result;
}
const ScriptValue* findField(const ScriptRecord& record, std::string_view name)
{
    const auto found =
        std::ranges::find_if(record.fields, [name](const ScriptField& field) { return field.name == name; });
    return found != record.fields.end() ? &found->value : nullptr;
}

bool holdsEntity(const ScriptValue& value)
{
    const auto inRecord = [](const ScriptRecord& record)
    {
        return std::ranges::any_of(record.fields, [](const ScriptField& field) { return holdsEntity(field.value); });
    };
    if (const auto* record = std::get_if<ScriptRecord>(&value))
    {
        return inRecord(*record);
    }
    if (const auto* records = std::get_if<std::vector<ScriptRecord>>(&value))
    {
        return std::ranges::any_of(*records, inRecord);
    }
    return std::holds_alternative<ScriptEntity>(value) || std::holds_alternative<std::vector<ScriptEntity>>(value);
}

ValueKind kindOf(const ScriptValue& value)
{
    constexpr std::array<ValueKind, std::variant_size_v<ScriptValue>> c_kinds{
        ValueKind::Nil,      ValueKind::Bool,    ValueKind::Int,     ValueKind::Number,
        ValueKind::String,   ValueKind::Numbers, ValueKind::Strings, ValueKind::Entity,
        ValueKind::Entities, ValueKind::Record,  ValueKind::Records};
    return c_kinds[value.index()];
}

Result<ScriptValue> parsePropertyValue(std::string_view text, ValueKind kind)
{
    // Spaces around a value don't count (`speed = 5` reads as `5`); text keeps its inner spaces.
    const auto trim = [](std::string_view s)
    {
        const std::size_t first = s.find_first_not_of(" \t");
        return first == std::string_view::npos ? std::string_view{}
                                               : s.substr(first, s.find_last_not_of(" \t") - first + 1);
    };
    // std::from_chars: no locale (a German locale's decimal comma can't change what a scene file means).
    const auto number = [](std::string_view s) -> std::optional<double>
    {
        double value = 0.0;
        const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), value);
        if (error != std::errc{} || end != s.data() + s.size() || !std::isfinite(value))
        {
            return std::nullopt;
        }
        return value;
    };
    const std::string_view value = kind == ValueKind::String ? text : trim(text);
    switch (kind)
    {
        case ValueKind::Bool:
            if (value == "true" || value == "false")
            {
                return ScriptValue{value == "true"};
            }
            return fail(ErrorCode::InvalidArgument, std::format("'{}' isn't true or false", value));
        case ValueKind::Int:
        {
            std::int64_t whole = 0;
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), whole);
            if (error == std::errc{} && end == value.data() + value.size())
            {
                return ScriptValue{whole};
            }
            return fail(ErrorCode::InvalidArgument, std::format("'{}' isn't a whole number", value));
        }
        case ValueKind::Number:
            if (const std::optional<double> parsed = number(value))
            {
                return ScriptValue{*parsed};
            }
            return fail(ErrorCode::InvalidArgument, std::format("'{}' isn't a number", value));
        case ValueKind::String:
            return ScriptValue{std::string{value}};
        case ValueKind::Numbers:
        {
            std::vector<double> numbers;
            std::size_t start = 0;
            while (start < value.size())
            {
                const std::size_t end = value.find_first_of(", \t", start);
                const std::string_view part = value.substr(start, end == std::string_view::npos ? end : end - start);
                start = end == std::string_view::npos ? value.size() : end + 1;
                if (part.empty())
                {
                    continue; // "1, 2": the space after a comma
                }
                const std::optional<double> parsed = number(part);
                if (!parsed)
                {
                    return fail(ErrorCode::InvalidArgument, std::format("'{}' isn't a number", part));
                }
                numbers.push_back(*parsed);
            }
            return ScriptValue{std::move(numbers)};
        }
        case ValueKind::Nil:
        case ValueKind::Strings:
        case ValueKind::Entity:
        case ValueKind::Entities:
        case ValueKind::Record:
        case ValueKind::Records:
        case ValueKind::Any:
            break;
    }
    return fail(ErrorCode::InvalidArgument,
                std::format("a property can't hold a value of kind {}", valueKindName(kind)));
}

std::string formatPropertyValue(const ScriptValue& value)
{
    return std::visit(
        []<class T>(const T& held) -> std::string
        {
            if constexpr (std::is_same_v<T, bool>)
            {
                return held ? "true" : "false";
            }
            else if constexpr (std::is_same_v<T, std::int64_t> || std::is_same_v<T, double>)
            {
                return std::format("{}", held); // the shortest text that reads back the same
            }
            else if constexpr (std::is_same_v<T, std::string>)
            {
                return held;
            }
            else if constexpr (std::is_same_v<T, std::vector<double>>)
            {
                std::string text;
                for (const double number : held)
                {
                    text += text.empty() ? std::format("{}", number) : std::format(", {}", number);
                }
                return text;
            }
            else
            {
                return {};
            }
        },
        value);
}

} // namespace Meow2::Scripting
