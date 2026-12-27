/// @file
/// @brief Recording, renumbering and making entities (EntityRecord.h).

#include <Meow2/Core/Assert.h>
#include <Meow2/Scene/EntityRecord.h>

#include <algorithm>
#include <format>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace Meow2::Scene
{
namespace
{
constexpr std::string_view c_parentName = "Parent";
}

std::vector<EntityRecord> recordEntities(const Scene& scene, const ComponentRegistry& registry, entt::entity root)
{
    MEOW2_ASSERT(scene.contains(root), "recording an entity that's gone");
    const Scene::Registry& entities = scene.registry();
    // Who is under whom, once, instead of a search of every Parent per entity.
    std::unordered_map<entt::entity, std::vector<entt::entity>> children;
    if (const auto* parents = entities.storage<Parent>())
    {
        for (const auto [entity, parent] : parents->each())
        {
            if (scene.idOf(entity).isValid())
            {
                children[parent.entity].push_back(entity);
            }
        }
    }
    std::vector<EntityRecord> records;
    std::vector<entt::entity> pending{root};
    std::unordered_set<entt::entity> seen{root};
    // Breadth first, so parents come before their children. By index: the list grows while it's walked.
    for (std::size_t next = 0; next < pending.size(); ++next)
    {
        const entt::entity entity = pending[next];
        const auto* name = entities.try_get<NameComponent>(entity);
        EntityRecord record{.id = scene.idOf(entity),
                            .name = name != nullptr ? name->name : std::string{},
                            .components = {},
                            .unknown = {},
                            .prefab = {},
                            .missing = {}};
        for (const ComponentDesc& desc : registry.components())
        {
            if (!desc.setting && desc.has(entities, entity))
            {
                record.components.emplace_back(desc.name, toFieldTable(desc, desc.get(entities, entity), scene));
            }
        }
        if (const auto* unknown = entities.try_get<UnknownComponents>(entity))
        {
            record.unknown = unknown->components;
        }
        if (const auto* link = entities.try_get<PrefabLink>(entity))
        {
            record.prefab = *link;
        }
        if (const auto* missing = entities.try_get<MissingPrefab>(entity))
        {
            record.missing = *missing;
        }
        records.push_back(std::move(record));
        if (const auto found = children.find(entity); found != children.end())
        {
            // In ID order: the pool's order depends on what was added and removed before.
            std::ranges::sort(found->second, {}, [&scene](entt::entity child) { return scene.idOf(child); });
            for (const entt::entity child : found->second)
            {
                if (seen.insert(child).second)
                {
                    pending.push_back(child);
                }
            }
        }
    }
    return records;
}

void remapReferences(const ComponentRegistry& registry, EntityRecord& record,
                     const std::function<EntityId(EntityId)>& newIdOf)
{
    for (auto& [name, table] : record.components)
    {
        const ComponentDesc* desc = registry.find(name);
        if (desc == nullptr)
        {
            continue;
        }
        for (const FieldDesc& field : desc->fields)
        {
            const auto value = field.type == FieldType::Entity ? table.find(field.name) : table.end();
            if (value == table.end())
            {
                continue;
            }
            auto* text = std::get_if<std::string>(&value->second);
            if (text == nullptr || text->empty())
            {
                continue;
            }
            const Result<Uuid> uuid = Uuid::parse(*text);
            if (!uuid || uuid->kind() != IdKind::Entity)
            {
                continue;
            }
            const EntityId mapped = newIdOf(EntityId{*uuid});
            *text = mapped.isValid() ? mapped.uuid().toString() : std::string{};
        }
    }
}

void renumberEntities(const ComponentRegistry& registry, std::vector<EntityRecord>& records,
                      const std::function<EntityId()>& newId, bool outside)
{
    std::unordered_set<EntityId> recorded;
    for (const EntityRecord& record : records)
    {
        recorded.insert(record.id);
    }
    const auto derived = [&recorded](const EntityRecord& record)
    {
        return record.prefab && record.prefab->root != record.id && recorded.contains(record.prefab->root);
    };
    std::unordered_map<EntityId, EntityId> renamed;
    for (const EntityRecord& record : records)
    {
        if (!derived(record))
        {
            renamed.emplace(record.id, newId());
        }
    }
    // Then the copies' other entities, whose IDs follow from their roots' new ones.
    for (const EntityRecord& record : records)
    {
        if (derived(record))
        {
            renamed.emplace(record.id, prefabEntityId(renamed.at(record.prefab->root), record.prefab->source));
        }
    }
    for (EntityRecord& record : records)
    {
        if (record.prefab)
        {
            if (recorded.contains(record.prefab->root))
            {
                record.prefab->root = renamed.at(record.prefab->root);
            }
            else
            {
                record.prefab.reset();
            }
        }
        record.id = renamed.at(record.id);
        remapReferences(registry, record,
                        [&renamed, outside](EntityId id)
                        {
                            const auto found = renamed.find(id);
                            return found != renamed.end() ? found->second : (outside ? id : EntityId{});
                        });
    }
}

Result<std::vector<entt::entity>> createEntities(Scene& scene, TransformHierarchy& hierarchy,
                                                 const ComponentRegistry& registry,
                                                 const std::vector<EntityRecord>& records,
                                                 std::vector<std::string>& warnings)
{
    std::vector<entt::entity> made;
    made.reserve(records.size());
    for (const EntityRecord& record : records)
    {
        Result<entt::entity> entity = scene.createWithId(record.id, record.name);
        if (!entity)
        {
            for (const entt::entity undo : made)
            {
                scene.destroy(undo);
            }
            return Unexpected<Error>{entity.error()};
        }
        made.push_back(*entity);
    }
    Scene::Registry& entities = scene.registry();
    // Components, then parents: a Parent names another entity, which must have its transform by then.
    for (const bool parents : {false, true})
    {
        for (std::size_t i = 0; i < records.size(); ++i)
        {
            for (const auto& [name, table] : records[i].components)
            {
                const ComponentDesc* desc = (name == c_parentName) == parents ? registry.find(name) : nullptr;
                if (desc == nullptr)
                {
                    continue;
                }
                if (Result<void> set =
                        fromFieldTable(*desc, desc->getOrEmplace(entities, made[i]), table, scene, warnings);
                    !set)
                {
                    warnings.push_back(set.error().message);
                }
            }
        }
    }
    for (std::size_t i = 0; i < records.size(); ++i)
    {
        const EntityRecord& record = records[i];
        if (!record.unknown.empty())
        {
            entities.emplace_or_replace<UnknownComponents>(made[i], UnknownComponents{record.unknown});
        }
        if (record.prefab)
        {
            entities.emplace_or_replace<PrefabLink>(made[i], *record.prefab);
        }
        if (record.missing)
        {
            entities.emplace_or_replace<MissingPrefab>(made[i], *record.missing);
        }
        if (entities.all_of<LocalTransform>(made[i]))
        {
            hierarchy.attach(made[i]);
        }
        // A Parent that names no entity (it was outside what was recorded) would be a dead end for the hierarchy.
        if (const auto* parent = entities.try_get<Parent>(made[i]); parent != nullptr && parent->entity == entt::null)
        {
            entities.remove<Parent>(made[i]);
        }
    }
    return made;
}

Result<void> matchEntities(Scene& scene, TransformHierarchy& hierarchy, const ComponentRegistry& registry,
                           entt::entity root, const std::vector<EntityRecord>& records,
                           std::vector<std::string>& warnings)
{
    if (records.empty() || records.front().id != scene.idOf(root))
    {
        return fail(ErrorCode::InvalidArgument, "the first record isn't the entity to change");
    }
    Scene::Registry& entities = scene.registry();
    std::unordered_set<EntityId> wanted;
    for (const EntityRecord& record : records)
    {
        wanted.insert(record.id);
    }
    const std::vector<EntityRecord> before = recordEntities(scene, registry, root);
    // Children first: the hierarchy would otherwise turn them into roots for a moment.
    for (auto record = before.rbegin(); record != before.rend(); ++record)
    {
        if (!wanted.contains(record->id))
        {
            scene.destroy(*scene.find(record->id));
        }
    }
    std::vector<entt::entity> targets;
    targets.reserve(records.size());
    for (const EntityRecord& record : records)
    {
        std::optional<entt::entity> entity = scene.find(record.id);
        if (!entity)
        {
            Result<entt::entity> made = scene.createWithId(record.id, record.name);
            if (!made)
            {
                return Unexpected<Error>{made.error()};
            }
            entity = *made;
            if (record.prefab)
            {
                entities.emplace_or_replace<PrefabLink>(*entity, *record.prefab);
            }
        }
        else if (*entity != root)
        {
            entities.emplace_or_replace<NameComponent>(*entity, NameComponent{record.name});
        }
        targets.push_back(*entity);
    }
    for (std::size_t i = 0; i < records.size(); ++i)
    {
        const bool isRoot = targets[i] == root;
        for (const ComponentDesc& desc : registry.components())
        {
            const bool kept = isRoot && (desc.name == c_parentName || desc.name == "LocalTransform");
            if (!desc.setting && !kept && desc.has(entities, targets[i]) &&
                std::ranges::find(records[i].components, desc.name, &std::pair<std::string, FieldTable>::first) ==
                    records[i].components.end())
            {
                desc.remove(entities, targets[i]);
                if (desc.name == "LocalTransform")
                {
                    // What the hierarchy keeps beside it goes too, or it would still be placed in the world.
                    entities.remove<WorldTransform, PreviousWorldTransform, TransformState>(targets[i]);
                }
            }
        }
        for (const auto& [name, table] : records[i].components)
        {
            const ComponentDesc* desc = registry.find(name);
            if (desc == nullptr || (isRoot && name == c_parentName))
            {
                continue;
            }
            FieldTable values = table;
            if (isRoot && name == "LocalTransform")
            {
                values.erase("position");
                values.erase("rotation");
            }
            if (Result<void> set =
                    fromFieldTable(*desc, desc->getOrEmplace(entities, targets[i]), values, scene, warnings);
                !set)
            {
                warnings.push_back(set.error().message);
            }
        }
        if (records[i].unknown.empty())
        {
            entities.remove<UnknownComponents>(targets[i]);
        }
        else
        {
            entities.emplace_or_replace<UnknownComponents>(targets[i], UnknownComponents{records[i].unknown});
        }
    }
    for (const entt::entity entity : targets)
    {
        if (entities.all_of<LocalTransform>(entity))
        {
            hierarchy.attach(entity);
        }
    }
    return {};
}

void linkToPrefab(Scene& scene, entt::entity entity, const PrefabLink& link)
{
    Scene::Registry& entities = scene.registry();
    const EntityId id =
        entities.get<IdComponent>(entity).id == link.root ? link.root : prefabEntityId(link.root, link.source);
    if (entities.get<IdComponent>(entity).id != id)
    {
        // Removed and added, not written over: the scene keeps its map of IDs through these signals.
        entities.remove<IdComponent>(entity);
        entities.emplace<IdComponent>(entity, IdComponent{id});
    }
    entities.emplace_or_replace<PrefabLink>(entity, link);
    entities.remove<MissingPrefab>(entity);
}
} // namespace Meow2::Scene
