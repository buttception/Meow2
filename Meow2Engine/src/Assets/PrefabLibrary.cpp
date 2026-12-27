/// @file
/// @brief Reading, copying and writing prefabs (PrefabLibrary.h).

#include <Meow2/Assets/PrefabLibrary.h>
#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Meow2::Assets
{
PrefabLibrary::PrefabLibrary(const PrefabLibraryDeps& deps)
    : m_deps(deps)
{
}

Result<std::shared_ptr<const Prefab>> PrefabLibrary::load(AssetId id)
{
    if (const auto found = m_prefabs.find(id); found != m_prefabs.end())
    {
        return found->second;
    }
    const std::optional<AssetRecord> record = m_deps.assets.find(id);
    if (!record || !record->sourcePath.ends_with(c_prefabExtension))
    {
        return fail(ErrorCode::NotFound, std::format("there's no prefab {}", id.uuid().toString()));
    }
    if (std::ranges::find(m_loading, id) != m_loading.end())
    {
        m_cycle = true;
        return fail(ErrorCode::InvalidArgument, std::format("{} contains itself", record->sourcePath));
    }
    if (m_loading.empty())
    {
        m_cycle = false;
    }

    m_loading.push_back(id);
    Scene::Scene scene{m_deps.ids, Memory::globalTracker(), m_deps.jobs.threadCount()};
    Scene::TransformHierarchy hierarchy{scene, m_deps.jobs};
    m_deps.components.registerAll(scene);
    // Reading it asks this library for the prefabs inside it, which is why m_loading is a list.
    Result<SceneReadReport> read =
        loadScene(m_deps.assets.files(), record->sourcePath, scene, hierarchy, m_deps.components, this);
    m_loading.pop_back();
    if (!read)
    {
        return Unexpected<Error>{read.error()};
    }
    if (m_cycle)
    {
        // Nothing on the way to the cycle is kept: each was read with a hole where the cycle closes.
        return fail(ErrorCode::InvalidArgument,
                    std::format("{} contains itself, directly or through other prefabs", record->sourcePath));
    }
    for (const std::string& warning : read->warnings)
    {
        MEOW2_LOG_WARN(m_deps.log, "{}", warning);
    }
    Result<entt::entity> root = prefabRoot(scene);
    if (!root)
    {
        return fail(root.error().code, std::format("{}: {}", record->sourcePath, root.error().message));
    }

    auto prefab = std::make_shared<Prefab>();
    prefab->id = id;
    prefab->entities = Scene::recordEntities(scene, m_deps.components, *root);
    for (Scene::EntityRecord& entity : prefab->entities)
    {
        // A missing one counts too: it may contain this prefab once it's back.
        const AssetId used = entity.prefab    ? entity.prefab->prefab
                             : entity.missing ? entity.missing->prefab
                                              : AssetId{};
        if (used.isValid() && std::ranges::find(prefab->uses, used) == prefab->uses.end())
        {
            prefab->uses.push_back(used);
        }
        // A copy names only the outermost prefab: what's inside it is that prefab's business.
        entity.prefab.reset();
        entity.missing.reset();
    }
    for (std::size_t i = 0, direct = prefab->uses.size(); i < direct; ++i)
    {
        if (const auto inner = m_prefabs.find(prefab->uses[i]); inner != m_prefabs.end())
        {
            for (const AssetId deeper : inner->second->uses)
            {
                if (std::ranges::find(prefab->uses, deeper) == prefab->uses.end())
                {
                    prefab->uses.push_back(deeper);
                }
            }
        }
    }
    m_prefabs.emplace(id, prefab);
    return std::shared_ptr<const Prefab>{std::move(prefab)};
}

bool PrefabLibrary::contains(AssetId prefab, AssetId inside)
{
    if (prefab == inside)
    {
        return true;
    }
    const Result<std::shared_ptr<const Prefab>> loaded = load(prefab);
    return loaded && std::ranges::find((*loaded)->uses, inside) != (*loaded)->uses.end();
}

Result<entt::entity> prefabRoot(const Scene::Scene& scene)
{
    std::vector<entt::entity> roots;
    if (const auto* ids = scene.registry().storage<Scene::IdComponent>())
    {
        for (const auto [entity, id] : ids->each())
        {
            if (!scene.registry().all_of<Scene::Parent>(entity))
            {
                roots.push_back(entity);
            }
        }
    }
    if (roots.size() == 1)
    {
        return roots.front();
    }
    std::string names;
    for (const entt::entity root : roots)
    {
        const auto* name = scene.registry().try_get<Scene::NameComponent>(root);
        names += std::format("{}'{}'", names.empty() ? "" : ", ", name != nullptr ? name->name : "");
    }
    return fail(ErrorCode::InvalidArgument,
                roots.empty() ? std::string{"a prefab needs an entity; this one is empty"}
                              : std::format("a prefab has one entity with everything else under it; this one has {} "
                                            "beside each other: {}",
                                            roots.size(), names));
}

std::vector<Scene::EntityRecord> copyPrefab(const Prefab& prefab, EntityId root,
                                            const Scene::ComponentRegistry& components)
{
    std::vector<Scene::EntityRecord> copy = prefab.entities;
    const EntityId sourceRoot = copy.front().id;
    const auto newId = [&sourceRoot, &root](EntityId source)
    {
        return source == sourceRoot ? root : Scene::prefabEntityId(root, source);
    };
    for (Scene::EntityRecord& entity : copy)
    {
        entity.prefab = Scene::PrefabLink{.prefab = prefab.id, .source = entity.id, .root = root};
        entity.id = newId(entity.id);
        Scene::remapReferences(components, entity, newId);
    }
    return copy;
}

Result<std::string> writePrefab(const std::vector<Scene::EntityRecord>& records,
                                const Scene::ComponentRegistry& components, PrefabLibrary& library, UuidGenerator& ids,
                                Jobs::JobSystem& jobs)
{
    // Through a scene of its own, so a prefab file is written by the same code as a scene file.
    Scene::Scene scene{ids, Memory::globalTracker(), jobs.threadCount()};
    Scene::TransformHierarchy hierarchy{scene, jobs};
    components.registerAll(scene);
    std::vector<std::string> ignored; // references to what isn't in the prefab
    Result<std::vector<entt::entity>> made = Scene::createEntities(scene, hierarchy, components, records, ignored);
    if (!made)
    {
        return Unexpected<Error>{made.error()};
    }
    if (made->empty())
    {
        return fail(ErrorCode::InvalidArgument, "a prefab needs an entity");
    }
    scene.registry().remove<Scene::Parent>(made->front());
    if (auto* transform = scene.registry().try_get<Scene::LocalTransform>(made->front()))
    {
        transform->value.position = {};
    }
    if (Result<entt::entity> root = prefabRoot(scene); !root)
    {
        return Unexpected<Error>{root.error()};
    }
    return writeScene(scene, components, {.componentVersions = {}, .settings = false, .prefabs = &library});
}

bool samePrefabValue(Scene::FieldType type, const Scene::FieldValue& a, const Scene::FieldValue& b)
{
    if (type == Scene::FieldType::Quat)
    {
        const auto* x = std::get_if<std::vector<double>>(&a);
        const auto* y = std::get_if<std::vector<double>>(&b);
        return x != nullptr && y != nullptr &&
               std::ranges::equal(*x, *y, [](double p, double q) { return std::abs(p - q) < 5e-7; });
    }
    return a == b;
}

Result<Scene::EntityRecord> prefabRecord(const Scene::Scene& scene, entt::entity entity,
                                         const Scene::ComponentRegistry& components, PrefabLibrary& library)
{
    const auto* link = scene.registry().try_get<Scene::PrefabLink>(entity);
    if (link == nullptr || !scene.find(link->root))
    {
        return fail(ErrorCode::NotFound, "the entity isn't part of a prefab's copy");
    }
    const Result<std::shared_ptr<const Prefab>> prefab = library.load(link->prefab);
    if (!prefab)
    {
        return Unexpected<Error>{prefab.error()};
    }
    std::vector<Scene::EntityRecord> copy = copyPrefab(**prefab, link->root, components);
    const auto found = std::ranges::find_if(copy, [link](const Scene::EntityRecord& record)
                                            { return record.prefab->source == link->source; });
    if (found == copy.end())
    {
        return fail(ErrorCode::NotFound, "the prefab doesn't have this entity any more");
    }
    // A reference to an entity this copy doesn't have reads as none.
    Scene::remapReferences(components, *found, [&scene](EntityId id) { return scene.find(id) ? id : EntityId{}; });
    return std::move(*found);
}

std::vector<PrefabDifference> prefabDifferences(const Scene::Scene& scene, entt::entity entity,
                                                const Scene::ComponentRegistry& components, PrefabLibrary& library)
{
    std::vector<PrefabDifference> differences;
    const Result<Scene::EntityRecord> record = prefabRecord(scene, entity, components, library);
    if (!record)
    {
        return differences;
    }
    const Scene::Scene::Registry& entities = scene.registry();
    const bool isRoot = record->id == record->prefab->root;
    const auto* name = entities.try_get<Scene::NameComponent>(entity);
    if (!isRoot && (name != nullptr ? name->name : std::string{}) != record->name)
    {
        differences.push_back({.kind = PrefabDifferenceKind::Changed, .component = {}, .field = "name"});
    }
    for (const Scene::ComponentDesc& desc : components.components())
    {
        if (desc.setting || (isRoot && desc.name == "Parent"))
        {
            continue;
        }
        const auto base =
            std::ranges::find(record->components, desc.name, &std::pair<std::string, Scene::FieldTable>::first);
        const bool has = desc.has(entities, entity);
        if (has != (base != record->components.end()))
        {
            differences.push_back({.kind = has ? PrefabDifferenceKind::Added : PrefabDifferenceKind::Removed,
                                   .component = desc.name,
                                   .field = {}});
            continue;
        }
        if (!has)
        {
            continue;
        }
        const void* component = desc.get(entities, entity);
        for (const Scene::FieldDesc& field : desc.fields)
        {
            if (isRoot && desc.name == "LocalTransform" && (field.name == "position" || field.name == "rotation"))
            {
                continue;
            }
            const auto value = base->second.find(field.name);
            if (value != base->second.end() && !samePrefabValue(field.type, field.get(component, scene), value->second))
            {
                differences.push_back(
                    {.kind = PrefabDifferenceKind::Changed, .component = desc.name, .field = field.name});
            }
        }
    }
    return differences;
}

Result<AppliedPrefab> applyToPrefab(const Scene::Scene& scene, entt::entity root,
                                    const Scene::ComponentRegistry& components, PrefabLibrary& library,
                                    AssetManager& assets, UuidGenerator& ids, Jobs::JobSystem& jobs)
{
    const auto* link = scene.registry().try_get<Scene::PrefabLink>(root);
    if (link == nullptr || link->root != scene.idOf(root))
    {
        return fail(ErrorCode::InvalidArgument, "the entity isn't the root of a prefab's copy");
    }
    if (Result<std::shared_ptr<const Prefab>> readable = library.load(link->prefab); !readable)
    {
        return Unexpected<Error>{readable.error()};
    }
    // The file as a scene of its own, so copies of other prefabs in it stay copies.
    Scene::Scene target{ids, Memory::globalTracker(), jobs.threadCount()};
    Scene::TransformHierarchy hierarchy{target, jobs};
    components.registerAll(target);
    const std::string path = assets.find(link->prefab)->sourcePath;
    if (Result<SceneReadReport> read = loadScene(assets.files(), path, target, hierarchy, components, &library); !read)
    {
        return Unexpected<Error>{read.error()};
    }
    const Result<entt::entity> targetRoot = prefabRoot(target);
    if (!targetRoot)
    {
        return Unexpected<Error>{targetRoot.error()};
    }

    std::vector<Scene::EntityRecord> records = Scene::recordEntities(scene, components, root);
    std::unordered_map<EntityId, EntityId> inPrefab; // an entity's ID here to its ID in the prefab
    std::vector<std::size_t> addedAt;
    std::vector<Scene::EntityRecord> added;
    for (std::size_t i = 0; i < records.size(); ++i)
    {
        const std::optional<Scene::PrefabLink>& own = records[i].prefab;
        if (own && own->root == link->root && own->prefab == link->prefab && target.find(own->source))
        {
            inPrefab.emplace(records[i].id, own->source);
            continue;
        }
        addedAt.push_back(i);
        added.push_back(records[i]);
    }
    Scene::renumberEntities(components, added, [&ids] { return ids.next<IdKind::Entity>(); });
    AppliedPrefab applied;
    std::unordered_set<EntityId> newIds;
    for (std::size_t i = 0; i < added.size(); ++i)
    {
        const EntityId live = records[addedAt[i]].id;
        inPrefab.emplace(live, added[i].id);
        newIds.insert(added[i].id);
        applied.added.emplace_back(*scene.find(live), added[i].id);
        records[addedAt[i]] = std::move(added[i]);
    }
    for (Scene::EntityRecord& record : records)
    {
        if (!newIds.contains(record.id))
        {
            record.id = inPrefab.at(record.id);
            record.prefab.reset();
        }
        Scene::remapReferences(components, record,
                               [&inPrefab, &newIds](EntityId id)
                               {
                                   const auto found = inPrefab.find(id);
                                   return found != inPrefab.end() ? found->second
                                                                  : (newIds.contains(id) ? id : EntityId{});
                               });
    }
    std::vector<std::string> warnings;
    if (Result<void> matched = Scene::matchEntities(target, hierarchy, components, *targetRoot, records, warnings);
        !matched)
    {
        return Unexpected<Error>{matched.error()};
    }
    Result<std::string> text =
        writeScene(target, components, {.componentVersions = {}, .settings = false, .prefabs = &library});
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    applied.text = std::move(*text);
    return applied;
}
} // namespace Meow2::Assets
