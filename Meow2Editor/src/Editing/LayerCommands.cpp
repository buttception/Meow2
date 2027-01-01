/// @file
/// @brief LayerCommands (LayerCommands.h).

#include "Editing/LayerCommands.h"

#include "Commands/CommandSchema.h"
#include "Project/SceneDocument.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <QJsonArray>
#include <QJsonObject>
#include <string>
#include <utility>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

LayerCommands::LayerCommands(const LayerCommandsDeps& deps)
    : m_deps(deps)
{
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        const QString name = info.name;
        if (const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler)); !added)
        {
            MEOW2_LOG_ERROR(m_deps.log, "{}", added.error());
            return;
        }
        m_commandNames.push_back(name);
    };
    const auto notPlaying = [this]
    {
        return !m_deps.document.playing();
    };

    add({.name = u"physics.layers"_s,
         .description = u"The project's collision layers, \"Default\" first, each with the layers it passes through "
                        u"(ignores). An entity is put in one by a PhysicsLayer component on it or above it, and "
                        u"scripts' physics queries can be limited to some of them."_s,
         .kind = CommandKind::Query},
        [this](const QJsonObject&) -> Result<CommandOutcome>
        {
            const Result<Physics::CollisionLayers> layers =
                Physics::CollisionLayers::create(m_deps.document.project().collisionLayers);
            if (!layers)
            {
                return Unexpected<Error>{layers.error()};
            }
            // From the masks, so both layers of a pair list it, whichever one the file names it in.
            QJsonArray list;
            for (std::uint32_t i = 0; i < layers->count(); ++i)
            {
                QJsonArray ignores;
                for (std::uint32_t other = 0; other < layers->count(); ++other)
                {
                    if ((layers->masks().at(i) & (1U << other)) == 0)
                    {
                        ignores.append(QString::fromStdString(layers->names()[other]));
                    }
                }
                list.append(
                    QJsonObject{{u"name"_s, QString::fromStdString(layers->names()[i])}, {u"ignores"_s, ignores}});
            }
            return CommandOutcome{.result = QJsonObject{{u"layers"_s, list}}};
        });

    QJsonObject ignores = propertySchema(
        u"array"_s, u"The layers it passes through, by name; replaces the ones it has. Its own name makes its members "
                    u"pass through each other. Left out: unchanged, or none for a new layer."_s);
    ignores.insert(u"items", QJsonObject{{u"type"_s, u"string"_s}});
    add({.name = u"physics.setLayer"_s,
         .description = u"Adds a collision layer to the project, or changes which layers one passes through. Passing "
                        u"through is mutual. \"Default\" is always there and isn't changed itself: name it in the "
                        u"other layer's ignores."_s,
         .parameters = objectSchema(
             {{.name = u"name"_s, .schema = propertySchema(u"string"_s, u"The layer's name."_s), .required = true},
              {.name = u"ignores"_s, .schema = ignores}}),
         .isEnabled = notPlaying},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const std::string name = parameters.value(u"name").toString().trimmed().toStdString();
            std::vector<Physics::CollisionLayerDesc> layers = m_deps.document.project().collisionLayers;
            auto layer = std::ranges::find(layers, name, &Physics::CollisionLayerDesc::name);
            const bool isNew = layer == layers.end();
            if (isNew)
            {
                layer = layers.insert(layers.end(), Physics::CollisionLayerDesc{.name = name});
            }
            if (parameters.contains(u"ignores"))
            {
                layer->ignores.clear();
                for (const QJsonValue& other : parameters.value(u"ignores").toArray())
                {
                    layer->ignores.push_back(other.toString().toStdString());
                }
                // A pair may be named in the other layer instead: what isn't in the new list isn't ignored any more.
                for (Physics::CollisionLayerDesc& other : layers)
                {
                    if (other.name != name)
                    {
                        std::erase(other.ignores, name);
                    }
                }
            }
            return change(std::move(layers),
                          (isNew ? u"Add layer "_s : u"Change layer "_s) + QString::fromStdString(name));
        });

    add({.name = u"physics.removeLayer"_s,
         .description = u"Removes a collision layer from the project. Entities that name it are in \"Default\" then, "
                        u"with a warning when they play; scripts that name it get an error."_s,
         .parameters = objectSchema(
             {{.name = u"name"_s, .schema = propertySchema(u"string"_s, u"The layer's name."_s), .required = true}}),
         .isEnabled = notPlaying},
        [this](const QJsonObject& parameters) -> Result<CommandOutcome>
        {
            const std::string name = parameters.value(u"name").toString().toStdString();
            std::vector<Physics::CollisionLayerDesc> layers = m_deps.document.project().collisionLayers;
            if (std::erase_if(layers,
                              [&name](const Physics::CollisionLayerDesc& layer) { return layer.name == name; }) == 0)
            {
                return fail(ErrorCode::NotFound, std::format("there's no collision layer '{}' to remove", name));
            }
            for (Physics::CollisionLayerDesc& other : layers)
            {
                std::erase(other.ignores, name);
            }
            return change(std::move(layers), u"Remove layer "_s + QString::fromStdString(name));
        });
}

LayerCommands::~LayerCommands()
{
    for (const QString& name : m_commandNames)
    {
        m_deps.commands.remove(name);
    }
}

Result<CommandOutcome> LayerCommands::change(std::vector<Physics::CollisionLayerDesc> layers, QString label)
{
    std::vector<Physics::CollisionLayerDesc> before = m_deps.document.project().collisionLayers;
    if (layers == before)
    {
        return CommandOutcome{};
    }
    if (const Result<void> set = m_deps.document.setCollisionLayers(layers); !set)
    {
        return Unexpected<Error>{set.error()};
    }
    const auto apply = [this](const std::vector<Physics::CollisionLayerDesc>& list)
    {
        if (const Result<void> set = m_deps.document.setCollisionLayers(list); !set)
        {
            MEOW2_LOG_ERROR(m_deps.log, "Collision layers not written: {}", set.error());
        }
    };
    return CommandOutcome{.undoStep = UndoStep{.label = std::move(label),
                                               .undo = [apply, old = std::move(before)] { apply(old); },
                                               .redo =
                                                   [apply, now = std::move(layers)]
                                               {
                                                   apply(now);
                                               }}};
}
} // namespace Meow2::Editor
