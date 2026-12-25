/// @file
/// @brief AssetCommands' animation commands (`animation.*`; AssetCommands.h), apart from the material and texture ones.

#include "Commands/CommandSchema.h"
#include "Editing/AssetCommands.h"

#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Assets/AssetManager.h>

#include <optional>
#include <QJsonArray>
#include <QJsonObject>
#include <utility>
#include <vector>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
/// @brief An animation parameter.
QJsonObject animationParameter()
{
    return propertySchema(u"string"_s, u"The animation's asset ID (animation.list)."_s);
}

/// @brief A list of events as commands give it: `[{"time": 0.4, "name": "step"}]`.
QJsonArray eventsJson(const std::vector<Assets::AnimationEventMark>& events)
{
    QJsonArray list;
    for (const Assets::AnimationEventMark& event : events)
    {
        list.append(
            QJsonObject{{u"time"_s, static_cast<double>(event.time)}, {u"name"_s, QString::fromStdString(event.name)}});
    }
    return list;
}
} // namespace

void AssetCommands::registerAnimationCommands()
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        m_names.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
    };
    /// The animation a parameter names, which must be one of a model in the project.
    const auto animationOf = [this](const QJsonObject& parameters) -> Result<AssetId>
    {
        const Result<Uuid> uuid = Uuid::parse(parameters.value(u"animation").toString().toStdString());
        Result<AssetId> id = uuid ? AssetId::fromUuid(*uuid) : Result<AssetId>{Unexpected<Error>{uuid.error()}};
        if (!id)
        {
            return id;
        }
        const std::optional<Assets::SubAssetRecord> record = m_deps.assets.findSubAsset(*id);
        if (!record || record->kind != Assets::SubAssetKind::Animation)
        {
            return fail(ErrorCode::NotFound, "no model has this animation");
        }
        return id;
    };

    add({.name = u"animation.info"_s,
         .description =
             u"An animation's name, its length in seconds (when a scene has loaded it) and its events: named "
             u"moments that call onAnimationEvent(name) in the scripts of the Animator's entity."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema({{.name = u"animation"_s, .schema = animationParameter(), .required = true}})},
        [this, animationOf](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<AssetId> id = animationOf(parameters);
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            QJsonObject result{{u"name"_s, QString::fromStdString(m_deps.assets.findSubAsset(*id)->name)},
                               {u"events"_s, eventsJson(m_deps.assets.animationEvents(*id))}};
            if (const auto clip = m_deps.world.animationLibrary().clip(*id))
            {
                result.insert(u"seconds"_s, static_cast<double>(clip->duration));
            }
            return CommandOutcome{.result = result};
        });

    QJsonObject event = objectSchema(
        {{.name = u"time"_s,
          .schema = propertySchema(u"number"_s, u"Seconds from the animation's start."_s),
          .required = true},
         {.name = u"name"_s, .schema = propertySchema(u"string"_s, u"What scripts get."_s), .required = true}});
    QJsonObject events = propertySchema(u"array"_s, u"All of its events; an empty list removes them."_s);
    events.insert(u"items"_s, event);
    add({.name = u"animation.setEvents"_s,
         .description = u"Replaces an animation's events (saved in its model's .meta). Undoable."_s,
         .parameters = objectSchema({{.name = u"animation"_s, .schema = animationParameter(), .required = true},
                                     {.name = u"events"_s, .schema = events, .required = true}})},
        [this, animationOf](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const Result<AssetId> id = animationOf(parameters);
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            const auto clip = m_deps.world.animationLibrary().clip(*id);
            std::vector<Assets::AnimationEventMark> after;
            const QJsonArray given = parameters.value(u"events").toArray();
            for (const QJsonValue& entry : given)
            {
                const double time = entry.toObject().value(u"time").toDouble(-1.0);
                const QString name = entry.toObject().value(u"name").toString().trimmed();
                if (!(time >= 0.0) || (clip != nullptr && time > static_cast<double>(clip->duration) + 1e-3))
                {
                    return fail(ErrorCode::InvalidArgument, "an event's time must be within the animation");
                }
                if (name.isEmpty())
                {
                    return fail(ErrorCode::InvalidArgument, "an event needs a name");
                }
                after.push_back({.time = static_cast<float>(time), .name = name.toStdString()});
            }
            const std::vector<Assets::AnimationEventMark> before = m_deps.assets.animationEvents(*id);
            const AssetId animation = *id;
            const auto apply = [this, animation](const std::vector<Assets::AnimationEventMark>& marks) -> Result<void>
            {
                Result<void> written = m_deps.assets.setAnimationEvents(animation, marks);
                if (written)
                {
                    m_deps.world.refreshAnimationEvents(animation);
                    ++m_revision;
                }
                else
                {
                    MEOW2_LOG_ERROR(m_deps.log, "Animation events not written: {}", written.error());
                }
                return written;
            };
            if (Result<void> written = apply(after); !written)
            {
                return Unexpected<Error>{written.error()};
            }
            const QString name = QString::fromStdString(m_deps.assets.findSubAsset(animation)->name);
            return CommandOutcome{.undoStep = UndoStep{.label = u"Change events of "_s + name,
                                                       .undo = [apply, before] { static_cast<void>(apply(before)); },
                                                       .redo =
                                                           [apply, after]
                                                       {
                                                           static_cast<void>(apply(after));
                                                       }}};
        });

    add({.name = u"animation.preview"_s,
         .description =
             u"Shows an animated model in the scene view as an animation has it at one moment, without Play and "
             u"without changing the scene (a screenshot then shows it). animation.stopPreview ends it; so does Play."_s,
         .kind = CommandKind::Query, // nothing in the project changes, so nothing to undo
         .parameters = objectSchema(
             {{.name = u"entity"_s,
               .schema = propertySchema(u"string"_s, u"The entity with the Animator."_s),
               .required = true},
              {.name = u"animation"_s, .schema = animationParameter(), .required = true},
              {.name = u"time"_s, .schema = propertySchema(u"number"_s, u"Seconds from its start (0)."_s)}})},
        [this, animationOf](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            if (m_deps.world.playing())
            {
                return fail(ErrorCode::InvalidArgument, "the scene is playing");
            }
            const Result<AssetId> id = animationOf(parameters);
            if (!id)
            {
                return Unexpected<Error>{id.error()};
            }
            const Result<Uuid> uuid = Uuid::parse(parameters.value(u"entity").toString().toStdString());
            const Result<EntityId> named =
                uuid ? EntityId::fromUuid(*uuid) : Result<EntityId>{Unexpected<Error>{uuid.error()}};
            const entt::entity entity =
                named ? m_deps.world.scene().find(*named).value_or(entt::entity{entt::null}) : entt::entity{entt::null};
            if (entity == entt::null || !m_deps.world.scene().registry().all_of<Animation::Animator>(entity))
            {
                return fail(ErrorCode::NotFound, "no such entity with an Animator");
            }
            if (m_deps.world.animationLibrary().clip(*id) == nullptr)
            {
                return fail(ErrorCode::NotFound, "the animation's model isn't in the scene");
            }
            m_deps.world.animations().setPreview(entity, *id,
                                                 static_cast<float>(parameters.value(u"time").toDouble(0.0)));
            return CommandOutcome{};
        });

    add({.name = u"animation.stopPreview"_s,
         .description = u"Ends animation.preview: the model is drawn as the scene has it again."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            m_deps.world.animations().setPreview(entt::null, {}, 0.0F);
            return CommandOutcome{};
        });
}
} // namespace Meow2::Editor
