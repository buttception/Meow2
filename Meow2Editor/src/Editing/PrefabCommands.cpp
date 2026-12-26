/// @file
/// @brief PrefabCommands (PrefabCommands.h).

#include "Editing/PrefabCommands.h"

#include "Commands/CommandSchema.h"
#include "Project/SceneDocument.h"

#include <Meow2/Assets/PrefabLibrary.h>
#include <Meow2/Core/Assert.h>
#include <Meow2/Scene/PrefabLink.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <QJsonArray>
#include <utility>

namespace Meow2::Editor
{
using namespace Qt::StringLiterals;

namespace
{
constexpr std::string_view c_transformName = "LocalTransform";

template <class Id>
QString text(const Id id)
{
    return QString::fromStdString(id.uuid().toString());
}

/// @brief The entry of a component in a record, or its end.
auto componentIn(Scene::EntityRecord& record, const std::string& name)
{
    return std::ranges::find(record.components, name, &std::pair<std::string, Scene::FieldTable>::first);
}

/// @brief One difference as JSON.
QJsonObject toJson(const Assets::PrefabDifference& difference)
{
    const char* kind = "changed";
    if (difference.kind != Assets::PrefabDifferenceKind::Changed)
    {
        kind = difference.kind == Assets::PrefabDifferenceKind::Added ? "added" : "removed";
    }
    return {{u"kind"_s, QString::fromLatin1(kind)},
            {u"component"_s, QString::fromStdString(difference.component)},
            {u"field"_s, QString::fromStdString(difference.field)}};
}
} // namespace

PrefabCommands::PrefabCommands(const PrefabCommandsDeps& deps)
    : m_deps(deps)
{
    registerCommands();
}

PrefabCommands::~PrefabCommands()
{
    for (const QString& name : m_commandNames)
    {
        m_deps.commands.remove(name);
    }
}

Result<entt::entity> PrefabCommands::entityOf(const QJsonObject& parameters, const QString& key) const
{
    const std::string value = parameters.value(key).toString().toStdString();
    const Result<Uuid> uuid = Uuid::parse(value);
    const Result<EntityId> id = uuid ? EntityId::fromUuid(*uuid) : Result<EntityId>{Unexpected<Error>{uuid.error()}};
    if (!id)
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("{}: not an entity ID ({})", key.toStdString(), id.error().message));
    }
    const std::optional<entt::entity> entity = m_deps.world.scene().find(*id);
    if (!entity)
    {
        return fail(ErrorCode::NotFound, std::format("no entity {} in the scene", value));
    }
    return *entity;
}

Result<entt::entity> PrefabCommands::copyRootOf(entt::entity entity) const
{
    const Scene::Scene& scene = m_deps.world.scene();
    if (const auto* link = scene.registry().try_get<Scene::PrefabLink>(entity))
    {
        if (const std::optional<entt::entity> root = scene.find(link->root))
        {
            return *root;
        }
    }
    return fail(ErrorCode::InvalidArgument, "the entity isn't part of a prefab's copy");
}

Result<AssetId> PrefabCommands::prefabOf(const QString& reference) const
{
    Assets::AssetManager& assets = m_deps.world.assets();
    if (const Result<Uuid> uuid = Uuid::parse(reference.toStdString()); uuid)
    {
        Result<AssetId> id = AssetId::fromUuid(*uuid);
        if (id && !assets.find(*id))
        {
            return fail(ErrorCode::NotFound, std::format("no asset {} in the project", reference.toStdString()));
        }
        return id;
    }
    const Result<std::string> path = m_deps.document.virtualPath(reference, {Assets::c_prefabExtension.data()});
    if (!path)
    {
        return Unexpected<Error>{path.error()};
    }
    if (!assets.files().exists(*path))
    {
        return fail(ErrorCode::NotFound, std::format("'{}' doesn't exist", reference.toStdString()));
    }
    return assets.importSource(*path);
}

QString PrefabCommands::projectPathOf(AssetId asset) const
{
    const std::optional<Assets::AssetRecord> record = m_deps.world.assets().find(asset);
    return record ? QString::fromStdString(record->sourcePath.substr(record->sourcePath.find('/') + 1)) : QString{};
}

void PrefabCommands::setPrefab(const std::string& path, const std::string& text, const std::string& scene)
{
    if (!text.empty())
    {
        if (Result<void> written = m_deps.world.assets().files().writeText(path, text); !written)
        {
            MEOW2_LOG_ERROR(m_deps.log, "{} not written: {}", path, written.error());
        }
    }
    m_deps.world.prefabs().clear();
    if (Result<void> restored = m_deps.world.restore(scene); !restored)
    {
        MEOW2_LOG_ERROR(m_deps.log, "The scene's copies didn't follow {}: {}", path, restored.error());
    }
}

void PrefabCommands::match(EntityId root, const std::vector<Scene::EntityRecord>& records)
{
    const std::optional<entt::entity> entity = m_deps.world.scene().find(root);
    if (!entity)
    {
        return;
    }
    std::vector<std::string> warnings;
    if (Result<void> matched = Scene::matchEntities(m_deps.world.scene(), m_deps.world.hierarchy(), m_deps.components,
                                                    *entity, records, warnings);
        !matched)
    {
        warnings.push_back(matched.error().message);
    }
    for (const std::string& warning : warnings)
    {
        MEOW2_LOG_WARN(m_deps.log, "{}", warning);
    }
    m_deps.world.markChanged();
}

void PrefabCommands::make(const std::vector<Scene::EntityRecord>& records)
{
    std::vector<std::string> warnings;
    if (Result<std::vector<entt::entity>> made =
            Scene::createEntities(m_deps.world.scene(), m_deps.world.hierarchy(), m_deps.components, records, warnings);
        !made)
    {
        warnings.push_back(made.error().message);
    }
    for (const std::string& warning : warnings)
    {
        MEOW2_LOG_WARN(m_deps.log, "{}", warning);
    }
    m_deps.world.markChanged();
}

void PrefabCommands::destroy(const std::vector<Scene::EntityRecord>& records)
{
    std::vector<entt::entity> entities;
    for (const Scene::EntityRecord& record : records)
    {
        if (const std::optional<entt::entity> entity = m_deps.world.scene().find(record.id))
        {
            entities.push_back(*entity);
        }
    }
    m_deps.world.destroyEntities(entities);
}

Result<CommandOutcome> PrefabCommands::create(const QJsonObject& parameters)
{
    const Result<entt::entity> entity = entityOf(parameters, u"id"_s);
    if (!entity)
    {
        return Unexpected<Error>{entity.error()};
    }
    const QString path = parameters.value(u"path").toString();
    const Result<std::string> file = m_deps.document.virtualPath(path, {Assets::c_prefabExtension.data()});
    if (!file)
    {
        return Unexpected<Error>{file.error()};
    }
    Assets::AssetManager& assets = m_deps.world.assets();
    if (assets.files().exists(*file))
    {
        return fail(ErrorCode::AlreadyExists, std::format("'{}' exists already", path.toStdString()));
    }
    Scene::Scene& scene = m_deps.world.scene();
    const auto* link = scene.registry().try_get<Scene::PrefabLink>(*entity);
    if (link != nullptr && link->root != scene.idOf(*entity) && scene.find(link->root))
    {
        return fail(ErrorCode::InvalidArgument,
                    "the entity is part of another prefab's copy: open that prefab, or unpack the copy first");
    }
    // The prefab open on its own needs its root to stay one entity of its own: as a copy of a new prefab it would be a
    // variant of it, which is rarely meant and easily made by mistake.
    if (m_deps.document.editingPrefab() && !scene.registry().all_of<Scene::Parent>(*entity))
    {
        return fail(ErrorCode::InvalidArgument, "this is the root of the prefab that's open; it is one already");
    }
    Result<std::string> before = m_deps.world.snapshot();
    if (!before)
    {
        return Unexpected<Error>{before.error()};
    }

    // Fresh IDs for the file, so the prefab's entities and this copy's aren't the same ones.
    std::vector<Scene::EntityRecord> records = Scene::recordEntities(scene, m_deps.components, *entity);
    std::vector<entt::entity> live;
    for (const Scene::EntityRecord& record : records)
    {
        live.push_back(*scene.find(record.id));
    }
    Scene::renumberEntities(m_deps.components, records, [this] { return m_deps.world.newEntityId(); }, false);
    const Result<std::string> written = m_deps.world.writePrefab(records);
    if (!written)
    {
        return Unexpected<Error>{written.error()};
    }
    if (Result<void> saved = assets.files().writeText(*file, *written); !saved)
    {
        return Unexpected<Error>{saved.error()};
    }
    const Result<AssetId> prefab = assets.importSource(*file);
    if (!prefab)
    {
        return Unexpected<Error>{prefab.error()};
    }
    // A file deleted outside the editor and made again keeps its ID, so the library may still hold the old prefab.
    m_deps.world.prefabs().clear();
    const EntityId root = scene.idOf(*entity);
    for (std::size_t i = 0; i < live.size(); ++i)
    {
        Scene::linkToPrefab(scene, live[i], {.prefab = *prefab, .source = records[i].id, .root = root});
    }
    m_deps.world.markChanged();
    Result<std::string> after = m_deps.world.snapshot();
    if (!after)
    {
        return Unexpected<Error>{after.error()};
    }
    MEOW2_LOG_INFO(m_deps.log, "Created {}", *file);
    const auto texts = std::make_shared<std::pair<std::string, std::string>>(std::move(*before), std::move(*after));
    return CommandOutcome{.result = QJsonObject{{u"prefab"_s, text(*prefab)}, {u"path"_s, path}, {u"id"_s, text(root)}},
                          .undoStep =
                              UndoStep{.label = u"Create prefab "_s + path.section(u'/', -1),
                                       .undo = [this, file = *file, texts] { setPrefab(file, {}, texts->first); },
                                       .redo =
                                           [this, file = *file, texts]
                                       {
                                           setPrefab(file, {}, texts->second);
                                       }}};
}

Result<CommandOutcome> PrefabCommands::place(const QJsonObject& parameters)
{
    const Result<AssetId> prefab = prefabOf(parameters.value(u"prefab").toString());
    if (!prefab)
    {
        return Unexpected<Error>{prefab.error()};
    }
    Scene::Scene& scene = m_deps.world.scene();
    EntityId parent;
    if (!parameters.value(u"parent").toString().isEmpty())
    {
        const Result<entt::entity> found = entityOf(parameters, u"parent"_s);
        if (!found)
        {
            return Unexpected<Error>{found.error()};
        }
        if (!scene.registry().all_of<Scene::LocalTransform>(*found))
        {
            return fail(ErrorCode::InvalidArgument, "the parent has no transform");
        }
        parent = scene.idOf(*found);
    }
    const Result<std::shared_ptr<const Assets::Prefab>> loaded = m_deps.world.prefabs().load(*prefab);
    if (!loaded)
    {
        return Unexpected<Error>{loaded.error()};
    }
    if (m_deps.document.editingPrefab())
    {
        if (m_deps.world.prefabs().contains(*prefab, m_deps.document.openPrefab()))
        {
            return fail(ErrorCode::InvalidArgument, "a prefab can't contain itself, directly or through another");
        }
        if (!parent.isValid())
        {
            // Everything in a prefab is under its one root.
            const Result<entt::entity> root = Assets::prefabRoot(scene);
            if (!root)
            {
                return Unexpected<Error>{root.error()};
            }
            parent = scene.idOf(*root);
        }
    }
    std::vector<double> position{0.0, 0.0, 0.0};
    if (parameters.contains(u"position"))
    {
        const QJsonArray numbers = parameters.value(u"position").toArray();
        if (numbers.size() != 3 || std::ranges::any_of(numbers, [](const QJsonValue& number)
                                                       { return !std::isfinite(number.toDouble(std::nan(""))); }))
        {
            return fail(ErrorCode::InvalidArgument, "position needs an array of 3 numbers");
        }
        position = {numbers.at(0).toDouble(), numbers.at(1).toDouble(), numbers.at(2).toDouble()};
    }
    auto records = std::make_shared<std::vector<Scene::EntityRecord>>(
        Assets::copyPrefab(**loaded, m_deps.world.newEntityId(), m_deps.components));
    Scene::EntityRecord& root = records->front();
    if (parameters.contains(u"name"))
    {
        root.name = parameters.value(u"name").toString().toStdString();
    }
    if (const auto transform = componentIn(root, std::string{c_transformName}); transform != root.components.end())
    {
        transform->second["position"] = position;
    }
    if (parent.isValid())
    {
        root.components.emplace_back("Parent", Scene::FieldTable{{"entity", parent.uuid().toString()}});
    }
    make(*records);
    if (!scene.find(root.id))
    {
        return fail(ErrorCode::InvalidArgument, "the prefab couldn't be placed (see the log)");
    }
    return CommandOutcome{
        .result = QJsonObject{{u"id"_s, text(root.id)}, {u"entities"_s, static_cast<qint64>(records->size())}},
        .undoStep = UndoStep{.label = u"Place "_s + QString::fromStdString(root.name),
                             .undo = [this, records] { destroy(*records); },
                             .redo =
                                 [this, records]
                             {
                                 make(*records);
                             }}};
}

Result<CommandOutcome> PrefabCommands::apply(const QJsonObject& parameters)
{
    const Result<entt::entity> entity = entityOf(parameters, u"id"_s);
    if (!entity)
    {
        return Unexpected<Error>{entity.error()};
    }
    const Result<entt::entity> root = copyRootOf(*entity);
    if (!root)
    {
        return Unexpected<Error>{root.error()};
    }
    Scene::Scene& scene = m_deps.world.scene();
    const Scene::PrefabLink link = scene.registry().get<Scene::PrefabLink>(*root);
    Assets::AssetManager& assets = m_deps.world.assets();
    const std::optional<Assets::AssetRecord> asset = assets.find(link.prefab);
    if (!asset)
    {
        return fail(ErrorCode::NotFound, "the copy's prefab isn't in the project any more");
    }
    const Result<std::string> oldText = assets.files().readText(asset->sourcePath);
    if (!oldText)
    {
        return Unexpected<Error>{oldText.error()};
    }
    Result<std::string> before = m_deps.world.snapshot();
    if (!before)
    {
        return Unexpected<Error>{before.error()};
    }
    const Result<Assets::AppliedPrefab> applied = m_deps.world.applyToPrefab(*root);
    if (!applied)
    {
        return Unexpected<Error>{applied.error()};
    }
    if (Result<void> written = assets.files().writeText(asset->sourcePath, applied->text); !written)
    {
        return Unexpected<Error>{written.error()};
    }
    // What the prefab got from this copy is part of the copy now.
    for (const auto& [added, source] : applied->added)
    {
        Scene::linkToPrefab(scene, added, {.prefab = link.prefab, .source = source, .root = link.root});
    }
    // Written against the prefab as it was, so the other copies' text has only what they changed themselves; read back
    // against the new one, they follow.
    Result<std::string> after = m_deps.world.snapshot();
    if (!after)
    {
        return Unexpected<Error>{after.error()};
    }
    struct Texts
    {
        std::string file, oldPrefab, newPrefab, oldScene, newScene;
    };
    const auto texts = std::make_shared<Texts>(
        Texts{asset->sourcePath, *oldText, applied->text, std::move(*before), std::move(*after)});
    setPrefab(texts->file, {}, texts->newScene);
    MEOW2_LOG_INFO(m_deps.log, "Applied to {}", texts->file);
    return CommandOutcome{
        .result = QJsonObject{{u"prefab"_s, text(link.prefab)}, {u"path"_s, projectPathOf(link.prefab)}},
        .undoStep = UndoStep{.label = u"Apply to "_s + projectPathOf(link.prefab).section(u'/', -1),
                             .undo = [this, texts] { setPrefab(texts->file, texts->oldPrefab, texts->oldScene); },
                             .redo =
                                 [this, texts]
                             {
                                 setPrefab(texts->file, texts->newPrefab, texts->newScene);
                             }}};
}

Result<CommandOutcome> PrefabCommands::revert(const QJsonObject& parameters)
{
    const Result<entt::entity> entity = entityOf(parameters, u"id"_s);
    if (!entity)
    {
        return Unexpected<Error>{entity.error()};
    }
    const Result<entt::entity> root = copyRootOf(*entity);
    if (!root)
    {
        return Unexpected<Error>{root.error()};
    }
    const Scene::Scene& scene = m_deps.world.scene();
    const std::string component = parameters.value(u"component").toString().toStdString();
    const std::string field = parameters.value(u"field").toString().toStdString();
    auto before =
        std::make_shared<std::vector<Scene::EntityRecord>>(Scene::recordEntities(scene, m_deps.components, *root));
    // Entities of the copy that were moved elsewhere in the scene come back with a revert, so undo has to know where
    // they were.
    const EntityId copyRoot = scene.idOf(*root);
    for (const auto [linked, link] : scene.registry().view<Scene::PrefabLink>().each())
    {
        if (link.root != copyRoot)
        {
            continue;
        }
        for (Scene::EntityRecord& record : Scene::recordEntities(scene, m_deps.components, linked))
        {
            if (std::ranges::find(*before, record.id, &Scene::EntityRecord::id) == before->end())
            {
                before->push_back(std::move(record));
            }
        }
    }
    auto after = std::make_shared<std::vector<Scene::EntityRecord>>(*before);
    if (*entity == *root && component.empty() && field.empty())
    {
        // The whole copy: what was removed comes back, what was added goes.
        const Scene::PrefabLink& link = scene.registry().get<Scene::PrefabLink>(*root);
        const Result<std::shared_ptr<const Assets::Prefab>> prefab = m_deps.world.prefabs().load(link.prefab);
        if (!prefab)
        {
            return Unexpected<Error>{prefab.error()};
        }
        *after = Assets::copyPrefab(**prefab, link.root, m_deps.components);
    }
    else
    {
        Result<Scene::EntityRecord> base =
            Assets::prefabRecord(scene, *entity, m_deps.components, m_deps.world.prefabs());
        if (!base)
        {
            return Unexpected<Error>{base.error()};
        }
        const auto record = std::ranges::find(*after, scene.idOf(*entity), &Scene::EntityRecord::id);
        if (record == after->end())
        {
            return fail(ErrorCode::NotFound, "the entity isn't in the copy");
        }
        if (component.empty())
        {
            // The entity: its name too when no field is given.
            record->name = base->name;
            if (field.empty())
            {
                record->components = base->components;
            }
            else if (field != "name")
            {
                return fail(ErrorCode::InvalidArgument, "field needs a component (or is name, the entity's)");
            }
        }
        else
        {
            const auto from = componentIn(*base, component);
            const auto to = componentIn(*record, component);
            if (from == base->components.end() && to == record->components.end())
            {
                return fail(ErrorCode::NotFound, std::format("neither the entity nor its prefab has a {}", component));
            }
            if (field.empty() || from == base->components.end() || to == record->components.end())
            {
                if (!field.empty())
                {
                    return fail(
                        ErrorCode::InvalidArgument,
                        std::format("only one of the entity and its prefab has a {}: revert the component", component));
                }
                if (from == base->components.end())
                {
                    record->components.erase(to);
                }
                else if (to == record->components.end())
                {
                    record->components.push_back(*from);
                }
                else
                {
                    to->second = from->second;
                }
            }
            else
            {
                const auto value = from->second.find(field);
                if (value == from->second.end())
                {
                    return fail(ErrorCode::NotFound, std::format("{} has no field {}", component, field));
                }
                to->second[field] = value->second;
            }
        }
    }
    const EntityId rootId = copyRoot;
    match(rootId, *after);
    return CommandOutcome{
        .result = {},
        .undoStep = UndoStep{
            .label = u"Revert "_s + (field.empty()
                                         ? QString::fromStdString(component.empty() ? before->front().name : component)
                                         : QString::fromStdString(field)),
            .undo = [this, rootId, before] { match(rootId, *before); },
            .redo =
                [this, rootId, after]
            {
                match(rootId, *after);
            }}};
}

Result<CommandOutcome> PrefabCommands::unpack(const QJsonObject& parameters)
{
    const Result<entt::entity> entity = entityOf(parameters, u"id"_s);
    if (!entity)
    {
        return Unexpected<Error>{entity.error()};
    }
    const Result<entt::entity> root = copyRootOf(*entity);
    if (!root)
    {
        return Unexpected<Error>{root.error()};
    }
    const Scene::Scene& scene = m_deps.world.scene();
    if (scene.registry().all_of<Scene::MissingPrefab>(*root))
    {
        return fail(ErrorCode::NotFound,
                    "the copy's prefab is missing: only its changes are known, so there is nothing to unpack");
    }
    const EntityId rootId = scene.idOf(*root);
    const auto links = std::make_shared<std::vector<std::pair<EntityId, Scene::PrefabLink>>>();
    for (const auto [linked, link] : scene.registry().view<Scene::PrefabLink>().each())
    {
        if (link.root == rootId)
        {
            links->emplace_back(scene.idOf(linked), link);
        }
    }
    const auto setLinks = [this, links](bool on)
    {
        Scene::Scene& target = m_deps.world.scene();
        for (const auto& [id, link] : *links)
        {
            const std::optional<entt::entity> linked = target.find(id);
            if (linked && on)
            {
                target.registry().emplace_or_replace<Scene::PrefabLink>(*linked, link);
            }
            else if (linked)
            {
                target.registry().remove<Scene::PrefabLink>(*linked);
            }
        }
        m_deps.world.markChanged();
    };
    setLinks(false);
    return CommandOutcome{.result = {},
                          .undoStep = UndoStep{.label = u"Unpack prefab"_s,
                                               .undo = [setLinks] { setLinks(true); },
                                               .redo =
                                                   [setLinks]
                                               {
                                                   setLinks(false);
                                               }}};
}

Result<CommandOutcome> PrefabCommands::info(const QJsonObject& parameters) const
{
    const Result<entt::entity> entity = entityOf(parameters, u"id"_s);
    if (!entity)
    {
        return Unexpected<Error>{entity.error()};
    }
    const Scene::Scene& scene = m_deps.world.scene();
    const Result<entt::entity> root = copyRootOf(*entity);
    if (!root)
    {
        return CommandOutcome{.result = QJsonObject{{u"prefab"_s, QString{}}}};
    }
    const Scene::PrefabLink& link = scene.registry().get<Scene::PrefabLink>(*root);
    QJsonObject result{{u"prefab"_s, text(link.prefab)},
                       {u"path"_s, projectPathOf(link.prefab)},
                       {u"root"_s, text(link.root)},
                       {u"isRoot"_s, *entity == *root},
                       {u"missing"_s, scene.registry().all_of<Scene::MissingPrefab>(*root)}};
    const auto differencesOf = [&](entt::entity of)
    {
        QJsonArray list;
        for (const Assets::PrefabDifference& difference :
             Assets::prefabDifferences(scene, of, m_deps.components, m_deps.world.prefabs()))
        {
            list.append(toJson(difference));
        }
        return list;
    };
    result.insert(u"differences"_s, differencesOf(*entity));
    if (*entity == *root)
    {
        // The whole copy: every entity that differs, was added or was removed.
        QJsonArray entities;
        QJsonArray added;
        std::vector<EntityId> present;
        for (const Scene::EntityRecord& record : Scene::recordEntities(scene, m_deps.components, *root))
        {
            if (!record.prefab || record.prefab->root != link.root)
            {
                added.append(text(record.id));
                continue;
            }
            present.push_back(record.prefab->source);
            if (const QJsonArray list = differencesOf(*scene.find(record.id)); !list.isEmpty())
            {
                entities.append(QJsonObject{{u"id"_s, text(record.id)},
                                            {u"name"_s, QString::fromStdString(record.name)},
                                            {u"differences"_s, list}});
            }
        }
        QJsonArray removed;
        if (const Result<std::shared_ptr<const Assets::Prefab>> prefab = m_deps.world.prefabs().load(link.prefab))
        {
            for (const Scene::EntityRecord& record : (*prefab)->entities)
            {
                if (std::ranges::find(present, record.id) == present.end())
                {
                    removed.append(QString::fromStdString(record.name));
                }
            }
        }
        result.insert(u"entities"_s, entities);
        result.insert(u"added"_s, added);
        result.insert(u"removed"_s, removed);
    }
    return CommandOutcome{.result = result};
}

void PrefabCommands::registerCommands()
{
    using Handler = Result<CommandOutcome> (PrefabCommands::*)(const QJsonObject&);
    const auto add = [this](CommandInfo info, CommandHandler handler)
    {
        if (info.kind == CommandKind::Action)
        {
            // Stop throws the running scene away, and a prefab made from it would keep its state.
            info.isEnabled = [this]
            {
                return !m_deps.world.playing();
            };
        }
        m_commandNames.push_back(info.name);
        [[maybe_unused]] const Result<void> added = m_deps.commands.add(std::move(info), std::move(handler));
        MEOW2_ASSERT(added, "prefab commands are registered once");
    };
    const auto run = [this](Handler handler) -> CommandHandler
    {
        return [this, handler](const QJsonObject& parameters)
        {
            return (this->*handler)(parameters);
        };
    };
    const auto id = [](const QString& description)
    {
        return SchemaProperty{.name = u"id"_s, .schema = propertySchema(u"string"_s, description), .required = true};
    };

    add({.name = u"prefab.create"_s,
         .description =
             u"Saves an entity and everything under it as a prefab (.m2prefab) of the project; the entity becomes its "
             u"first copy. Copies (prefab.place) follow the prefab except where they were changed. Children get new "
             u"IDs. Undo makes the entity an ordinary one again and keeps the file. Returns the prefab's asset ID."_s,
         .parameters = objectSchema(
             {id(u"The entity's ID."_s),
              {.name = u"path"_s,
               .schema = propertySchema(u"string"_s, u"A new file, relative to the project folder, ending in "
                                                     u".m2prefab, e.g. Assets/Prefabs/Crate.m2prefab."_s),
               .required = true}})},
        run(&PrefabCommands::create));

    add({.name = u"prefab.place"_s,
         .description = u"Adds a copy of a prefab to the scene. Any entity of it can then be changed like others (a "
                        u"change stays the copy's own), or taken away. Returns the ID of its root."_s,
         .parameters = objectSchema(
             {{.name = u"prefab"_s,
               .schema = propertySchema(u"string"_s, u"The prefab: its asset ID, or its path in the project."_s),
               .required = true},
              {.name = u"parent"_s,
               .schema = propertySchema(u"string"_s, u"The parent's ID; empty or left out for the root."_s)},
              {.name = u"position"_s,
               .schema = propertySchema(u"array"_s, u"Local position: 3 numbers (metres); default the origin."_s)},
              {.name = u"name"_s, .schema = propertySchema(u"string"_s, u"Its name; default the prefab's."_s)}})},
        run(&PrefabCommands::place));

    add({.name = u"prefab.apply"_s,
         .description = u"Puts everything a copy changed into its prefab's file: values, and components and entities "
                        u"added or removed. The other copies follow, except where they were changed themselves. Where "
                        u"the copy stands and its name stay its own. Undo writes the file back."_s,
         .parameters = objectSchema({id(u"The ID of any entity of the copy."_s)})},
        run(&PrefabCommands::apply));

    add({.name = u"prefab.revert"_s,
         .description = u"Takes changes to a copy back: with the root's ID alone, the whole copy (removed entities "
                        u"return, added ones go); with another entity's, that entity; with component, that component; "
                        u"with component and field, that value (field name without a component: the entity's name)."_s,
         .parameters = objectSchema(
             {id(u"The ID of an entity of the copy."_s),
              {.name = u"component"_s, .schema = propertySchema(u"string"_s, u"The component to revert."_s)},
              {.name = u"field"_s, .schema = propertySchema(u"string"_s, u"The field to revert."_s)}})},
        run(&PrefabCommands::revert));

    add({.name = u"prefab.unpack"_s,
         .description = u"Makes a copy ordinary entities, as they are now: they no longer follow the prefab."_s,
         .parameters = objectSchema({id(u"The ID of any entity of the copy."_s)})},
        run(&PrefabCommands::unpack));

    add({.name = u"prefab.info"_s,
         .description = u"An entity's prefab (empty when it isn't part of a copy), its copy's root, and how it differs "
                        u"from the prefab (kind changed, added or removed; component; field). For a root also every "
                        u"entity that differs, and the entities added to and removed from the copy."_s,
         .kind = CommandKind::Query,
         .parameters = objectSchema({id(u"The entity's ID."_s)})},
        [this](const QJsonObject& parameters) { return info(parameters); });
}
} // namespace Meow2::Editor
