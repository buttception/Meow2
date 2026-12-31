/// @file
/// @brief SceneEditor (SceneEditor.h).

#include "Editing/SceneEditor.h"

#include "Commands/CommandSchema.h"
#include "Editing/EffectPresets.h"
#include "Editing/NebulaPresets.h"
#include "Editing/StarPresets.h"

#include <Meow2/Core/Assert.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/Light.h>
#include <Meow2/Scene/PrefabLink.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <QJsonArray>
#include <QJsonObject>
#include <set>
#include <string_view>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
constexpr std::string_view c_transformName = "LocalTransform";
constexpr std::string_view c_parentName = "Parent";

QString text(const EntityId id)
{
    return QString::fromStdString(id.uuid().toString());
}

Result<EntityId> parseId(const QString& value)
{
    Result<Uuid> uuid = Uuid::parse(value.toStdString());
    if (!uuid)
    {
        return Unexpected<Error>{uuid.error()};
    }
    return EntityId::fromUuid(*uuid);
}

QJsonObject idParameter(const QString& description)
{
    return propertySchema(u"string"_s, description);
}

std::string nameOf(const Scene::Scene& scene, entt::entity entity)
{
    const auto* name = scene.registry().try_get<Scene::NameComponent>(entity);
    return name != nullptr ? name->name : std::string{};
}

/// @brief `count` numbers from a JSON array, or an error naming the key.
Result<std::array<float, 4>> numbersFrom(const QJsonValue& value, std::size_t count, std::string_view key)
{
    const QJsonArray array = value.toArray();
    if (!value.isArray() || static_cast<std::size_t>(array.size()) != count)
    {
        return fail(ErrorCode::InvalidArgument, std::format("{} needs an array of {} numbers", key, count));
    }
    std::array<float, 4> out{};
    for (std::size_t i = 0; i < count; ++i)
    {
        const QJsonValue element = array.at(static_cast<qsizetype>(i));
        if (!element.isDouble() || !std::isfinite(element.toDouble()))
        {
            return fail(ErrorCode::InvalidArgument, std::format("{}[{}] isn't a number", key, i));
        }
        out[i] = static_cast<float>(element.toDouble());
    }
    return out;
}

/// @brief A transform from `position`, `rotation` (a quaternion) and `scale` keys; missing ones come from `base`.
Result<Math::Transform> transformFromJson(const QJsonObject& object, const Math::Transform& base)
{
    Math::Transform out = base;
    if (object.contains(u"position"))
    {
        Result<std::array<float, 4>> v = numbersFrom(object.value(u"position"), 3, "position");
        if (!v)
        {
            return Unexpected<Error>{v.error()};
        }
        out.position = {(*v)[0], (*v)[1], (*v)[2]};
    }
    if (object.contains(u"rotation"))
    {
        Result<std::array<float, 4>> q = numbersFrom(object.value(u"rotation"), 4, "rotation");
        if (!q)
        {
            return Unexpected<Error>{q.error()};
        }
        const float length = std::sqrt((*q)[0] * (*q)[0] + (*q)[1] * (*q)[1] + (*q)[2] * (*q)[2] + (*q)[3] * (*q)[3]);
        if (length < 1e-6F)
        {
            return fail(ErrorCode::InvalidArgument, "rotation must not be all zeros");
        }
        out.rotation = Math::Quat{(*q)[0] / length, (*q)[1] / length, (*q)[2] / length, (*q)[3] / length};
    }
    if (object.contains(u"scale"))
    {
        Result<std::array<float, 4>> s = numbersFrom(object.value(u"scale"), 3, "scale");
        if (!s)
        {
            return Unexpected<Error>{s.error()};
        }
        out.scale = {(*s)[0], (*s)[1], (*s)[2]};
    }
    return out;
}
} // namespace

QString fieldTypeName(Scene::FieldType type)
{
    switch (type)
    {
        case Scene::FieldType::Bool:
            return u"bool"_s;
        case Scene::FieldType::Int:
            return u"int"_s;
        case Scene::FieldType::Float:
            return u"float"_s;
        case Scene::FieldType::String:
            return u"string"_s;
        case Scene::FieldType::Vec3:
            return u"vec3"_s;
        case Scene::FieldType::Quat:
            return u"quat"_s;
        case Scene::FieldType::Color:
            return u"color"_s;
        case Scene::FieldType::Asset:
            return u"asset"_s;
        case Scene::FieldType::AssetList:
            return u"assetList"_s;
        case Scene::FieldType::Entity:
            return u"entity"_s;
        case Scene::FieldType::Enum:
            return u"enum"_s;
        case Scene::FieldType::IntList:
            return u"intList"_s;
        case Scene::FieldType::FloatList:
            return u"floatList"_s;
        case Scene::FieldType::StringList:
            return u"stringList"_s;
    }
    return u"?"_s;
}

QJsonValue toJson(const Scene::FieldValue& value)
{
    return std::visit(
        []<class T>(const T& v) -> QJsonValue
        {
            if constexpr (std::is_same_v<T, bool>)
            {
                return v;
            }
            else if constexpr (std::is_same_v<T, std::int64_t>)
            {
                return static_cast<qint64>(v);
            }
            else if constexpr (std::is_same_v<T, double>)
            {
                return v;
            }
            else if constexpr (std::is_same_v<T, std::string>)
            {
                return QString::fromStdString(v);
            }
            else if constexpr (std::is_same_v<T, std::vector<std::string>>)
            {
                QJsonArray texts;
                for (const std::string& text : v)
                {
                    texts.append(QString::fromStdString(text));
                }
                return texts;
            }
            else
            {
                QJsonArray numbers;
                for (const double number : v)
                {
                    numbers.append(number);
                }
                return numbers;
            }
        },
        value);
}

Result<Scene::FieldValue> fromJson(const QJsonValue& json, Scene::FieldType type)
{
    using Scene::FieldType;
    switch (type)
    {
        case FieldType::Bool:
            if (json.isBool())
            {
                return Scene::FieldValue{json.toBool()};
            }
            return fail(ErrorCode::InvalidArgument, "expected true or false");
        case FieldType::Int:
        {
            const double number = json.toDouble(std::nan(""));
            if (!json.isDouble() || std::floor(number) != number)
            {
                return fail(ErrorCode::InvalidArgument, "expected a whole number");
            }
            return Scene::FieldValue{static_cast<std::int64_t>(number)};
        }
        case FieldType::Float:
            if (json.isDouble())
            {
                return Scene::FieldValue{json.toDouble()};
            }
            return fail(ErrorCode::InvalidArgument, "expected a number");
        case FieldType::Vec3:
        case FieldType::Quat:
        case FieldType::Color:
        {
            const std::size_t count = type == FieldType::Vec3 ? 3 : 4;
            const QJsonArray array = json.toArray();
            if (!json.isArray() || static_cast<std::size_t>(array.size()) != count)
            {
                return fail(ErrorCode::InvalidArgument, std::format("expected an array of {} numbers", count));
            }
            std::vector<double> numbers;
            for (const QJsonValue& element : array)
            {
                if (!element.isDouble())
                {
                    return fail(ErrorCode::InvalidArgument, std::format("expected an array of {} numbers", count));
                }
                numbers.push_back(element.toDouble());
            }
            return Scene::FieldValue{std::move(numbers)};
        }
        case FieldType::AssetList:
        case FieldType::StringList:
        {
            const char* expected = type == FieldType::AssetList
                                       ? "expected an array of asset IDs (\"\" for an empty slot)"
                                       : "expected an array of texts";
            if (!json.isArray())
            {
                return fail(ErrorCode::InvalidArgument, expected);
            }
            std::vector<std::string> texts;
            for (const QJsonValue& element : json.toArray())
            {
                if (!element.isString())
                {
                    return fail(ErrorCode::InvalidArgument, expected);
                }
                texts.push_back(element.toString().toStdString());
            }
            return Scene::FieldValue{std::move(texts)};
        }
        case FieldType::IntList:
        case FieldType::FloatList:
        {
            const bool whole = type == FieldType::IntList;
            if (!json.isArray())
            {
                return fail(ErrorCode::InvalidArgument,
                            whole ? "expected an array of whole numbers" : "expected an array of numbers");
            }
            std::vector<double> numbers;
            for (const QJsonValue& element : json.toArray())
            {
                const double number = element.toDouble(std::nan(""));
                if (!element.isDouble() || (whole && std::floor(number) != number))
                {
                    return fail(ErrorCode::InvalidArgument,
                                whole ? "expected an array of whole numbers" : "expected an array of numbers");
                }
                numbers.push_back(number);
            }
            return Scene::FieldValue{std::move(numbers)};
        }
        case FieldType::String:
        case FieldType::Asset:
        case FieldType::Entity:
        case FieldType::Enum:
            if (json.isString())
            {
                return Scene::FieldValue{json.toString().toStdString()};
            }
            return fail(ErrorCode::InvalidArgument, "expected text");
    }
    return fail(ErrorCode::InvalidArgument, "unknown field type");
}

SceneEditor::SceneEditor(const SceneEditorDeps& deps)
    : m_deps(deps)
{
    registerCommands();
    registerUiCommands();
}

SceneEditor::~SceneEditor()
{
    for (const QString& name : m_commandNames)
    {
        m_deps.commands.remove(name);
    }
}

std::vector<EntityId> SceneEditor::selection() const
{
    std::vector<EntityId> alive;
    for (const EntityId id : m_selection)
    {
        if (find(id) != entt::null)
        {
            alive.push_back(id);
        }
    }
    return alive;
}

entt::entity SceneEditor::find(EntityId id) const
{
    return m_deps.world.scene().find(id).value_or(entt::null);
}

std::vector<entt::entity> SceneEditor::childrenOf(entt::entity entity) const
{
    std::vector<std::pair<EntityId, entt::entity>> children;
    Scene::Scene& scene = m_deps.world.scene();
    for (const auto [child, parent] : scene.registry().view<Scene::Parent>().each())
    {
        if (parent.entity == entity)
        {
            children.emplace_back(scene.idOf(child), child);
        }
    }
    // In ID order (creation order): a stable order for the tree and for snapshots.
    std::ranges::sort(children, {}, &std::pair<EntityId, entt::entity>::first);
    std::vector<entt::entity> result;
    for (const auto& [id, child] : children)
    {
        result.push_back(child);
    }
    return result;
}

std::vector<Scene::EntityRecord> SceneEditor::snapshot(entt::entity root) const
{
    return Scene::recordEntities(m_deps.world.scene(), m_deps.components, root);
}

void SceneEditor::restore(const std::vector<Scene::EntityRecord>& snapshots)
{
    std::vector<std::string> warnings;
    const Result<std::vector<entt::entity>> made =
        Scene::createEntities(m_deps.world.scene(), m_deps.world.hierarchy(), m_deps.components, snapshots, warnings);
    MEOW2_ASSERT(made.has_value(), "a snapshot's entity is gone before it's restored");
    static_cast<void>(made); // only the assert reads it
    for (const std::string& warning : warnings)
    {
        MEOW2_LOG_WARN(m_deps.log, "{}", warning);
    }
    m_deps.world.markChanged();
}

void SceneEditor::destroyAll(const std::vector<Scene::EntityRecord>& snapshots)
{
    // Children first: the hierarchy would otherwise turn them into roots for a moment.
    for (auto shot = snapshots.rbegin(); shot != snapshots.rend(); ++shot)
    {
        if (const entt::entity entity = find(shot->id); entity != entt::null)
        {
            m_deps.world.scene().destroy(entity);
        }
    }
    m_deps.world.markChanged();
}

void SceneEditor::addComponent(const Scene::ComponentDesc& desc, entt::entity entity)
{
    if (desc.name == c_transformName)
    {
        m_deps.world.hierarchy().add(entity); // with the world transform and state the hierarchy keeps
    }
    else
    {
        static_cast<void>(desc.getOrEmplace(m_deps.world.scene().registry(), entity));
    }
    m_deps.world.markChanged();
}

void SceneEditor::removeComponent(const Scene::ComponentDesc& desc, entt::entity entity)
{
    Scene::Scene::Registry& registry = m_deps.world.scene().registry();
    desc.remove(registry, entity);
    if (desc.name == c_transformName)
    {
        registry.remove<Scene::WorldTransform, Scene::PreviousWorldTransform, Scene::TransformState>(entity);
    }
    m_deps.world.markChanged();
}

Result<entt::entity> SceneEditor::entityParameter(const QJsonObject& parameters, const QString& key) const
{
    Result<EntityId> id = parseId(parameters.value(key).toString());
    if (!id)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}: not an entity ID ({})", key.toStdString(), id.error().message));
    }
    const entt::entity entity = find(*id);
    if (entity == entt::null)
    {
        return fail(ErrorCode::NotFound, std::format("no entity {} in the scene", id->uuid().toString()));
    }
    return entity;
}

Result<const Scene::ComponentDesc*> SceneEditor::componentParameter(const QJsonObject& parameters) const
{
    const std::string name = parameters.value(u"component").toString().toStdString();
    const Scene::ComponentDesc* desc = m_deps.components.find(name);
    if (desc == nullptr)
    {
        return fail(ErrorCode::NotFound, std::format("no component '{}' (component.list lists them)", name));
    }
    if (desc->setting)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{} is a scene setting, not a component: scene.setSetting changes it", name));
    }
    return desc;
}

QString SceneEditor::prefabOf(entt::entity entity) const
{
    const Scene::Scene& scene = m_deps.world.scene();
    const auto* link = scene.registry().try_get<Scene::PrefabLink>(entity);
    // Without its root the rest of a copy is ordinary entities (PrefabLink.h).
    return link != nullptr && scene.find(link->root) ? QString::fromStdString(link->prefab.uuid().toString())
                                                     : QString{};
}

QJsonObject SceneEditor::describeTree(entt::entity entity) const
{
    QJsonArray children;
    for (const entt::entity child : childrenOf(entity))
    {
        children.append(describeTree(child));
    }
    const Scene::Scene& scene = m_deps.world.scene();
    return {{u"id"_s, text(scene.idOf(entity))},
            {u"name"_s, QString::fromStdString(nameOf(scene, entity))},
            {u"prefab"_s, prefabOf(entity)},
            {u"children"_s, children}};
}

QJsonObject SceneEditor::describeEntity(entt::entity entity) const
{
    const Scene::Scene& scene = m_deps.world.scene();
    QJsonArray components;
    for (const Scene::ComponentDesc& desc : m_deps.components.components())
    {
        if (!desc.has(scene.registry(), entity))
        {
            continue;
        }
        QJsonObject fields;
        for (const Scene::FieldDesc& field : desc.fields)
        {
            fields.insert(QString::fromStdString(field.name),
                          toJson(field.get(desc.get(scene.registry(), entity), scene)));
        }
        components.append(QJsonObject{{u"name"_s, QString::fromStdString(desc.name)}, {u"fields"_s, fields}});
    }
    QJsonArray unknown;
    if (const auto* kept = scene.registry().try_get<Scene::UnknownComponents>(entity))
    {
        for (const Scene::UnknownComponent& component : kept->components)
        {
            unknown.append(QString::fromStdString(component.name));
        }
    }
    const auto* parent = scene.registry().try_get<Scene::Parent>(entity);
    return {{u"id"_s, text(scene.idOf(entity))},
            {u"name"_s, QString::fromStdString(nameOf(scene, entity))},
            {u"parent"_s,
             parent != nullptr && scene.contains(parent->entity) ? text(scene.idOf(parent->entity)) : QString{}},
            {u"prefab"_s, prefabOf(entity)},
            {u"components"_s, components},
            {u"unknown"_s, unknown}};
}

void SceneEditor::registerCommands()
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        m_commandNames.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
        MEOW2_ASSERT(added, "edit commands are registered once, by the one scene editor");
    };
    const auto idSchema = [](const QString& description, bool required)
    {
        return SchemaProperty{.name = u"id"_s, .schema = idParameter(description), .required = required};
    };

    // Where a new entity goes: "parent", or null for the root.
    const auto parentParameter = [this](const QJsonObject& parameters) -> Result<entt::entity>
    {
        if (parameters.value(u"parent").toString().isEmpty())
        {
            return entt::entity{entt::null};
        }
        Result<entt::entity> found = entityParameter(parameters, u"parent"_s);
        if (found && !m_deps.world.scene().registry().all_of<Scene::LocalTransform>(*found))
        {
            return fail(ErrorCode::InvalidArgument, "the parent has no transform");
        }
        return found;
    };

    add({.name = u"entity.create"_s,
         .description = u"Creates an entity with a transform, at the root or under a parent. Returns its ID."_s,
         .parameters = objectSchema(
             {{.name = u"name"_s, .schema = propertySchema(u"string"_s, u"Its name."_s), .required = false},
              {.name = u"parent"_s,
               .schema = idParameter(u"The parent's ID; empty or left out for the root."_s),
               .required = false}})},
        [this, parentParameter](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<entt::entity> parent = parentParameter(parameters);
            if (!parent)
            {
                return Unexpected<Error>{parent.error()};
            }
            Scene::Scene& scene = m_deps.world.scene();
            const std::string name = parameters.value(u"name").toString(u"Entity"_s).toStdString();
            const entt::entity entity = scene.create(name);
            m_deps.world.hierarchy().add(entity, {}, *parent);
            m_deps.world.markChanged();
            auto made = std::make_shared<std::vector<Scene::EntityRecord>>(snapshot(entity));
            const EntityId id = scene.idOf(entity);
            return CommandOutcome{.result = QJsonObject{{u"id"_s, text(id)}},
                                  .undoStep = UndoStep{.label = u"Create "_s + QString::fromStdString(name),
                                                       .undo = [this, made] { destroyAll(*made); },
                                                       .redo =
                                                           [this, made]
                                                       {
                                                           restore(*made);
                                                       }}};
        });

    QJsonObject lightKind = propertySchema(u"string"_s, u"Which light."_s);
    lightKind[u"enum"_s] = QJsonArray{u"point"_s, u"spot"_s, u"global"_s};
    add({.name = u"light.create"_s,
         .description =
             u"Creates a light 3 m up: a point light (shines every way) or a spot light (a cone along its "
             u"+Z, turned to shine down). Change it with component.setField on its Light: color, intensity, "
             u"range (metres), innerAngle and outerAngle (a spot's half angles, degrees), enabled, "
             u"castShadows (on for a new spot, off for a new point light: it needs six shadow maps), size "
             u"(metres; larger is softer shadows). In a 2D scene lights light the sprites and tilemaps "
             u"whose lit is on: a new one has intensity 1 (the sprite's own colour) and casts shadows from "
             u"Collider2Ds, a spot shines along its +Y (turned to shine down), and limitLayers, firstLayer "
             u"and lastLayer choose sorting layers. A global light (2D scenes only) lights everything alike. "
             u"Darken the scene's Environment ambient (scene.setSetting) for lights to stand out. Returns "
             u"its ID."_s,
         .parameters = objectSchema(
             {{.name = u"kind"_s, .schema = lightKind, .required = true},
              {.name = u"name"_s, .schema = propertySchema(u"string"_s, u"Its name."_s), .required = false},
              {.name = u"parent"_s,
               .schema = idParameter(u"The parent's ID; empty or left out for the root."_s),
               .required = false}})},
        [this, parentParameter](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<entt::entity> parent = parentParameter(parameters);
            if (!parent)
            {
                return Unexpected<Error>{parent.error()};
            }
            const QString kind = parameters.value(u"kind").toString();
            const bool spot = kind == u"spot";
            const bool global = kind == u"global";
            Scene::Scene& scene = m_deps.world.scene();
            const bool twoD = Scene::is2D(scene);
            if (global && !twoD)
            {
                return fail(ErrorCode::InvalidArgument,
                            "a global light only lights 2D scenes; a 3D scene has the sun and sky in Scene settings");
            }
            const std::string name =
                parameters.value(u"name")
                    .toString(global ? u"Global light"_s : (spot ? u"Spot light"_s : u"Point light"_s))
                    .toStdString();
            const entt::entity entity = scene.create(name);
            // Above the ground, so it lights something where it appears; under a parent, where the parent is.
            Math::Transform transform;
            if (*parent == entt::null)
            {
                transform.position = {0.0F, 3.0F, 0.0F};
            }
            if (spot)
            {
                // Straight down: its +Z in 3D, its +Y in 2D.
                transform.rotation = twoD ? Math::fromEuler({0.0F, 0.0F, Math::toRadians(180.0F)})
                                          : Math::fromEuler({Math::toRadians(90.0F), 0.0F, 0.0F});
            }
            m_deps.world.hierarchy().add(entity, transform, *parent);
            Scene::Light light{.type = global ? Scene::LightType::Global
                                              : (spot ? Scene::LightType::Spot : Scene::LightType::Point),
                               .castShadows = spot};
            if (twoD)
            {
                light.intensity = global ? 0.5F : 1.0F; // a multiple of a sprite's colour, not a lamp's brightness
                light.castShadows = !global;            // one cheap map, not a point light's six
                light.size = 0.1F;
            }
            scene.registry().emplace<Scene::Light>(entity, light);
            m_deps.world.markChanged();
            auto made = std::make_shared<std::vector<Scene::EntityRecord>>(snapshot(entity));
            const EntityId id = scene.idOf(entity);
            return CommandOutcome{.result = QJsonObject{{u"id"_s, text(id)}},
                                  .undoStep = UndoStep{.label = u"Create "_s + QString::fromStdString(name),
                                                       .undo = [this, made] { destroyAll(*made); },
                                                       .redo =
                                                           [this, made]
                                                       {
                                                           restore(*made);
                                                       }}};
        });

    QJsonArray effectNames;
    for (const EffectKind& kind : effectKinds())
    {
        effectNames.append(QString::fromUtf8(kind.name.data(), static_cast<qsizetype>(kind.name.size())));
    }
    QJsonObject effectKind = propertySchema(u"string"_s, u"Which effect."_s);
    effectKind[u"enum"_s] = effectNames;
    add({.name = u"effect.create"_s,
         .description =
             u"Creates a ready-made effect to change to taste: an entity with a ParticleEmitter, Trail or Beam, or for "
             u"an explosion and a fire several under one. It runs in the viewport at once; one that doesn't loop "
             u"(an explosion) shows again and again while it's selected. Change it with component.setField. Emitters "
             u"and beams point along their +Z (+Y in a 2D scene). To spawn an explosion from a script, save it as a "
             u"prefab (prefab.create) and use scene.spawn: destroyWhenDone removes each copy when it's over. Returns "
             u"its ID."_s,
         .parameters = objectSchema(
             {{.name = u"kind"_s, .schema = effectKind, .required = true},
              {.name = u"name"_s, .schema = propertySchema(u"string"_s, u"Its name."_s), .required = false},
              {.name = u"parent"_s,
               .schema = idParameter(u"The parent's ID; empty or left out for the root."_s),
               .required = false}})},
        [this, parentParameter](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<entt::entity> parent = parentParameter(parameters);
            if (!parent)
            {
                return Unexpected<Error>{parent.error()};
            }
            Scene::Scene& scene = m_deps.world.scene();
            const bool twoD = Scene::is2D(scene);
            const std::string kind = parameters.value(u"kind").toString().toStdString();
            std::vector<EffectPart> parts = effectParts(kind, twoD);
            if (parts.empty())
            {
                return fail(ErrorCode::InvalidArgument, std::format("there's no effect \"{}\"", kind));
            }
            const std::string name = parameters.value(u"name")
                                         .toString(QString::fromStdString(std::string{parts.front().name}))
                                         .toStdString();
            if (*parent == entt::null && !twoD)
            {
                parts.front().transform.position = {0.0F, 1.0F, 0.0F}; // not half in the ground
            }
            entt::entity root = entt::null;
            for (const EffectPart& part : parts)
            {
                const entt::entity entity = scene.create(root == entt::null ? name : std::string{part.name});
                m_deps.world.hierarchy().add(entity, part.transform, root == entt::null ? *parent : root);
                auto& registry = scene.registry();
                if (part.emitter)
                {
                    registry.emplace<Effects::ParticleEmitter>(entity, *part.emitter);
                }
                if (part.trail)
                {
                    registry.emplace<Effects::Trail>(entity, *part.trail);
                }
                if (part.beam)
                {
                    registry.emplace<Effects::Beam>(entity, *part.beam);
                }
                root = root == entt::null ? entity : root;
            }
            m_deps.world.markChanged();
            auto made = std::make_shared<std::vector<Scene::EntityRecord>>(snapshot(root));
            const EntityId id = scene.idOf(root);
            return CommandOutcome{.result = QJsonObject{{u"id"_s, text(id)}},
                                  .undoStep = UndoStep{.label = u"Create "_s + QString::fromStdString(name),
                                                       .undo = [this, made] { destroyAll(*made); },
                                                       .redo =
                                                           [this, made]
                                                       {
                                                           restore(*made);
                                                       }}};
        });

    QJsonArray starNames;
    for (const StarKind& kind : starKinds())
    {
        starNames.append(QString::fromUtf8(kind.name.data(), static_cast<qsizetype>(kind.name.size())));
    }
    QJsonObject starKind = propertySchema(u"string"_s, u"Which star or system."_s);
    starKind[u"enum"_s] = starNames;
    add({.name = u"star.create"_s,
         .description =
             u"Creates a star in a 3D scene: a glowing sun that lights everything, drawn with the sky. Change its "
             u"colour, size and light with component.setField on its Star. Several can shine at once: the brightest "
             u"at the camera casts shadows, the scene's own sun counted; set the Environment's sunIntensity to 0 to "
             u"have only stars. binary and trinary put several under one entity: turn that to make them circle. "
             u"distantSuns are kilometres apart and each lights what is near it (Star's falloffDistance). Without a "
             u"parent it appears ahead of the scene's middle. Returns its ID."_s,
         .parameters = objectSchema(
             {{.name = u"kind"_s, .schema = starKind, .required = true},
              {.name = u"name"_s, .schema = propertySchema(u"string"_s, u"Its name."_s), .required = false},
              {.name = u"parent"_s,
               .schema = idParameter(u"The parent's ID; empty or left out for the root."_s),
               .required = false}})},
        [this, parentParameter](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<entt::entity> parent = parentParameter(parameters);
            if (!parent)
            {
                return Unexpected<Error>{parent.error()};
            }
            Scene::Scene& scene = m_deps.world.scene();
            if (Scene::is2D(scene))
            {
                return fail(ErrorCode::InvalidArgument, "stars are for 3D scenes; a 2D one has no sky");
            }
            const std::string kind = parameters.value(u"kind").toString().toStdString();
            std::vector<StarPart> parts = starParts(kind);
            if (parts.empty())
            {
                return fail(ErrorCode::InvalidArgument, std::format("there's no star \"{}\"", kind));
            }
            const std::string name = parameters.value(u"name")
                                         .toString(QString::fromStdString(std::string{parts.front().name}))
                                         .toStdString();
            if (*parent != entt::null)
            {
                parts.front().transform.position = {}; // where the parent is
            }
            entt::entity root = entt::null;
            for (const StarPart& part : parts)
            {
                const entt::entity entity = scene.create(root == entt::null ? name : std::string{part.name});
                m_deps.world.hierarchy().add(entity, part.transform, root == entt::null ? *parent : root);
                if (part.star)
                {
                    scene.registry().emplace<Scene::Star>(entity, *part.star);
                }
                root = root == entt::null ? entity : root;
            }
            m_deps.world.markChanged();
            auto made = std::make_shared<std::vector<Scene::EntityRecord>>(snapshot(root));
            const EntityId id = scene.idOf(root);
            return CommandOutcome{.result = QJsonObject{{u"id"_s, text(id)}},
                                  .undoStep = UndoStep{.label = u"Create "_s + QString::fromStdString(name),
                                                       .undo = [this, made] { destroyAll(*made); },
                                                       .redo =
                                                           [this, made]
                                                       {
                                                           restore(*made);
                                                       }}};
        });

    QJsonArray nebulaNames;
    for (const NebulaKind& kind : nebulaKinds())
    {
        nebulaNames.append(QString::fromUtf8(kind.name.data(), static_cast<qsizetype>(kind.name.size())));
    }
    QJsonObject nebulaKindSchema = propertySchema(u"string"_s, u"Which nebula."_s);
    nebulaKindSchema[u"enum"_s] = nebulaNames;
    add({.name = u"nebula.create"_s,
         .description =
             u"Creates a nebula in a 3D scene: a cloud with depth to fly through, lit by the suns and lamps around "
             u"it. storm has lightning inside, which strikes entities with a LightningTarget component at random: "
             u"their scripts hear onLightning(point, strength, nebula). Change it with component.setField on its "
             u"Nebula; the entity's rotation and scale turn and stretch it. While editing, lightning flashes only in "
             u"a selected nebula. Without a parent it appears ahead of the scene's middle. Returns its ID."_s,
         .parameters = objectSchema(
             {{.name = u"kind"_s, .schema = nebulaKindSchema, .required = true},
              {.name = u"name"_s, .schema = propertySchema(u"string"_s, u"Its name."_s), .required = false},
              {.name = u"parent"_s,
               .schema = idParameter(u"The parent's ID; empty or left out for the root."_s),
               .required = false}})},
        [this, parentParameter](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<entt::entity> parent = parentParameter(parameters);
            if (!parent)
            {
                return Unexpected<Error>{parent.error()};
            }
            Scene::Scene& scene = m_deps.world.scene();
            if (Scene::is2D(scene))
            {
                return fail(ErrorCode::InvalidArgument, "nebulas are for 3D scenes");
            }
            const std::string kindName = parameters.value(u"kind").toString().toStdString();
            const std::optional<NebulaKind> kind = nebulaKind(kindName);
            if (!kind)
            {
                return fail(ErrorCode::InvalidArgument, std::format("there's no nebula \"{}\"", kindName));
            }
            const std::string name =
                parameters.value(u"name").toString(QString::fromStdString(std::string{kind->label})).toStdString();
            const entt::entity entity = scene.create(name);
            Math::Transform transform;
            if (*parent == entt::null)
            {
                // Seen whole from the middle of the scene, rather than around it.
                transform.position = {0.0F, 0.5F * kind->nebula.size.y, 1.2F * kind->nebula.size.z};
            }
            m_deps.world.hierarchy().add(entity, transform, *parent);
            scene.registry().emplace<Effects::Nebula>(entity, kind->nebula);
            m_deps.world.markChanged();
            auto made = std::make_shared<std::vector<Scene::EntityRecord>>(snapshot(entity));
            return CommandOutcome{.result = QJsonObject{{u"id"_s, text(scene.idOf(entity))}},
                                  .undoStep = UndoStep{.label = u"Create "_s + QString::fromStdString(name),
                                                       .undo = [this, made] { destroyAll(*made); },
                                                       .redo =
                                                           [this, made]
                                                       {
                                                           restore(*made);
                                                       }}};
        });

    add({.name = u"entity.delete"_s,
         .description = u"Deletes an entity and every entity under it."_s,
         .parameters = objectSchema({idSchema(u"The entity's ID."_s, true)})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            if (!entity)
            {
                return Unexpected<Error>{entity.error()};
            }
            auto removed = std::make_shared<std::vector<Scene::EntityRecord>>(snapshot(*entity));
            const QString name = QString::fromStdString(removed->front().name);
            destroyAll(*removed);
            return CommandOutcome{.result = {},
                                  .undoStep = UndoStep{.label = u"Delete "_s + name,
                                                       .undo = [this, removed] { restore(*removed); },
                                                       .redo =
                                                           [this, removed]
                                                       {
                                                           destroyAll(*removed);
                                                       }}};
        });

    add({.name = u"entity.duplicate"_s,
         .description = u"Copies an entity and every entity under it, with new IDs, under the same parent. Returns "
                        u"the copy's ID."_s,
         .parameters = objectSchema({idSchema(u"The entity's ID."_s, true)})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            if (!entity)
            {
                return Unexpected<Error>{entity.error()};
            }
            auto copy = std::make_shared<std::vector<Scene::EntityRecord>>(snapshot(*entity));
            // New IDs, and every reference to an entity of the copy (its children's parents) pointed at the new one.
            Scene::renumberEntities(m_deps.components, *copy, [this] { return m_deps.world.newEntityId(); });
            restore(*copy);
            return CommandOutcome{.result = QJsonObject{{u"id"_s, text(copy->front().id)}},
                                  .undoStep =
                                      UndoStep{.label = u"Duplicate "_s + QString::fromStdString(copy->front().name),
                                               .undo = [this, copy] { destroyAll(*copy); },
                                               .redo =
                                                   [this, copy]
                                               {
                                                   restore(*copy);
                                               }}};
        });

    add({.name = u"entity.rename"_s,
         .description = u"Renames an entity."_s,
         .parameters = objectSchema(
             {idSchema(u"The entity's ID."_s, true),
              {.name = u"name"_s, .schema = propertySchema(u"string"_s, u"The new name."_s), .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            if (!entity)
            {
                return Unexpected<Error>{entity.error()};
            }
            Scene::Scene& scene = m_deps.world.scene();
            const EntityId id = scene.idOf(*entity);
            const std::string before = nameOf(scene, *entity);
            const std::string after = parameters.value(u"name").toString().toStdString();
            const auto setName = [this, id](const std::string& name)
            {
                if (const entt::entity target = find(id); target != entt::null)
                {
                    m_deps.world.scene().registry().emplace_or_replace<Scene::NameComponent>(
                        target, Scene::NameComponent{name});
                    m_deps.world.markChanged();
                }
            };
            setName(after);
            return CommandOutcome{.result = {},
                                  .undoStep = UndoStep{.label = u"Rename "_s + QString::fromStdString(before),
                                                       .undo = [setName, before] { setName(before); },
                                                       .redo =
                                                           [setName, after]
                                                       {
                                                           setName(after);
                                                       }}};
        });

    // The gizmos' command: one undo step per drag. While dragging, `preview` steps move the entity without touching
    // the history; the last step names the transform the drag began from in `from`, so undo goes back there at once.
    const auto transformSchema = [](const QString& description)
    {
        QJsonObject schema = objectSchema(
            {{.name = u"position"_s, .schema = propertySchema(u"array"_s, u"Local position: 3 numbers (metres)."_s)},
             {.name = u"rotation"_s,
              .schema = propertySchema(u"array"_s, u"Local rotation: a quaternion, 4 numbers (x, y, z, w)."_s)},
             {.name = u"scale"_s, .schema = propertySchema(u"array"_s, u"Local scale: 3 numbers."_s)}});
        schema.insert(u"description", description);
        return schema;
    };
    add({.name = u"entity.setTransform"_s,
         .description = u"Sets an entity's local transform (any of position, rotation, scale; the rest is kept). "
                        u"preview: apply without recording an undo step (while dragging). from: the transform undo "
                        u"goes back to (where a drag began); by default the one before this call."_s,
         .parameters = objectSchema(
             {idSchema(u"The entity's ID."_s, true),
              {.name = u"position"_s, .schema = propertySchema(u"array"_s, u"Local position: 3 numbers (metres)."_s)},
              {.name = u"rotation"_s,
               .schema = propertySchema(u"array"_s, u"Local rotation: a quaternion, 4 numbers (x, y, z, w)."_s)},
              {.name = u"scale"_s, .schema = propertySchema(u"array"_s, u"Local scale: 3 numbers."_s)},
              {.name = u"preview"_s, .schema = propertySchema(u"boolean"_s, u"Apply without an undo step."_s)},
              {.name = u"from"_s, .schema = transformSchema(u"What undo restores."_s)}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            if (!entity)
            {
                return Unexpected<Error>{entity.error()};
            }
            Scene::Scene& scene = m_deps.world.scene();
            const auto* local = scene.registry().try_get<Scene::LocalTransform>(*entity);
            if (local == nullptr)
            {
                return fail(ErrorCode::NotFound, "the entity has no LocalTransform");
            }
            const Math::Transform before = local->value;
            Result<Math::Transform> after = transformFromJson(parameters, before);
            if (!after)
            {
                return Unexpected<Error>{after.error()};
            }
            Result<Math::Transform> from = parameters.contains(u"from")
                                               ? transformFromJson(parameters.value(u"from").toObject(), before)
                                               : Result<Math::Transform>{before};
            if (!from)
            {
                return fail(ErrorCode::InvalidArgument, "from: " + from.error().message);
            }
            const EntityId id = scene.idOf(*entity);
            // `announce`: say the scene changed (the docks rebuild). Not for previews: a drag would rebuild the
            // Hierarchy and Inspector every frame; they catch up with the final step.
            const auto setTransform = [this, id](const Math::Transform& to, bool announce)
            {
                const entt::entity target = find(id);
                if (target == entt::null)
                {
                    return;
                }
                if (auto* transform = m_deps.world.scene().registry().try_get<Scene::LocalTransform>(target))
                {
                    transform->value = to;
                    m_deps.world.hierarchy().markDirty(target); // the world transform follows at the next update
                    if (announce)
                    {
                        m_deps.world.markChanged();
                    }
                }
            };
            const bool preview = parameters.value(u"preview").toBool();
            setTransform(*after, !preview);
            if (preview)
            {
                return CommandOutcome{};
            }
            return CommandOutcome{.result = {},
                                  .undoStep =
                                      UndoStep{.label = u"Move "_s + QString::fromStdString(nameOf(scene, *entity)),
                                               .undo = [setTransform, start = *from] { setTransform(start, true); },
                                               .redo =
                                                   [setTransform, end = *after]
                                               {
                                                   setTransform(end, true);
                                               }}};
        });

    add({.name = u"entity.setParent"_s,
         .description = u"Hangs an entity under another, or at the root; its local transform is kept."_s,
         .parameters = objectSchema({idSchema(u"The entity's ID."_s, true),
                                     {.name = u"parent"_s,
                                      .schema = idParameter(u"The new parent's ID; empty for the root."_s),
                                      .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            if (!entity)
            {
                return Unexpected<Error>{entity.error()};
            }
            Scene::Scene& scene = m_deps.world.scene();
            Scene::Scene::Registry& registry = scene.registry();
            if (!registry.all_of<Scene::LocalTransform>(*entity))
            {
                return fail(ErrorCode::InvalidArgument, "the entity has no transform");
            }
            entt::entity parent = entt::null;
            if (!parameters.value(u"parent").toString().isEmpty())
            {
                Result<entt::entity> found = entityParameter(parameters, u"parent"_s);
                if (!found)
                {
                    return Unexpected<Error>{found.error()};
                }
                if (!registry.all_of<Scene::LocalTransform>(*found))
                {
                    return fail(ErrorCode::InvalidArgument, "the new parent has no transform");
                }
                // The hierarchy asserts on cycles; a command reports them instead.
                for (entt::entity up = *found; up != entt::null;)
                {
                    if (up == *entity)
                    {
                        return fail(ErrorCode::InvalidArgument, "an entity can't hang under itself or its children");
                    }
                    const auto* next = registry.try_get<Scene::Parent>(up);
                    up = next != nullptr ? next->entity : entt::null;
                }
                parent = *found;
            }
            const auto* old = registry.try_get<Scene::Parent>(*entity);
            const EntityId id = scene.idOf(*entity);
            const EntityId before = old != nullptr ? scene.idOf(old->entity) : EntityId{};
            const EntityId after = parent != entt::null ? scene.idOf(parent) : EntityId{};
            const auto setParent = [this, id](EntityId target)
            {
                const entt::entity moved = find(id);
                if (moved != entt::null)
                {
                    m_deps.world.hierarchy().setParent(moved, target.isValid() ? find(target) : entt::null);
                    m_deps.world.markChanged();
                }
            };
            setParent(after);
            return CommandOutcome{.result = {},
                                  .undoStep =
                                      UndoStep{.label = u"Move "_s + QString::fromStdString(nameOf(scene, *entity)),
                                               .undo = [setParent, before] { setParent(before); },
                                               .redo =
                                                   [setParent, after]
                                               {
                                                   setParent(after);
                                               }}};
        });

    const SchemaProperty componentSchema{
        .name = u"component"_s,
        .schema = propertySchema(u"string"_s, u"The component's name, e.g. LocalTransform (component.list)."_s),
        .required = true};

    add({.name = u"component.add"_s,
         .description = u"Adds a component with its default values to an entity."_s,
         .parameters = objectSchema({idSchema(u"The entity's ID."_s, true), componentSchema})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            Result<const Scene::ComponentDesc*> desc = componentParameter(parameters);
            if (!entity || !desc)
            {
                return Unexpected<Error>{!entity ? entity.error() : desc.error()};
            }
            if ((*desc)->name == c_parentName)
            {
                return fail(ErrorCode::InvalidArgument, "use entity.setParent to give an entity a parent");
            }
            if ((*desc)->has(m_deps.world.scene().registry(), *entity))
            {
                return fail(ErrorCode::AlreadyExists, std::format("the entity has a {} already", (*desc)->name));
            }
            const EntityId id = m_deps.world.scene().idOf(*entity);
            const Scene::ComponentDesc* component = *desc;
            addComponent(*component, *entity);
            return CommandOutcome{.result = {},
                                  .undoStep =
                                      UndoStep{.label = u"Add "_s + QString::fromStdString(component->name),
                                               .undo =
                                                   [this, id, component]
                                               {
                                                   if (const entt::entity target = find(id); target != entt::null)
                                                   {
                                                       removeComponent(*component, target);
                                                   }
                                               },
                                               .redo =
                                                   [this, id, component]
                                               {
                                                   if (const entt::entity target = find(id); target != entt::null)
                                                   {
                                                       addComponent(*component, target);
                                                   }
                                               }}};
        });

    add({.name = u"component.remove"_s,
         .description = u"Removes a component from an entity."_s,
         .parameters = objectSchema({idSchema(u"The entity's ID."_s, true), componentSchema})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            Result<const Scene::ComponentDesc*> desc = componentParameter(parameters);
            if (!entity || !desc)
            {
                return Unexpected<Error>{!entity ? entity.error() : desc.error()};
            }
            Scene::Scene& scene = m_deps.world.scene();
            const Scene::ComponentDesc* component = *desc;
            if (!component->has(scene.registry(), *entity))
            {
                return fail(ErrorCode::NotFound, std::format("the entity has no {}", component->name));
            }
            if (component->name == c_transformName &&
                (scene.registry().all_of<Scene::Parent>(*entity) || !childrenOf(*entity).empty()))
            {
                return fail(
                    ErrorCode::InvalidArgument,
                    "a transform with a parent or children can't be removed; move the entity to the root first");
            }
            const EntityId id = scene.idOf(*entity);
            const Scene::FieldTable fields =
                Scene::toFieldTable(*component, component->get(scene.registry(), *entity), scene);
            removeComponent(*component, *entity);
            return CommandOutcome{.result = {},
                                  .undoStep =
                                      UndoStep{.label = u"Remove "_s + QString::fromStdString(component->name),
                                               .undo =
                                                   [this, id, component, fields]
                                               {
                                                   const entt::entity target = find(id);
                                                   if (target == entt::null)
                                                   {
                                                       return;
                                                   }
                                                   addComponent(*component, target);
                                                   std::vector<std::string> warnings;
                                                   Scene::Scene& current = m_deps.world.scene();
                                                   static_cast<void>(Scene::fromFieldTable(
                                                       *component, component->getOrEmplace(current.registry(), target),
                                                       fields, current, warnings));
                                                   if (component->name == c_transformName)
                                                   {
                                                       m_deps.world.hierarchy().markDirty(target);
                                                   }
                                               },
                                               .redo =
                                                   [this, id, component]
                                               {
                                                   if (const entt::entity target = find(id); target != entt::null)
                                                   {
                                                       removeComponent(*component, target);
                                                   }
                                               }}};
        });

    add({.name = u"component.setField"_s,
         .description = u"Sets one field of an entity's component; the value's shape follows the field's type "
                        u"(component.list): a number, true/false, text, or an array of 3 or 4 numbers. preview: "
                        u"apply without recording an undo step (while dragging a value). from: the value undo goes "
                        u"back to (where a drag began); by default the one before this call."_s,
         .parameters = objectSchema(
             {idSchema(u"The entity's ID."_s, true),
              componentSchema,
              {.name = u"field"_s, .schema = propertySchema(u"string"_s, u"The field's name."_s), .required = true},
              {.name = u"value"_s, .schema = propertySchema(QString{}, u"The new value."_s), .required = true},
              {.name = u"preview"_s, .schema = propertySchema(u"boolean"_s, u"Apply without an undo step."_s)},
              {.name = u"from"_s, .schema = propertySchema(QString{}, u"What undo restores, shaped as value."_s)}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            Result<const Scene::ComponentDesc*> desc = componentParameter(parameters);
            if (!entity || !desc)
            {
                return Unexpected<Error>{!entity ? entity.error() : desc.error()};
            }
            const Scene::ComponentDesc* component = *desc;
            const std::string fieldName = parameters.value(u"field").toString().toStdString();
            const auto field = std::ranges::find_if(component->fields, [&fieldName](const Scene::FieldDesc& candidate)
                                                    { return candidate.name == fieldName; });
            if (field == component->fields.end())
            {
                return fail(ErrorCode::NotFound, std::format("{} has no field '{}'", component->name, fieldName));
            }
            Scene::Scene& scene = m_deps.world.scene();
            if (!component->has(scene.registry(), *entity))
            {
                return fail(ErrorCode::NotFound, std::format("the entity has no {}", component->name));
            }
            Result<Scene::FieldValue> value = fromJson(parameters.value(u"value"), field->type);
            if (!value)
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("{}.{}: {}", component->name, fieldName, value.error().message));
            }
            const Scene::FieldDesc* fieldDesc = &*field;
            Scene::FieldValue before = fieldDesc->get(component->get(scene.registry(), *entity), scene);
            if (parameters.contains(u"from"))
            {
                Result<Scene::FieldValue> from = fromJson(parameters.value(u"from"), field->type);
                if (!from)
                {
                    return fail(ErrorCode::InvalidArgument,
                                std::format("{}.{}: from: {}", component->name, fieldName, from.error().message));
                }
                before = std::move(*from);
            }
            const EntityId id = scene.idOf(*entity);
            // `announce`: say the scene changed (the docks rebuild). Not for previews: dragging a value would rebuild
            // the Inspector under the cursor at every move; the viewports read the scene each frame anyway, and the
            // final step announces it.
            const auto setValue = [this, id, component, fieldDesc](const Scene::FieldValue& to,
                                                                   bool announce) -> Result<void>
            {
                const entt::entity target = find(id);
                if (target == entt::null || !component->has(m_deps.world.scene().registry(), target))
                {
                    return fail(ErrorCode::NotFound, "the entity or its component is gone");
                }
                Result<void> set = fieldDesc->set(component->getOrEmplace(m_deps.world.scene().registry(), target), to,
                                                  m_deps.world.scene());
                if (set && component->name == c_transformName)
                {
                    m_deps.world.hierarchy().markDirty(target); // the world transform follows at the next update
                }
                if (announce)
                {
                    m_deps.world.markChanged();
                }
                return set;
            };
            const bool preview = parameters.value(u"preview").toBool();
            if (Result<void> set = setValue(*value, !preview); !set)
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("{}.{}: {}", component->name, fieldName, set.error().message));
            }
            if (preview)
            {
                return CommandOutcome{};
            }
            const Scene::FieldValue after = *value;
            return CommandOutcome{
                .result = {},
                .undoStep =
                    UndoStep{.label = QString::fromStdString(std::format("Set {}.{}", component->name, fieldName)),
                             .undo = [setValue, before] { static_cast<void>(setValue(before, true)); },
                             .redo =
                                 [setValue, after]
                             {
                                 static_cast<void>(setValue(after, true));
                             }}};
        });

    add({.name = u"selection.set"_s,
         .description = u"Selects entities by ID (an empty list selects nothing). Not recorded in the history."_s,
         .parameters = objectSchema(
             {{.name = u"ids"_s, .schema = propertySchema(u"array"_s, u"The entities' IDs."_s), .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            std::vector<EntityId> ids;
            for (const QJsonValue& value : parameters.value(u"ids").toArray())
            {
                Result<EntityId> id = parseId(value.toString());
                if (!id || find(*id) == entt::null)
                {
                    return fail(ErrorCode::NotFound,
                                std::format("no entity {} in the scene", value.toString().toStdString()));
                }
                ids.push_back(*id);
            }
            m_selection = std::move(ids);
            return CommandOutcome{};
        });

    add({.name = u"selection.get"_s, .description = u"The selected entities' IDs."_s, .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            QJsonArray ids;
            for (const EntityId id : selection())
            {
                ids.append(text(id));
            }
            return CommandOutcome{.result = QJsonObject{{u"ids"_s, ids}}};
        });

    add({.name = u"scene.hierarchy"_s,
         .description = u"The scene's saved entities as a tree: each with its ID, name and children."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            Scene::Scene& scene = m_deps.world.scene();
            std::vector<std::pair<EntityId, entt::entity>> roots;
            for (const auto [entity, id] : scene.registry().view<Scene::IdComponent>().each())
            {
                const auto* parent = scene.registry().try_get<Scene::Parent>(entity);
                if (parent == nullptr || !scene.contains(parent->entity))
                {
                    roots.emplace_back(id.id, entity);
                }
            }
            std::ranges::sort(roots, {}, &std::pair<EntityId, entt::entity>::first);
            QJsonArray tree;
            for (const auto& [id, entity] : roots)
            {
                tree.append(describeTree(entity));
            }
            return CommandOutcome{.result = QJsonObject{{u"entities"_s, tree}}};
        });

    add({.name = u"entity.get"_s,
         .description = u"An entity's name, parent and components with every field's value."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema({idSchema(u"The entity's ID."_s, true)})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            Result<entt::entity> entity = entityParameter(parameters, u"id"_s);
            if (!entity)
            {
                return Unexpected<Error>{entity.error()};
            }
            return CommandOutcome{.result = describeEntity(*entity)};
        });

    // A component's (or setting's) fields as component.list describes them.
    const auto describe = [](const Scene::ComponentDesc& desc)
    {
        QJsonArray fields;
        for (const Scene::FieldDesc& field : desc.fields)
        {
            QJsonObject entry{{u"name"_s, QString::fromStdString(field.name)}, {u"type"_s, fieldTypeName(field.type)}};
            if (!field.assetKind.empty())
            {
                entry.insert(u"assetKind"_s, QString::fromStdString(field.assetKind)); // mesh, material, texture, ...
            }
            if (!field.enumNames.empty())
            {
                QJsonArray values;
                for (const std::string& value : field.enumNames)
                {
                    values.append(QString::fromStdString(value));
                }
                entry.insert(u"values"_s, values);
            }
            fields.append(entry);
        }
        return QJsonObject{{u"name"_s, QString::fromStdString(desc.name)},
                           {u"version"_s, static_cast<qint64>(desc.version)},
                           {u"fields"_s, fields}};
    };
    add({.name = u"component.list"_s,
         .description =
             u"Every component the editor knows: its fields with their types (and an enum's values; an asset "
             u"field's assetKind: mesh, material, texture, script, sound or font); and "
             u"the scene settings (settings), changed with scene.setSetting."_s,
         .kind = CommandKind::Query},
        [this, describe](const QJsonObject&) -> Result<CommandOutcome>
        {
            QJsonArray list;
            QJsonArray settings;
            for (const Scene::ComponentDesc& desc : m_deps.components.components())
            {
                (desc.setting ? settings : list).append(describe(desc));
            }
            return CommandOutcome{.result = QJsonObject{{u"components"_s, list}, {u"settings"_s, settings}}};
        });

    // Scene settings: one value per scene, not on an entity (the Environment, the audio buses' mix).
    add({.name = u"scene.settings"_s,
         .description = u"The scene's settings and their values: Environment (the sun's angles, colour and strength, "
                        u"the exposure, 2D or 3D), Navigation (the agent the navigation mesh is for) and, with sound, "
                        u"MasterBus, MusicBus, EffectsBus, UiBus and "
                        u"VoiceBus (each bus's ducking and effects)."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            QJsonObject settings;
            for (const Scene::ComponentDesc& desc : m_deps.components.components())
            {
                if (!desc.setting || desc.settingDefault == nullptr)
                {
                    continue;
                }
                const void* value = Scene::settingValue(desc, m_deps.world.scene());
                QJsonObject fields;
                for (const Scene::FieldDesc& field : desc.fields)
                {
                    fields.insert(QString::fromStdString(field.name), toJson(field.get(value, m_deps.world.scene())));
                }
                settings.insert(QString::fromStdString(desc.name), fields);
            }
            return CommandOutcome{.result = settings};
        });
    add({.name = u"scene.setSetting"_s,
         .description = u"Sets one field of a scene setting, e.g. setting Environment, field sunElevation, value 40. "
                        u"preview: apply without recording an undo step (while dragging a value). from: the value "
                        u"undo goes back to (where a drag began); by default the one before this call."_s,
         .parameters = objectSchema(
             {{.name = u"setting"_s,
               .schema = propertySchema(
                   u"string"_s,
                   u"The setting: Environment, Navigation, MasterBus, MusicBus, EffectsBus, UiBus or VoiceBus."_s),
               .required = true},
              {.name = u"field"_s, .schema = propertySchema(u"string"_s, u"The field's name."_s), .required = true},
              {.name = u"value"_s, .schema = propertySchema(QString{}, u"The new value."_s), .required = true},
              {.name = u"preview"_s, .schema = propertySchema(u"boolean"_s, u"Apply without an undo step."_s)},
              {.name = u"from"_s, .schema = propertySchema(QString{}, u"What undo restores, shaped as value."_s)}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const std::string settingName = parameters.value(u"setting").toString().toStdString();
            const Scene::ComponentDesc* desc = m_deps.components.find(settingName);
            if (desc == nullptr || !desc->setting || desc->settingOf == nullptr)
            {
                return fail(ErrorCode::NotFound, std::format("no scene setting '{}'", settingName));
            }
            const std::string fieldName = parameters.value(u"field").toString().toStdString();
            const auto field = std::ranges::find_if(desc->fields, [&fieldName](const Scene::FieldDesc& candidate)
                                                    { return candidate.name == fieldName; });
            if (field == desc->fields.end())
            {
                return fail(ErrorCode::NotFound, std::format("{} has no field '{}'", settingName, fieldName));
            }
            Result<Scene::FieldValue> value = fromJson(parameters.value(u"value"), field->type);
            if (!value)
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("{}.{}: {}", settingName, fieldName, value.error().message));
            }
            const Scene::FieldDesc* fieldDesc = &*field;
            Scene::FieldValue before =
                fieldDesc->get(Scene::settingValue(*desc, m_deps.world.scene()), m_deps.world.scene());
            if (parameters.contains(u"from"))
            {
                Result<Scene::FieldValue> from = fromJson(parameters.value(u"from"), field->type);
                if (!from)
                {
                    return fail(ErrorCode::InvalidArgument,
                                std::format("{}.{}: from: {}", settingName, fieldName, from.error().message));
                }
                before = std::move(*from);
            }
            // `announce`: as in component.setField, not for previews, or the dock would rebuild under the mouse.
            const auto setValue = [this, desc, fieldDesc](const Scene::FieldValue& to, bool announce) -> Result<void>
            {
                // The scene's own value from here on (made with the defaults if it had none), so files keep it.
                if (Result<void> set = fieldDesc->set(desc->settingOf(m_deps.world.scene()), to, m_deps.world.scene());
                    !set)
                {
                    return set;
                }
                if (announce)
                {
                    m_deps.world.markChanged();
                }
                return {};
            };
            const bool preview = parameters.value(u"preview").toBool();
            if (Result<void> set = setValue(*value, !preview); !set)
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("{}.{}: {}", settingName, fieldName, set.error().message));
            }
            if (preview)
            {
                return CommandOutcome{};
            }
            const Scene::FieldValue after = *value;
            return CommandOutcome{
                .result = {},
                .undoStep = UndoStep{.label = QString::fromStdString(std::format("Set {}.{}", settingName, fieldName)),
                                     .undo = [setValue, before] { static_cast<void>(setValue(before, true)); },
                                     .redo =
                                         [setValue, after]
                                     {
                                         static_cast<void>(setValue(after, true));
                                     }}};
        });
    add({.name = u"scene.randomizeSky"_s,
         .description = u"Makes up the scene's stars, nebulas and their colours from a number, in one undo step; the "
                        u"kind of sky, the sun and the moon stay. Returns the seed: the same one gives the same sky."_s,
         .parameters = objectSchema(
             {{.name = u"seed"_s, .schema = propertySchema(u"integer"_s, u"0 to 16777215; left out: a random one."_s)},
              {.name = u"keepColors"_s,
               .schema = propertySchema(u"boolean"_s, u"Only move everything; keep the colours and amounts."_s)}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            constexpr double c_mostSeed = 16777215.0;
            const QJsonValue given = parameters.value(u"seed");
            const double number = given.toDouble();
            if (number < 0.0 || number > c_mostSeed)
            {
                return fail(ErrorCode::InvalidArgument, "the seed goes from 0 to 16777215");
            }
            const std::uint32_t seed =
                given.isUndefined() ? Math::Random::fromEntropy().nextU32() >> 8U : static_cast<std::uint32_t>(number);
            const Scene::Environment before = Scene::environment(m_deps.world.scene());
            const Scene::Environment after =
                Scene::randomSky(seed, before, parameters.value(u"keepColors").toBool(false));
            const auto apply = [this](const Scene::Environment& environment)
            {
                Scene::setEnvironment(m_deps.world.scene(), environment);
                m_deps.world.markChanged();
            };
            apply(after);
            return CommandOutcome{.result = QJsonObject{{u"seed"_s, static_cast<double>(seed)}},
                                  .undoStep = UndoStep{.label = u"Random sky"_s,
                                                       .undo = [apply, before] { apply(before); },
                                                       .redo =
                                                           [apply, after]
                                                       {
                                                           apply(after);
                                                       }}};
        });
    QJsonObject presetSchema = propertySchema(u"string"_s, u"Which sky."_s);
    QJsonArray presetNames;
    for (const std::string_view name : Scene::c_skyPresetNames)
    {
        presetNames.append(QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())));
    }
    presetSchema.insert(u"enum", presetNames);
    add({.name = u"scene.setSky"_s,
         .description = u"Gives the scene a ready-made sky in one undo step: the sun, stars, Milky Way, nebulas, moon "
                        u"and exposure of the Environment setting. Everything else in it stays; change single values "
                        u"with scene.setSetting afterwards."_s,
         .parameters = objectSchema({{.name = u"preset"_s, .schema = presetSchema, .required = true}})},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const std::string name = parameters.value(u"preset").toString().toStdString();
            const auto found = std::ranges::find(Scene::c_skyPresetNames, name);
            if (found == Scene::c_skyPresetNames.end())
            {
                return fail(ErrorCode::InvalidArgument, std::format("no ready-made sky '{}'", name));
            }
            const auto preset = static_cast<Scene::SkyPreset>(found - Scene::c_skyPresetNames.begin());
            const Scene::Environment before = Scene::environment(m_deps.world.scene());
            const Scene::Environment after = Scene::skyPreset(preset, before);
            const auto apply = [this](const Scene::Environment& environment)
            {
                Scene::setEnvironment(m_deps.world.scene(), environment);
                m_deps.world.markChanged();
            };
            apply(after);
            return CommandOutcome{.result = {},
                                  .undoStep = UndoStep{.label = QString::fromStdString(std::format("Sky: {}", name)),
                                                       .undo = [apply, before] { apply(before); },
                                                       .redo =
                                                           [apply, after]
                                                       {
                                                           apply(after);
                                                       }}};
        });
}
} // namespace Meow2::Editor
