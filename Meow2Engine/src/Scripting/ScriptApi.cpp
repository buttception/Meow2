/// @file
/// @brief The script API's table and functions (ScriptApi.h).

#include <Meow2/Platform/Input/InputSystem.h>
#include <Meow2/Scene/TransformHierarchy.h>
#include <Meow2/Scripting/ScriptApi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <utility>

namespace Meow2::Scripting
{
namespace
{
using Arguments = std::span<const ScriptValue>;

/// @brief A key or mouse button by name, for `input.*`.
struct InputName
{
    std::string_view name;                      ///< As scripts write it (any case).
    std::optional<Input::Key> key{};            ///< A key, or
    std::optional<Input::MouseButton> button{}; ///< a mouse button.
};

/// @brief Every key and mouse button scripts can name: the Key and MouseButton enumerators' names (mouse buttons with
///        a "Mouse" prefix).
constexpr std::array c_inputNames{
    InputName{"A", Input::Key::A},
    InputName{"B", Input::Key::B},
    InputName{"C", Input::Key::C},
    InputName{"D", Input::Key::D},
    InputName{"E", Input::Key::E},
    InputName{"F", Input::Key::F},
    InputName{"G", Input::Key::G},
    InputName{"H", Input::Key::H},
    InputName{"I", Input::Key::I},
    InputName{"J", Input::Key::J},
    InputName{"K", Input::Key::K},
    InputName{"L", Input::Key::L},
    InputName{"M", Input::Key::M},
    InputName{"N", Input::Key::N},
    InputName{"O", Input::Key::O},
    InputName{"P", Input::Key::P},
    InputName{"Q", Input::Key::Q},
    InputName{"R", Input::Key::R},
    InputName{"S", Input::Key::S},
    InputName{"T", Input::Key::T},
    InputName{"U", Input::Key::U},
    InputName{"V", Input::Key::V},
    InputName{"W", Input::Key::W},
    InputName{"X", Input::Key::X},
    InputName{"Y", Input::Key::Y},
    InputName{"Z", Input::Key::Z},
    InputName{"Num1", Input::Key::Num1},
    InputName{"Num2", Input::Key::Num2},
    InputName{"Num3", Input::Key::Num3},
    InputName{"Num4", Input::Key::Num4},
    InputName{"Num5", Input::Key::Num5},
    InputName{"Num6", Input::Key::Num6},
    InputName{"Num7", Input::Key::Num7},
    InputName{"Num8", Input::Key::Num8},
    InputName{"Num9", Input::Key::Num9},
    InputName{"Num0", Input::Key::Num0},
    InputName{"Return", Input::Key::Return},
    InputName{"Escape", Input::Key::Escape},
    InputName{"Backspace", Input::Key::Backspace},
    InputName{"Tab", Input::Key::Tab},
    InputName{"Space", Input::Key::Space},
    InputName{"Minus", Input::Key::Minus},
    InputName{"Equals", Input::Key::Equals},
    InputName{"LeftBracket", Input::Key::LeftBracket},
    InputName{"RightBracket", Input::Key::RightBracket},
    InputName{"Backslash", Input::Key::Backslash},
    InputName{"Semicolon", Input::Key::Semicolon},
    InputName{"Apostrophe", Input::Key::Apostrophe},
    InputName{"Grave", Input::Key::Grave},
    InputName{"Comma", Input::Key::Comma},
    InputName{"Period", Input::Key::Period},
    InputName{"Slash", Input::Key::Slash},
    InputName{"CapsLock", Input::Key::CapsLock},
    InputName{"F1", Input::Key::F1},
    InputName{"F2", Input::Key::F2},
    InputName{"F3", Input::Key::F3},
    InputName{"F4", Input::Key::F4},
    InputName{"F5", Input::Key::F5},
    InputName{"F6", Input::Key::F6},
    InputName{"F7", Input::Key::F7},
    InputName{"F8", Input::Key::F8},
    InputName{"F9", Input::Key::F9},
    InputName{"F10", Input::Key::F10},
    InputName{"F11", Input::Key::F11},
    InputName{"F12", Input::Key::F12},
    InputName{"PrintScreen", Input::Key::PrintScreen},
    InputName{"ScrollLock", Input::Key::ScrollLock},
    InputName{"Pause", Input::Key::Pause},
    InputName{"Insert", Input::Key::Insert},
    InputName{"Home", Input::Key::Home},
    InputName{"PageUp", Input::Key::PageUp},
    InputName{"Delete", Input::Key::Delete},
    InputName{"End", Input::Key::End},
    InputName{"PageDown", Input::Key::PageDown},
    InputName{"Right", Input::Key::Right},
    InputName{"Left", Input::Key::Left},
    InputName{"Down", Input::Key::Down},
    InputName{"Up", Input::Key::Up},
    InputName{"NumLock", Input::Key::NumLock},
    InputName{"KeypadDivide", Input::Key::KeypadDivide},
    InputName{"KeypadMultiply", Input::Key::KeypadMultiply},
    InputName{"KeypadMinus", Input::Key::KeypadMinus},
    InputName{"KeypadPlus", Input::Key::KeypadPlus},
    InputName{"KeypadEnter", Input::Key::KeypadEnter},
    InputName{"Keypad1", Input::Key::Keypad1},
    InputName{"Keypad2", Input::Key::Keypad2},
    InputName{"Keypad3", Input::Key::Keypad3},
    InputName{"Keypad4", Input::Key::Keypad4},
    InputName{"Keypad5", Input::Key::Keypad5},
    InputName{"Keypad6", Input::Key::Keypad6},
    InputName{"Keypad7", Input::Key::Keypad7},
    InputName{"Keypad8", Input::Key::Keypad8},
    InputName{"Keypad9", Input::Key::Keypad9},
    InputName{"Keypad0", Input::Key::Keypad0},
    InputName{"KeypadPeriod", Input::Key::KeypadPeriod},
    InputName{"NonUsBackslash", Input::Key::NonUsBackslash},
    InputName{"Application", Input::Key::Application},
    InputName{"LeftCtrl", Input::Key::LeftCtrl},
    InputName{"LeftShift", Input::Key::LeftShift},
    InputName{"LeftAlt", Input::Key::LeftAlt},
    InputName{"LeftGui", Input::Key::LeftGui},
    InputName{"RightCtrl", Input::Key::RightCtrl},
    InputName{"RightShift", Input::Key::RightShift},
    InputName{"RightAlt", Input::Key::RightAlt},
    InputName{"RightGui", Input::Key::RightGui},
    InputName{"MouseLeft", std::nullopt, Input::MouseButton::Left},
    InputName{"MouseMiddle", std::nullopt, Input::MouseButton::Middle},
    InputName{"MouseRight", std::nullopt, Input::MouseButton::Right},
    InputName{"MouseX1", std::nullopt, Input::MouseButton::X1},
    InputName{"MouseX2", std::nullopt, Input::MouseButton::X2},
};

/// @brief Whether two names are the same, ignoring ASCII case.
bool sameName(std::string_view a, std::string_view b)
{
    const auto lower = [](char c)
    {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    };
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return lower(x) == lower(y); });
}

/// @brief The key or mouse button a script names.
Result<const InputName*> inputNamed(std::string_view name)
{
    for (const InputName& input : c_inputNames)
    {
        if (sameName(input.name, name))
        {
            return &input;
        }
    }
    return fail(ErrorCode::InvalidArgument, std::format("there's no key or mouse button '{}'", name));
}

/// @brief The kind of a value, for error messages.
ValueKind kindOf(const ScriptValue& value)
{
    constexpr std::array<ValueKind, std::variant_size_v<ScriptValue>> c_kinds{
        ValueKind::Nil,    ValueKind::Bool,    ValueKind::Int,     ValueKind::Number,
        ValueKind::String, ValueKind::Numbers, ValueKind::Strings, ValueKind::Entity};
    return c_kinds[value.index()];
}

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
             numbers != nullptr && numbers->empty() && (*field)->type == Scene::FieldType::AssetList)
    {
        value = std::vector<std::string>{}; // an empty table: no assets
    }
    else
    {
        value = std::visit(
            [](const auto& held) -> Scene::FieldValue
            {
                using T = std::decay_t<decltype(held)>;
                if constexpr (std::is_same_v<T, std::monostate> || std::is_same_v<T, ScriptEntity>)
                {
                    return Scene::FieldValue{}; // handled above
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
    context.transforms.markDirty(entity);
    return ScriptValue{};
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

/// @brief One of the input queries on a named key or button.
Result<ScriptValue> inputQuery(ApiContext& context, Arguments arguments,
                               bool (*keyQuery)(const Input::InputSystem&, Input::Key, bool),
                               bool (*buttonQuery)(const Input::InputSystem&, Input::MouseButton, bool))
{
    Result<const InputName*> input = inputNamed(std::get<std::string>(arguments[0]));
    if (!input)
    {
        return Unexpected<Error>{input.error()};
    }
    if (context.input == nullptr)
    {
        return false;
    }
    const bool fixed = context.phase == ScriptPhase::FixedUpdate;
    return (*input)->key ? keyQuery(*context.input, *(*input)->key, fixed)
                         : buttonQuery(*context.input, *(*input)->button, fixed);
}

Result<ScriptValue> inputIsDown(ApiContext& context, Arguments arguments)
{
    return inputQuery(
        context, arguments, [](const Input::InputSystem& input, Input::Key key, bool) { return input.isDown(key); },
        [](const Input::InputSystem& input, Input::MouseButton button, bool) { return input.isDown(button); });
}

Result<ScriptValue> inputWasPressed(ApiContext& context, Arguments arguments)
{
    // In a fixed step, the presses latched for fixed steps (techstack §9): never lost, never seen twice.
    return inputQuery(
        context, arguments, [](const Input::InputSystem& input, Input::Key key, bool fixed)
        { return fixed ? input.fixedWasPressed(key) : input.wasPressed(key); },
        [](const Input::InputSystem& input, Input::MouseButton button, bool fixed)
        { return fixed ? input.fixedWasPressed(button) : input.wasPressed(button); });
}

Result<ScriptValue> inputWasReleased(ApiContext& context, Arguments arguments)
{
    return inputQuery(
        context, arguments, [](const Input::InputSystem& input, Input::Key key, bool fixed)
        { return fixed ? input.fixedWasReleased(key) : input.wasReleased(key); },
        // Mouse buttons have no fixed-step release latch; the frame's edge is the closest.
        [](const Input::InputSystem& input, Input::MouseButton button, bool) { return input.wasReleased(button); });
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
    }
    return "onUpdate";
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
        {"entity", "parent", "Its parent; nil for a root.", {c_self}, Entity, entityParent},
        {"entity",
         "setParent",
         "Moves it under another entity (nil: makes it a root), keeping its local transform.",
         {c_self, {"parent", Any}},
         Nil,
         entitySetParent},
        {"entity", "destroy", "Destroys it and its descendants.", {c_self}, Nil, entityDestroy},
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
        {"input",
         "isDown",
         "Whether a key (\"W\", \"Space\", \"Left\", ...) or mouse button (\"MouseLeft\", ...) is held.",
         {{"key", String}},
         Bool,
         inputIsDown},
        {"input",
         "wasPressed",
         "Whether a key or mouse button went down: since the last frame in onUpdate, since the last fixed step in "
         "onFixedUpdate.",
         {{"key", String}},
         Bool,
         inputWasPressed},
        {"input",
         "wasReleased",
         "Whether a key or mouse button went up (as wasPressed).",
         {{"key", String}},
         Bool,
         inputWasReleased},
        {"time",
         "delta",
         "This step's seconds: the fixed step in onFixedUpdate, the frame's in onUpdate.",
         {},
         Number,
         timeDelta},
        {"time", "seconds", "Seconds played so far.", {}, Number, timeSeconds},
        {"log", "info", "Writes a line to the log (and the editor's console).", {{"message", String}}, Nil, logInfo},
        {"log", "warn", "Writes a warning.", {{"message", String}}, Nil, logWarn},
        {"log", "error", "Writes an error (the script goes on).", {{"message", String}}, Nil, logError},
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
    if (arguments.size() != function.params.size())
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}.{} takes {} argument{}, not {}", function.module, function.name,
                                function.params.size(), function.params.size() == 1 ? "" : "s", arguments.size()));
    }
    std::vector<ScriptValue> checked;
    checked.reserve(arguments.size());
    for (std::size_t i = 0; i < arguments.size(); ++i)
    {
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
} // namespace Meow2::Scripting
