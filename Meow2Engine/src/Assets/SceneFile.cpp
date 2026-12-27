/// @file
/// @brief Scene files (SceneFile.h): our own deterministic TOML writer, and reading through toml++.

#include <Meow2/Assets/PrefabLibrary.h>
#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>
#include <Meow2/Scene/EntityRecord.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/PrefabLink.h>

#include <toml++/toml.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace Meow2::Assets
{
namespace
{
constexpr std::string_view c_formatName = "meow2.scene";

// ---- Writing ----------------------------------------------------------------------------------------------------

/// @brief A TOML basic string: quotes, backslashes and control characters escaped; other UTF-8 kept as it is.
void appendString(std::string& out, std::string_view text)
{
    out += '"';
    for (const char c : text)
    {
        switch (c)
        {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F)
                {
                    out += std::format("\\u{:04X}", static_cast<unsigned>(static_cast<unsigned char>(c)));
                }
                else
                {
                    out += c;
                }
        }
    }
    out += '"';
}

/// @brief A TOML float: the shortest text that reads back as the same double, always with a point or exponent so it
///        stays a float ("1.0", not "1").
void appendNumber(std::string& out, double value)
{
    if (std::isnan(value))
    {
        out += "nan";
        return;
    }
    if (std::isinf(value))
    {
        out += value < 0.0 ? "-inf" : "inf";
        return;
    }
    const std::string text = std::format("{}", value);
    out += text;
    if (text.find_first_of(".eE") == std::string::npos)
    {
        out += ".0";
    }
}

void appendValue(std::string& out, const Scene::FieldValue& value)
{
    std::visit(
        [&out]<class T>(const T& v)
        {
            if constexpr (std::is_same_v<T, bool>)
            {
                out += v ? "true" : "false";
            }
            else if constexpr (std::is_same_v<T, std::int64_t>)
            {
                out += std::format("{}", v);
            }
            else if constexpr (std::is_same_v<T, double>)
            {
                appendNumber(out, v);
            }
            else if constexpr (std::is_same_v<T, std::string>)
            {
                appendString(out, v);
            }
            else if constexpr (std::is_same_v<T, std::vector<std::string>>)
            {
                out += '[';
                for (std::size_t i = 0; i < v.size(); ++i)
                {
                    out += i == 0 ? "" : ", ";
                    appendString(out, v[i]);
                }
                out += ']';
            }
            else
            {
                // Vectors and colours (up to 4 numbers) stay floats on one line, as always. Longer lists (a
                // tilemap's tiles, a polygon's points) are written as whole numbers when they all are, and wrapped a
                // fixed count per line, so changing one entry changes one line of the file and git merges the rest.
                const bool whole =
                    v.size() > 4 &&
                    std::ranges::all_of(v, [](double number)
                                        { return std::floor(number) == number && std::abs(number) < 9.0e15; });
                const std::size_t perLine = whole ? 32 : 16;
                const bool wrapped = v.size() > perLine;
                out += wrapped ? "[\n    " : "[";
                for (std::size_t i = 0; i < v.size(); ++i)
                {
                    if (i != 0)
                    {
                        out += wrapped && i % perLine == 0 ? ",\n    " : ", ";
                    }
                    if (whole)
                    {
                        out += std::format("{}", static_cast<std::int64_t>(v[i]));
                    }
                    else
                    {
                        appendNumber(out, v[i]);
                    }
                }
                out += wrapped ? ",\n]" : "]";
            }
        },
        value);
}

/// @brief A bare TOML key when it can be one (letters, digits, '_' and '-'), else a quoted one.
void appendKey(std::string& out, std::string_view key)
{
    const bool bare = !key.empty() && std::ranges::all_of(key,
                                                          [](char c)
                                                          {
                                                              return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                                                     (c >= '0' && c <= '9') || c == '_' || c == '-';
                                                          });
    if (bare)
    {
        out += key;
    }
    else
    {
        appendString(out, key);
    }
}

/// @brief One component of one entity, ready to write: its fields in writing order.
struct WrittenComponent
{
    std::string name;
    std::uint32_t version = 1;
    std::vector<std::pair<std::string, Scene::FieldValue>> fields;
};

/// @brief One entity ready to write: what goes into its block. Plain data.
struct WrittenEntity
{
    EntityId id;
    std::optional<std::string> name;
    std::vector<std::string> keys; ///< Whole lines between the name and the components (a prefab copy's).
    std::vector<WrittenComponent> components;
};

/// @brief A copy of a prefab being written. Plain data.
struct WrittenCopy
{
    std::shared_ptr<const Prefab> prefab;
    std::unordered_map<EntityId, const Scene::EntityRecord*> bySource; ///< The prefab's entities (into `prefab`).
    std::unordered_set<EntityId> present;                              ///< Those this copy still has.
};

/// @brief An array of entity IDs as TOML.
std::string idList(const std::vector<EntityId>& ids)
{
    std::vector<std::string> texts;
    texts.reserve(ids.size());
    for (const EntityId id : ids)
    {
        texts.push_back(id.uuid().toString());
    }
    std::string out;
    appendValue(out, Scene::FieldValue{std::move(texts)});
    return out;
}

/// @brief Writes one scene: collects what each entity's block holds, then the text.
class SceneWriter
{
public:
    SceneWriter(const Scene::Scene& scene, const Scene::ComponentRegistry& registry, const SceneWriteOptions& options)
        : m_scene(scene)
        , m_entities(scene.registry())
        , m_registry(registry)
        , m_options(options)
    {
    }

    Result<std::string> write()
    {
        // Saved entities only (transient ones have no IdComponent), in ID order: IDs grow with creation time, so new
        // entities go to the end and existing ones never move.
        std::vector<std::pair<EntityId, entt::entity>> ordered;
        // The storage directly: EnTT views over a const registry need an allocator with a default constructor, which
        // the scene's hasn't.
        if (const auto* ids = m_entities.storage<Scene::IdComponent>())
        {
            // A storage iterates its components; each() gives the entity with each.
            for (const auto [entity, id] : ids->each())
            {
                ordered.emplace_back(id.id, entity);
            }
        }
        std::ranges::sort(ordered, {}, &std::pair<EntityId, entt::entity>::first);
        findCopies(ordered);

        std::vector<WrittenEntity> blocks;
        blocks.reserve(ordered.size());
        for (const auto& [id, entity] : ordered)
        {
            Result<std::optional<WrittenEntity>> block = collect(id, entity);
            if (!block)
            {
                return Unexpected<Error>{block.error()};
            }
            if (*block)
            {
                blocks.push_back(std::move(**block));
            }
        }
        return text(blocks, m_options.settings ? collectSettings() : std::vector<WrittenComponent>{});
    }

private:
    /// @brief Finds the prefab copies that can be written as such: a root that's still there, of a prefab the library
    ///        has. Entities of others are written whole.
    void findCopies(const std::vector<std::pair<EntityId, entt::entity>>& ordered)
    {
        if (m_options.prefabs == nullptr)
        {
            return;
        }
        for (const auto& [id, entity] : ordered)
        {
            const auto* link = m_entities.try_get<Scene::PrefabLink>(entity);
            if (link == nullptr || link->root != id)
            {
                continue;
            }
            Result<std::shared_ptr<const Prefab>> prefab = m_options.prefabs->load(link->prefab);
            if (!prefab || (*prefab)->entities.front().id != link->source)
            {
                continue;
            }
            WrittenCopy copy{.prefab = *prefab, .bySource = {}, .present = {}};
            for (const Scene::EntityRecord& record : (*prefab)->entities)
            {
                copy.bySource.emplace(record.id, &record);
            }
            m_copies.emplace(id, std::move(copy));
        }
        for (const auto& [id, entity] : ordered)
        {
            if (const auto* link = m_entities.try_get<Scene::PrefabLink>(entity); recordOf(link) != nullptr)
            {
                m_copies.at(link->root).present.insert(link->source);
            }
        }
    }

    /// @brief The prefab's entity a link names, or null when the entity is to be written whole.
    const Scene::EntityRecord* recordOf(const Scene::PrefabLink* link) const
    {
        const auto copy = link != nullptr ? m_copies.find(link->root) : m_copies.end();
        if (copy == m_copies.end() || copy->second.prefab->id != link->prefab)
        {
            return nullptr;
        }
        const auto record = copy->second.bySource.find(link->source);
        return record != copy->second.bySource.end() ? record->second : nullptr;
    }

    /// @brief A value of the prefab as this copy has it: references to the prefab's entities are to the copy's.
    Scene::FieldValue inCopy(const Scene::PrefabLink& link, Scene::FieldType type, const Scene::FieldValue& value) const
    {
        const auto* text = type == Scene::FieldType::Entity ? std::get_if<std::string>(&value) : nullptr;
        const Result<Uuid> uuid = text != nullptr && !text->empty() ? Uuid::parse(*text) : fail(ErrorCode::NotFound);
        if (!uuid || uuid->kind() != IdKind::Entity)
        {
            return value;
        }
        const WrittenCopy& copy = m_copies.at(link.root);
        const EntityId source{*uuid};
        if (!copy.bySource.contains(source))
        {
            return value;
        }
        const EntityId id =
            source == copy.prefab->entities.front().id ? link.root : Scene::prefabEntityId(link.root, source);
        // An entity this copy doesn't have reads back as none, so that's no difference either.
        return m_scene.find(id) ? id.uuid().toString() : std::string{};
    }

    /// @brief What an entity's block holds; nothing for an entity that's just as its prefab has it.
    Result<std::optional<WrittenEntity>> collect(EntityId id, entt::entity entity)
    {
        const auto* link = m_entities.try_get<Scene::PrefabLink>(entity);
        const Scene::EntityRecord* record = recordOf(link);
        const auto* missing = record == nullptr ? m_entities.try_get<Scene::MissingPrefab>(entity) : nullptr;
        const bool copyRoot = record != nullptr && link->root == id;
        WrittenEntity block{.id = id, .name = {}, .keys = {}, .components = {}};
        const auto* name = m_entities.try_get<Scene::NameComponent>(entity);
        const std::string_view nameText = name != nullptr ? std::string_view{name->name} : std::string_view{};
        if (record != nullptr ? copyRoot || nameText != record->name : !nameText.empty())
        {
            block.name = std::string{nameText};
        }

        for (const Scene::ComponentDesc& desc : m_registry.components())
        {
            // Settings are the scene's, written as [settings.*].
            if (desc.setting || !desc.has(m_entities, entity))
            {
                continue;
            }
            Result<std::optional<WrittenComponent>> written = collect(desc, entity, record, link, copyRoot);
            if (!written)
            {
                return Unexpected<Error>{written.error()};
            }
            if (*written)
            {
                block.components.push_back(std::move(**written));
            }
        }
        std::vector<Scene::UnknownComponent> unknown;
        if (const auto* kept = m_entities.try_get<Scene::UnknownComponents>(entity))
        {
            unknown = kept->components;
        }
        collectUnknown(entity, unknown, record, block);

        if (copyRoot)
        {
            const WrittenCopy& copy = m_copies.at(id);
            block.keys.push_back(std::format("prefab = \"{}\"", link->prefab.uuid().toString()));
            std::vector<EntityId> removed;
            for (const Scene::EntityRecord& source : copy.prefab->entities)
            {
                if (!copy.present.contains(source.id))
                {
                    removed.push_back(source.id);
                }
            }
            if (!removed.empty())
            {
                std::ranges::sort(removed);
                block.keys.push_back("removed = " + idList(removed));
            }
            m_hasCopies = true;
        }
        else if (record != nullptr)
        {
            block.keys.push_back(std::format("copy = \"{}\"", link->root.uuid().toString()));
            block.keys.push_back(std::format("source = \"{}\"", link->source.uuid().toString()));
        }
        if (record != nullptr)
        {
            const std::vector<std::string> removed = removedComponents(entity, unknown, *record);
            addRemovedComponents(removed, block);
            if (!copyRoot && !block.name && block.components.empty() && removed.empty())
            {
                return std::optional<WrittenEntity>{};
            }
        }
        if (missing != nullptr)
        {
            writeMissing(*missing, block);
        }
        std::ranges::sort(block.components, {}, &WrittenComponent::name);
        return std::optional<WrittenEntity>{std::move(block)};
    }

    /// @brief What's written of one component: all of it, or for an entity of a copy only what differs from the
    ///        prefab's; nothing when nothing does.
    Result<std::optional<WrittenComponent>> collect(const Scene::ComponentDesc& desc, entt::entity entity,
                                                    const Scene::EntityRecord* record, const Scene::PrefabLink* link,
                                                    bool copyRoot) const
    {
        const Scene::FieldTable* base = nullptr;
        if (record != nullptr)
        {
            const auto found =
                std::ranges::find(record->components, desc.name,
                                  [](const auto& component) -> const std::string& { return component.first; });
            base = found != record->components.end() ? &found->second : nullptr;
        }
        const auto target = m_options.componentVersions.find(desc.name);
        const std::uint32_t version = target != m_options.componentVersions.end() ? target->second : desc.version;
        WrittenComponent written{.name = desc.name, .version = version, .fields = {}};
        const void* component = desc.get(m_entities, entity);
        // Known fields in their declared order, which reads better than alphabetical (position, rotation, scale) and
        // is just as deterministic.
        for (const Scene::FieldDesc& field : desc.fields)
        {
            Scene::FieldValue value = field.get(component, m_scene);
            if (base != nullptr)
            {
                // Where a copy stands is always its own, also when it happens to stand where the prefab does.
                const bool placement =
                    copyRoot && desc.name == "LocalTransform" && (field.name == "position" || field.name == "rotation");
                const auto same = base->find(field.name);
                if (!placement && same != base->end() &&
                    samePrefabValue(field.type, value, inCopy(*link, field.type, same->second)))
                {
                    continue;
                }
            }
            written.fields.emplace_back(field.name, std::move(value));
        }
        if (base != nullptr && written.fields.empty())
        {
            return std::optional<WrittenComponent>{};
        }
        if (version != desc.version)
        {
            // An older version is always written whole: a migration may need any of the fields.
            Scene::FieldTable table = Scene::toFieldTable(desc, component, m_scene);
            if (Result<void> migrated = Scene::migrate(desc, table, desc.version, version); !migrated)
            {
                return Unexpected<Error>{migrated.error()};
            }
            written.fields.assign(std::make_move_iterator(table.begin()), std::make_move_iterator(table.end()));
        }
        return std::optional<WrittenComponent>{std::move(written)};
    }

    /// @brief Adds the components this build doesn't know, as they were read; in a copy only what differs.
    void collectUnknown(entt::entity entity, const std::vector<Scene::UnknownComponent>& unknown,
                        const Scene::EntityRecord* record, WrittenEntity& block) const
    {
        for (const Scene::UnknownComponent& kept : unknown)
        {
            // A component this build does know wins over a kept copy of the same name.
            const Scene::ComponentDesc* desc = m_registry.find(kept.name);
            if (desc != nullptr && !desc->setting && desc->has(m_entities, entity))
            {
                continue;
            }
            const Scene::FieldTable* base = nullptr;
            if (record != nullptr)
            {
                const auto found = std::ranges::find(record->unknown, kept.name, &Scene::UnknownComponent::name);
                base = found != record->unknown.end() && found->version == kept.version ? &found->fields : nullptr;
            }
            WrittenComponent written{.name = kept.name, .version = kept.version, .fields = {}};
            for (const auto& [key, value] : kept.fields)
            {
                const auto same = base != nullptr ? base->find(key) : kept.fields.end();
                if (base == nullptr || same == base->end() || same->second != value)
                {
                    written.fields.emplace_back(key, value);
                }
            }
            if (base == nullptr || !written.fields.empty())
            {
                block.components.push_back(std::move(written));
            }
        }
    }

    /// @brief The prefab's components a copy's entity doesn't have, sorted.
    std::vector<std::string> removedComponents(entt::entity entity, const std::vector<Scene::UnknownComponent>& unknown,
                                               const Scene::EntityRecord& record) const
    {
        std::vector<std::string> removed;
        for (const auto& [name, table] : record.components)
        {
            const Scene::ComponentDesc* desc = m_registry.find(name);
            if (desc != nullptr && !desc->has(m_entities, entity))
            {
                removed.push_back(name);
            }
        }
        for (const Scene::UnknownComponent& component : record.unknown)
        {
            if (std::ranges::find(unknown, component.name, &Scene::UnknownComponent::name) == unknown.end())
            {
                removed.push_back(component.name);
            }
        }
        std::ranges::sort(removed);
        return removed;
    }

    static void addRemovedComponents(const std::vector<std::string>& removed, WrittenEntity& block)
    {
        if (!removed.empty())
        {
            std::string line = "removedComponents = ";
            appendValue(line, Scene::FieldValue{removed});
            block.keys.push_back(std::move(line));
        }
    }

    /// @brief Writes back what a file said about a copy whose prefab wasn't found: the root's kept components into its
    ///        block (where it stands now winning), and a block per other entity.
    void writeMissing(const Scene::MissingPrefab& missing, WrittenEntity& block)
    {
        m_hasCopies = true;
        block.keys.push_back(std::format("prefab = \"{}\"", missing.prefab.uuid().toString()));
        if (!missing.removed.empty())
        {
            block.keys.push_back("removed = " + idList(missing.removed));
        }
        for (const Scene::KeptPrefabEntity& kept : missing.entities)
        {
            WrittenEntity child{.id = {}, .name = kept.name, .keys = {}, .components = {}};
            WrittenEntity& into = kept.source.isValid() ? child : block;
            if (kept.source.isValid())
            {
                child.id = Scene::prefabEntityId(block.id, kept.source);
                child.keys.push_back(std::format("copy = \"{}\"", block.id.uuid().toString()));
                child.keys.push_back(std::format("source = \"{}\"", kept.source.uuid().toString()));
            }
            addRemovedComponents(kept.removedComponents, into);
            for (const Scene::UnknownComponent& component : kept.components)
            {
                const auto live = std::ranges::find(into.components, component.name, &WrittenComponent::name);
                if (live == into.components.end())
                {
                    WrittenComponent written{.name = component.name, .version = component.version, .fields = {}};
                    written.fields.assign(component.fields.begin(), component.fields.end());
                    into.components.push_back(std::move(written));
                    continue;
                }
                // The placeholder has only its place; what the file didn't say isn't turned into an override.
                std::erase_if(live->fields,
                              [&component](const auto& field)
                              {
                                  return field.first != "position" && field.first != "rotation" &&
                                         field.first != "entity" && !component.fields.contains(field.first);
                              });
            }
            if (kept.source.isValid())
            {
                m_keptBlocks.push_back(std::move(child));
            }
        }
    }

    /// @brief The scene's settings (Environment, the audio buses, ...): one table each, in registration order and the
    ///        registry's field order, listed in [components] with their version like components. Only the settings the
    ///        scene has its own value for: the others are their defaults.
    std::vector<WrittenComponent> collectSettings()
    {
        std::vector<WrittenComponent> settings;
        for (const Scene::ComponentDesc& desc : m_registry.components())
        {
            const void* value = desc.setting && desc.findSetting != nullptr ? desc.findSetting(m_scene) : nullptr;
            if (value == nullptr)
            {
                continue;
            }
            WrittenComponent written{.name = desc.name, .version = desc.version, .fields = {}};
            for (const Scene::FieldDesc& field : desc.fields)
            {
                written.fields.emplace_back(field.name, field.get(value, m_scene));
            }
            m_versions[desc.name] = desc.version;
            settings.push_back(std::move(written));
        }
        return settings;
    }

    static void appendFields(std::string& out, std::string_view group, const WrittenComponent& component)
    {
        out += std::format("\n[{}.", group);
        appendKey(out, component.name);
        out += "]\n";
        for (const auto& [key, value] : component.fields)
        {
            appendKey(out, key);
            out += " = ";
            appendValue(out, value);
            out += '\n';
        }
    }

    /// @brief A line for the components of a block in another version than [components] says: what was kept of a copy
    ///        whose prefab is missing may be older than the rest of the file. Empty when there are none.
    std::string ownVersions(const WrittenEntity& block) const
    {
        std::string line;
        for (const WrittenComponent& component : block.components)
        {
            if (m_versions.at(component.name) != component.version)
            {
                line += line.empty() ? "versions = { " : ", ";
                appendKey(line, component.name);
                line += std::format(" = {}", component.version);
            }
        }
        return line.empty() ? line : line + " }\n";
    }

    std::string text(std::vector<WrittenEntity>& blocks, const std::vector<WrittenComponent>& settings)
    {
        if (!m_keptBlocks.empty())
        {
            for (WrittenEntity& kept : m_keptBlocks)
            {
                std::ranges::sort(kept.components, {}, &WrittenComponent::name);
                blocks.push_back(std::move(kept));
            }
            std::ranges::sort(blocks, {}, &WrittenEntity::id);
        }
        for (const WrittenEntity& block : blocks)
        {
            for (const WrittenComponent& component : block.components)
            {
                m_versions.try_emplace(component.name, component.version);
            }
        }
        std::string out;
        out +=
            "# Meow2 scene. Entities are sorted by ID and each is one block, so edits to different entities merge.\n";
        // Scenes without copies stay readable by builds from before prefabs.
        out += std::format("format = \"{}\"\nversion = {}\n", c_formatName, m_hasCopies ? c_sceneFormatVersion : 1U);
        out += "\n[components]\n";
        for (const auto& [name, version] : m_versions)
        {
            appendKey(out, name);
            out += std::format(" = {}\n", version);
        }
        for (const WrittenComponent& setting : settings)
        {
            appendFields(out, "settings", setting);
        }
        for (const WrittenEntity& block : blocks)
        {
            out += std::format("\n[[entity]]\nid = \"{}\"\n", block.id.uuid().toString());
            if (block.name)
            {
                out += "name = ";
                appendString(out, *block.name);
                out += '\n';
            }
            for (const std::string& line : block.keys)
            {
                out += line + '\n';
            }
            out += ownVersions(block);
            for (const WrittenComponent& component : block.components)
            {
                appendFields(out, "entity", component);
            }
        }
        return out;
    }

    const Scene::Scene& m_scene;
    const Scene::Scene::Registry& m_entities;
    const Scene::ComponentRegistry& m_registry;
    const SceneWriteOptions& m_options;
    std::unordered_map<EntityId, WrittenCopy> m_copies;           ///< By the copy's root.
    std::map<std::string, std::uint32_t, std::less<>> m_versions; ///< What [components] lists.
    std::vector<WrittenEntity> m_keptBlocks;                      ///< Of copies whose prefab is missing.
    bool m_hasCopies = false;                                     ///< The file needs version 2.
};

// ---- Reading ----------------------------------------------------------------------------------------------------

/// @brief A TOML value as a field value; nothing for shapes components never have (tables, mixed arrays, dates).
std::optional<Scene::FieldValue> toFieldValue(const toml::node& node)
{
    if (const auto* flag = node.as_boolean())
    {
        return Scene::FieldValue{flag->get()};
    }
    if (const auto* integer = node.as_integer())
    {
        return Scene::FieldValue{integer->get()};
    }
    if (const auto* number = node.as_floating_point())
    {
        return Scene::FieldValue{number->get()};
    }
    if (const auto* text = node.as_string())
    {
        return Scene::FieldValue{text->get()};
    }
    if (const auto* array = node.as_array())
    {
        // A list of text (asset IDs): every element a string.
        if (!array->empty() && array->front().is_string())
        {
            std::vector<std::string> texts;
            texts.reserve(array->size());
            for (const toml::node& element : *array)
            {
                const auto* text = element.as_string();
                if (text == nullptr)
                {
                    return std::nullopt;
                }
                texts.push_back(text->get());
            }
            return Scene::FieldValue{std::move(texts)};
        }
        std::vector<double> numbers;
        numbers.reserve(array->size());
        for (const toml::node& element : *array)
        {
            if (const auto* number = element.as_floating_point())
            {
                numbers.push_back(number->get());
            }
            else if (const auto* integer = element.as_integer())
            {
                numbers.push_back(static_cast<double>(integer->get()));
            }
            else
            {
                return std::nullopt;
            }
        }
        return Scene::FieldValue{std::move(numbers)};
    }
    return std::nullopt;
}

/// @brief A component as read, in the version it was written in.
struct ReadComponent
{
    std::string name;
    std::uint32_t version = 1;
    Scene::FieldTable fields;
};

/// @brief One entity as read, before anything is created.
struct ReadEntity
{
    EntityId id;
    std::optional<std::string> name;
    std::vector<ReadComponent> components; ///< In file order.
    // Copies of prefabs:
    AssetId prefab{};                             ///< On a copy's root: its prefab.
    EntityId copy{};                              ///< On another entity of a copy: the copy's root.
    EntityId source{};                            ///< Likewise: the entity in the prefab.
    std::vector<EntityId> removed{};              ///< On a copy's root: the prefab's entities it doesn't have.
    std::vector<std::string> removedComponents{}; ///< The prefab's components this entity doesn't have.
    std::optional<Scene::PrefabLink> link{};      ///< What the entity gets.
    std::optional<Scene::MissingPrefab> missing{};
};

/// @brief An ID of kind `Id` from a text node; invalid when it isn't one.
template <class Id>
Id readId(const toml::node* node)
{
    const auto* text = node != nullptr ? node->as_string() : nullptr;
    const Result<Uuid> uuid = text != nullptr ? Uuid::parse(text->get()) : Result<Uuid>{fail(ErrorCode::NotFound)};
    return uuid && uuid->kind() == Id::c_kind ? Id{*uuid} : Id{};
}

/// @brief The texts of an array; what isn't text is left out.
std::vector<std::string> readTexts(const toml::node* node)
{
    std::vector<std::string> texts;
    if (const auto* array = node != nullptr ? node->as_array() : nullptr)
    {
        for (const toml::node& element : *array)
        {
            if (const auto* text = element.as_string())
            {
                texts.push_back(text->get());
            }
        }
    }
    return texts;
}

/// @brief Puts a copy's own values over its prefab's component.
///
/// Values written in an older version of the component are upgraded together with the prefab's: a migration may need
/// fields the copy didn't change, so the prefab's component goes down to that version, takes the values, and comes
/// back up.
/// @return A warning, or empty.
std::string overlay(const Scene::ComponentDesc& desc, Scene::FieldTable& base, const ReadComponent& own)
{
    if (own.version > desc.version)
    {
        return std::format("{} is version {}, newer than this build's {}; the prefab's values are used", desc.name,
                           own.version, desc.version);
    }
    Scene::FieldTable merged = base;
    if (own.version < desc.version && !Scene::migrate(desc, merged, desc.version, own.version))
    {
        // No way down: take the values whose fields still have their names.
        for (const auto& [key, value] : own.fields)
        {
            if (const auto field = base.find(key); field != base.end())
            {
                field->second = value;
            }
        }
        return std::format("{} was saved in version {}; values whose fields were renamed since are lost", desc.name,
                           own.version);
    }
    for (const auto& [key, value] : own.fields)
    {
        merged.insert_or_assign(key, value);
    }
    if (own.version < desc.version)
    {
        if (Result<void> up = Scene::migrate(desc, merged, own.version, desc.version); !up)
        {
            return up.error().message + "; the prefab's values are used";
        }
    }
    base = std::move(merged);
    return {};
}

/// @brief One entity of a copy: the prefab's, with the copy's own values over it.
ReadEntity mergeCopy(Scene::EntityRecord&& record, const ReadEntity* own, const Scene::ComponentRegistry& registry,
                     std::vector<std::string>& warnings)
{
    ReadEntity entity{.id = record.id, .name = std::move(record.name), .components = {}};
    entity.link = record.prefab;
    std::vector<const ReadComponent*> added;
    if (own != nullptr)
    {
        if (own->name)
        {
            entity.name = own->name;
        }
        for (const ReadComponent& component : own->components)
        {
            added.push_back(&component);
        }
    }
    const auto removed = [own](const std::string& name)
    {
        return own != nullptr && std::ranges::find(own->removedComponents, name) != own->removedComponents.end();
    };
    // The copy's values for a component, taken off the list of those the prefab doesn't have. By description, so an
    // old name of the component finds it too.
    const auto takeOwn = [&added, &registry](const std::string& name) -> const ReadComponent*
    {
        const Scene::ComponentDesc* desc = registry.find(name);
        const auto found = std::ranges::find_if(
            added, [&](const ReadComponent* candidate)
            { return candidate->name == name || (desc != nullptr && registry.find(candidate->name) == desc); });
        if (found == added.end())
        {
            return nullptr;
        }
        const ReadComponent* component = *found;
        added.erase(found);
        return component;
    };
    for (auto& [name, fields] : record.components)
    {
        const Scene::ComponentDesc* desc = registry.find(name);
        const ReadComponent* values = takeOwn(name);
        if (desc == nullptr || removed(name))
        {
            continue;
        }
        if (values != nullptr)
        {
            if (std::string warning = overlay(*desc, fields, *values); !warning.empty())
            {
                warnings.push_back(std::format("entity {}: {}", entity.id.uuid().toString(), warning));
            }
        }
        entity.components.push_back({.name = name, .version = desc->version, .fields = std::move(fields)});
    }
    for (Scene::UnknownComponent& unknown : record.unknown)
    {
        const ReadComponent* values = takeOwn(unknown.name);
        if (removed(unknown.name))
        {
            continue;
        }
        if (values != nullptr && values->version == unknown.version)
        {
            for (const auto& [key, value] : values->fields)
            {
                unknown.fields.insert_or_assign(key, value);
            }
        }
        entity.components.push_back(
            {.name = unknown.name, .version = unknown.version, .fields = std::move(unknown.fields)});
    }
    for (const ReadComponent* component : added)
    {
        entity.components.push_back(*component);
    }
    return entity;
}

/// @brief A copy whose prefab wasn't found: its root alone, where it stands, with the file's lines kept.
ReadEntity missingCopy(const ReadEntity& root, const std::vector<const ReadEntity*>& blocks,
                       const Scene::ComponentRegistry& registry)
{
    ReadEntity entity{.id = root.id, .name = root.name, .components = {}};
    Scene::MissingPrefab missing{.prefab = root.prefab, .removed = root.removed, .entities = {}};
    const auto keep = [&missing](const ReadEntity& block)
    {
        Scene::KeptPrefabEntity kept{
            .source = block.source, .name = {}, .removedComponents = block.removedComponents, .components = {}};
        if (block.source.isValid())
        {
            kept.name = block.name; // the root's is on the entity
        }
        for (const ReadComponent& component : block.components)
        {
            kept.components.push_back(
                {.name = component.name, .version = component.version, .fields = component.fields});
        }
        missing.entities.push_back(std::move(kept));
    };
    keep(root);
    for (const ReadEntity* block : blocks)
    {
        keep(*block);
    }
    for (const ReadComponent& component : root.components)
    {
        const Scene::ComponentDesc* desc = registry.find(component.name);
        if (desc != nullptr && (desc->name == "LocalTransform" || desc->name == "Parent"))
        {
            entity.components.push_back(component);
        }
    }
    // Its parent is a live component from here on, so moving the placeholder elsewhere is kept.
    std::erase_if(missing.entities.front().components,
                  [](const Scene::UnknownComponent& component) { return component.name == "Parent"; });
    entity.missing = std::move(missing);
    return entity;
}

/// @brief Makes an entity's references to entities its copy doesn't have name none: one that names nobody would stop
///        its component's other values from being read.
void clearReferences(ReadEntity& entity, EntityId root, const std::unordered_set<EntityId>& gone,
                     const Scene::ComponentRegistry& registry)
{
    if (gone.empty())
    {
        return;
    }
    std::unordered_set<std::string> texts;
    for (const EntityId source : gone)
    {
        texts.insert(Scene::prefabEntityId(root, source).uuid().toString());
    }
    for (ReadComponent& component : entity.components)
    {
        const Scene::ComponentDesc* desc = registry.find(component.name);
        if (desc == nullptr)
        {
            continue;
        }
        for (const Scene::FieldDesc& field : desc->fields)
        {
            const auto value =
                field.type == Scene::FieldType::Entity ? component.fields.find(field.name) : component.fields.end();
            if (value == component.fields.end())
            {
                continue;
            }
            if (auto* text = std::get_if<std::string>(&value->second); text != nullptr && texts.contains(*text))
            {
                text->clear();
            }
        }
    }
}

/// @brief Fills in the copies of prefabs: each root's block and the blocks of its other entities become every entity
///        of the copy.
Result<std::vector<ReadEntity>> expandCopies(std::vector<ReadEntity> read, const Scene::ComponentRegistry& registry,
                                             PrefabLibrary* prefabs, const std::string& where,
                                             std::vector<std::string>& warnings)
{
    std::unordered_map<EntityId, std::vector<const ReadEntity*>> blocks; // of a copy's entities, by its root
    std::unordered_map<EntityId, const ReadEntity*> plain;               // ordinary entities
    std::unordered_set<EntityId> taken;
    std::unordered_set<EntityId> roots;
    for (const ReadEntity& entity : read)
    {
        if (entity.copy.isValid())
        {
            blocks[entity.copy].push_back(&entity);
            continue;
        }
        taken.insert(entity.id);
        if (entity.prefab.isValid())
        {
            roots.insert(entity.id);
        }
        else
        {
            plain.emplace(entity.id, &entity);
        }
    }
    if (roots.empty() && blocks.empty())
    {
        return read;
    }
    for (const auto& [root, entities] : blocks)
    {
        if (!roots.contains(root))
        {
            warnings.push_back(std::format("{}: {} entities of the prefab copy {}, which isn't there; skipped", where,
                                           entities.size(), root.uuid().toString()));
        }
    }
    std::vector<ReadEntity> all;
    all.reserve(read.size());
    for (ReadEntity& entity : read)
    {
        if (entity.copy.isValid())
        {
            continue;
        }
        if (!entity.prefab.isValid())
        {
            continue; // after the copies: one of them may turn out to have it
        }
        const std::string idText = entity.id.uuid().toString();
        std::vector<const ReadEntity*> own = blocks[entity.id];
        Result<std::shared_ptr<const Prefab>> prefab =
            prefabs != nullptr
                ? prefabs->load(entity.prefab)
                : Result<std::shared_ptr<const Prefab>>{fail(ErrorCode::Unsupported, "prefabs aren't read here")};
        if (!prefab)
        {
            warnings.push_back(std::format("{}: entity {}: its prefab can't be used: {}; what the file says about it "
                                           "is kept",
                                           where, idText, prefab.error().message));
            all.push_back(missingCopy(entity, own, registry));
            continue;
        }
        std::unordered_map<EntityId, EntityId> parentOf; // in the prefab
        for (const Scene::EntityRecord& record : (*prefab)->entities)
        {
            const auto parent = std::ranges::find(record.components, std::string{"Parent"},
                                                  &std::pair<std::string, Scene::FieldTable>::first);
            if (parent != record.components.end())
            {
                if (const auto field = parent->second.find("entity"); field != parent->second.end())
                {
                    const auto* text = std::get_if<std::string>(&field->second);
                    const Result<Uuid> uuid =
                        text != nullptr ? Uuid::parse(*text) : Result<Uuid>{fail(ErrorCode::NotFound)};
                    if (uuid && uuid->kind() == IdKind::Entity)
                    {
                        parentOf.emplace(record.id, EntityId{*uuid});
                    }
                }
            }
        }
        std::unordered_set<EntityId> gone{entity.removed.begin(), entity.removed.end()};
        const std::size_t firstOfCopy = all.size();
        std::vector<Scene::EntityRecord> copy = copyPrefab(**prefab, entity.id, registry);
        for (Scene::EntityRecord& record : copy)
        {
            const EntityId source = record.prefab->source;
            const bool isRoot = record.id == entity.id;
            const auto block = std::ranges::find_if(own, [source](const ReadEntity* e) { return e->source == source; });
            const ReadEntity* values = isRoot ? &entity : (block != own.end() ? *block : nullptr);
            // Added to this copy first, then applied to the prefab: the file still has it as an ordinary entity.
            const auto applied = !isRoot && values == nullptr ? plain.find(record.id) : plain.end();
            if (applied != plain.end())
            {
                values = applied->second;
                plain.erase(applied);
                taken.erase(record.id);
            }
            if (block != own.end())
            {
                own.erase(block);
            }
            // Removed, or under something removed (a child the prefab got since) unless this copy moved it away.
            const auto parent = parentOf.find(source);
            const bool moved =
                values != nullptr &&
                (std::ranges::find(values->removedComponents, "Parent") != values->removedComponents.end() ||
                 std::ranges::find(values->components, "Parent", &ReadComponent::name) != values->components.end());
            if (!isRoot &&
                (gone.contains(source) || (parent != parentOf.end() && gone.contains(parent->second) && !moved)))
            {
                gone.insert(source);
                continue;
            }
            if (!isRoot && !taken.insert(record.id).second)
            {
                return fail(ErrorCode::AlreadyExists,
                            std::format("{}: entity {} is there twice", where, record.id.uuid().toString()));
            }
            std::vector<std::string> problems;
            all.push_back(mergeCopy(std::move(record), values, registry, problems));
            for (const std::string& problem : problems)
            {
                warnings.push_back(std::format("{}: {}", where, problem));
            }
        }
        for (std::size_t i = firstOfCopy; i < all.size(); ++i)
        {
            clearReferences(all[i], entity.id, gone, registry);
        }
        for (const ReadEntity* leftOver : own)
        {
            warnings.push_back(std::format("{}: entity {}: its prefab no longer has {}; this copy's changes to it are "
                                           "dropped",
                                           where, idText, leftOver->source.uuid().toString()));
        }
    }
    for (ReadEntity& entity : read)
    {
        if (plain.contains(entity.id) && !entity.copy.isValid() && !entity.prefab.isValid())
        {
            all.push_back(std::move(entity));
        }
    }
    return all;
}
} // namespace

Result<std::string> writeScene(const Scene::Scene& scene, const Scene::ComponentRegistry& registry,
                               const SceneWriteOptions& options)
{
    return SceneWriter{scene, registry, options}.write();
}

Result<SceneReadReport> readScene(std::string_view text, Scene::Scene& scene, Scene::TransformHierarchy& hierarchy,
                                  const Scene::ComponentRegistry& registry, std::string_view source,
                                  PrefabLibrary* prefabs)
{
    const std::string where = source.empty() ? std::string{"scene"} : std::string{source};
    toml::parse_result parsed = toml::parse(text, source);
    if (!parsed)
    {
        const toml::parse_error& error = parsed.error();
        return fail(ErrorCode::ParseError, std::format("{}({}:{}): {}", where, error.source().begin.line,
                                                       error.source().begin.column, error.description()));
    }
    const toml::table& root = parsed.table();
    if (root["format"].value_or(std::string_view{}) != c_formatName)
    {
        return fail(ErrorCode::ParseError,
                    std::format("{}: not a Meow2 scene (format = \"{}\" missing)", where, c_formatName));
    }
    const std::int64_t formatVersion = root["version"].value_or(std::int64_t{0});
    if (formatVersion < 1)
    {
        return fail(ErrorCode::ParseError, std::format("{}: no valid format version", where));
    }
    if (formatVersion > static_cast<std::int64_t>(c_sceneFormatVersion))
    {
        return fail(ErrorCode::Unsupported,
                    std::format("{}: saved by a newer Meow2 (scene format {}, this build reads up to {})", where,
                                formatVersion, c_sceneFormatVersion));
    }

    SceneReadReport report;
    std::unordered_map<std::string, std::uint32_t> versions;
    if (const toml::table* table = root["components"].as_table())
    {
        for (const auto& [key, node] : *table)
        {
            const std::int64_t version = node.value_or(std::int64_t{1});
            versions.emplace(std::string{key.str()}, static_cast<std::uint32_t>(std::clamp<std::int64_t>(
                                                         version, 1, std::numeric_limits<std::uint32_t>::max())));
        }
    }

    // Scene settings ([settings.Environment], [settings.MusicBus], ...), read like a component's table. Applied after
    // the entities, so a file that can't be read changes nothing.
    std::optional<Scene::Environment> readEnvironment;
    std::vector<std::pair<const Scene::ComponentDesc*, Scene::FieldTable>> readSettings; ///< The other settings.
    if (const toml::table* settings = root["settings"].as_table())
    {
        for (const auto& [key, node] : *settings)
        {
            const std::string name{key.str()};
            const Scene::ComponentDesc* desc = registry.find(name);
            const toml::table* fields = node.as_table();
            if (desc == nullptr || !desc->setting || desc->settingOf == nullptr || fields == nullptr)
            {
                report.warnings.push_back(std::format("{}: setting '{}' isn't known here; skipped", where, name));
                continue;
            }
            Scene::FieldTable values;
            for (const auto& [fieldKey, fieldNode] : *fields)
            {
                if (std::optional<Scene::FieldValue> value = toFieldValue(fieldNode))
                {
                    values.emplace(std::string{fieldKey.str()}, std::move(*value));
                }
            }
            const auto listed = versions.find(name);
            const std::uint32_t version = listed != versions.end() ? listed->second : 1;
            if (version < desc->version)
            {
                if (Result<void> migrated = Scene::migrate(*desc, values, version, desc->version); !migrated)
                {
                    report.warnings.push_back(
                        std::format("{}: {}; the defaults are used", where, migrated.error().message));
                    continue;
                }
            }
            if (name != "Environment")
            {
                readSettings.emplace_back(desc, std::move(values));
                continue;
            }
            Scene::Environment environment;
            std::vector<std::string> fieldWarnings;
            if (Result<void> set = Scene::fromFieldTable(*desc, &environment, values, scene, fieldWarnings); !set)
            {
                fieldWarnings.push_back(set.error().message);
            }
            for (std::string& warning : fieldWarnings)
            {
                report.warnings.push_back(std::format("{}: settings: {}", where, std::move(warning)));
            }
            readEnvironment = environment;
        }
    }

    // Pass 1: read and check everything, so a file that can't be read adds nothing to the scene.
    std::vector<ReadEntity> read;
    std::unordered_set<EntityId> seen;
    if (const toml::node_view entityNodes = root["entity"]; entityNodes)
    {
        const toml::array* array = entityNodes.as_array();
        if (array == nullptr)
        {
            return fail(ErrorCode::ParseError, std::format("{}: 'entity' must be an array of tables", where));
        }
        for (std::size_t index = 0; index < array->size(); ++index)
        {
            const toml::table* table = (*array)[index].as_table();
            if (table == nullptr)
            {
                return fail(ErrorCode::ParseError, std::format("{}: entity {} isn't a table", where, index + 1));
            }
            const std::string idText{(*table)["id"].value_or(std::string_view{})};
            Result<Uuid> uuid = Uuid::parse(idText);
            Result<EntityId> id = fail(ErrorCode::ParseError, "");
            if (uuid)
            {
                id = EntityId::fromUuid(*uuid);
            }
            else
            {
                id = Unexpected<Error>{uuid.error()};
            }
            if (!id)
            {
                return fail(ErrorCode::ParseError,
                            std::format("{}: entity {} has no valid id ({})", where, index + 1, id.error().message));
            }
            const EntityId copy = readId<EntityId>(table->get("copy"));
            // A copy's other entities are found by their source; their own ID follows from it.
            if (!copy.isValid() && (!seen.insert(*id).second || scene.find(*id)))
            {
                return fail(ErrorCode::AlreadyExists, std::format("{}: entity {} is there twice", where, idText));
            }
            ReadEntity entity{.id = *id, .name = {}, .components = {}};
            entity.name = (*table)["name"].value<std::string>();
            entity.prefab = readId<AssetId>(table->get("prefab"));
            entity.copy = copy;
            entity.source = readId<EntityId>(table->get("source"));
            entity.removedComponents = readTexts(table->get("removedComponents"));
            for (const std::string& removed : readTexts(table->get("removed")))
            {
                if (const Result<Uuid> gone = Uuid::parse(removed); gone && gone->kind() == IdKind::Entity)
                {
                    entity.removed.push_back(EntityId{*gone});
                }
            }
            const toml::table* ownVersions = table->get_as<toml::table>("versions");
            for (const auto& [key, node] : *table)
            {
                constexpr std::array<std::string_view, 8> c_entityKeys{
                    "id", "name", "prefab", "copy", "source", "removed", "removedComponents", "versions"};
                if (std::ranges::find(c_entityKeys, key.str()) != c_entityKeys.end())
                {
                    continue;
                }
                const toml::table* fields = node.as_table();
                if (fields == nullptr)
                {
                    report.warnings.push_back(
                        std::format("{}: entity {}: '{}' isn't a component table; skipped", where, idText, key.str()));
                    continue;
                }
                Scene::FieldTable values;
                for (const auto& [fieldKey, fieldNode] : *fields)
                {
                    if (std::optional<Scene::FieldValue> value = toFieldValue(fieldNode))
                    {
                        values.emplace(std::string{fieldKey.str()}, std::move(*value));
                    }
                    else
                    {
                        report.warnings.push_back(
                            std::format("{}: entity {}: {}.{} has a shape no component uses; skipped", where, idText,
                                        key.str(), fieldKey.str()));
                    }
                }
                const std::string name{key.str()};
                const auto listed = versions.find(name);
                std::uint32_t version = listed != versions.end() ? listed->second : 1;
                if (ownVersions != nullptr)
                {
                    version = (*ownVersions)[name].value<std::uint32_t>().value_or(version);
                }
                entity.components.push_back({.name = name, .version = version, .fields = std::move(values)});
            }
            read.push_back(std::move(entity));
        }
    }

    // Copies of prefabs become all their entities, so the passes below needn't know about prefabs.
    Result<std::vector<ReadEntity>> expanded = expandCopies(std::move(read), registry, prefabs, where, report.warnings);
    if (!expanded)
    {
        return Unexpected<Error>{expanded.error()};
    }
    read = std::move(*expanded);
    for (const ReadEntity& entity : read)
    {
        if (entity.link && scene.find(entity.id))
        {
            return fail(ErrorCode::AlreadyExists,
                        std::format("{}: entity {} is there twice", where, entity.id.uuid().toString()));
        }
    }

    // Pass 2: every entity first, so references between them resolve whatever their order.
    Scene::Scene::Registry& entities = scene.registry();
    std::vector<entt::entity> created;
    created.reserve(read.size());
    for (const ReadEntity& entity : read)
    {
        Result<entt::entity> made = scene.createWithId(entity.id, entity.name.value_or(std::string{}));
        MEOW2_ASSERT(made.has_value(), "IDs were checked in pass 1");
        created.push_back(*made);
    }
    report.entities = created.size();

    // Pass 3: components.
    std::vector<entt::entity> holdersOnly; // old files: entities that only held an Environment
    for (std::size_t i = 0; i < read.size(); ++i)
    {
        const entt::entity entity = created[i];
        const std::string idText = read[i].id.uuid().toString();
        if (read[i].link)
        {
            entities.emplace<Scene::PrefabLink>(entity, *read[i].link);
        }
        if (read[i].missing)
        {
            entities.emplace<Scene::MissingPrefab>(entity, std::move(*read[i].missing));
        }
        for (auto& [name, version, table] : read[i].components)
        {
            const Scene::ComponentDesc* desc = registry.find(name);
            if (desc == nullptr || version > desc->version)
            {
                if (desc != nullptr)
                {
                    report.warnings.push_back(std::format(
                        "{}: entity {}: {} is version {}, newer than this build's {}; kept unchanged but not used",
                        where, idText, name, version, desc->version));
                }
                entities.get_or_emplace<Scene::UnknownComponents>(entity).components.push_back(
                    {.name = name, .version = version, .fields = std::move(table)});
                ++report.unknown;
                continue;
            }
            if (version < desc->version)
            {
                if (Result<void> migrated = Scene::migrate(*desc, table, version, desc->version); !migrated)
                {
                    report.warnings.push_back(std::format("{}: entity {}: {}; kept unchanged but not used", where,
                                                          idText, migrated.error().message));
                    entities.get_or_emplace<Scene::UnknownComponents>(entity).components.push_back(
                        {.name = name, .version = version, .fields = std::move(table)});
                    ++report.unknown;
                    continue;
                }
                ++report.migrated;
            }
            if (desc->setting)
            {
                // A file from before Environment became a scene setting kept it on an entity: it becomes the
                // setting (unless the file has the setting too), and the entity goes if it held nothing else.
                if (name == "Environment" && !readEnvironment)
                {
                    Scene::Environment environment;
                    std::vector<std::string> ignored;
                    static_cast<void>(Scene::fromFieldTable(*desc, &environment, table, scene, ignored));
                    readEnvironment = environment;
                }
                if (read[i].components.size() == 1)
                {
                    holdersOnly.push_back(entity);
                }
                continue;
            }
            void* component = desc->getOrEmplace(entities, entity);
            std::vector<std::string> fieldWarnings;
            if (Result<void> set = Scene::fromFieldTable(*desc, component, table, scene, fieldWarnings); !set)
            {
                fieldWarnings.push_back(set.error().message + "; the rest of the component keeps its defaults");
            }
            for (std::string& warning : fieldWarnings)
            {
                report.warnings.push_back(std::format("{}: entity {}: {}", where, idText, std::move(warning)));
            }
        }
    }

    // Pass 4: parents. A parent must exist and have a transform, and following parents must never come back to the
    // entity (a cycle would hang the hierarchy's depth walk): anything else is dropped with a warning.
    for (const entt::entity entity : created)
    {
        Scene::Parent* parent = entities.try_get<Scene::Parent>(entity);
        if (parent == nullptr)
        {
            continue;
        }
        std::string problem;
        if (!entities.all_of<Scene::LocalTransform>(entity))
        {
            problem = "has a Parent but no LocalTransform";
        }
        else if (parent->entity == entt::null)
        {
            problem = "has a Parent that names no entity";
        }
        else if (!entities.all_of<Scene::LocalTransform>(parent->entity))
        {
            problem = "has a parent without a LocalTransform";
        }
        else
        {
            std::set<entt::entity> visited{entity};
            for (entt::entity up = parent->entity; up != entt::null;)
            {
                if (!visited.insert(up).second)
                {
                    problem = "is its own ancestor";
                    break;
                }
                const Scene::Parent* next = entities.try_get<Scene::Parent>(up);
                up = next != nullptr ? next->entity : entt::null;
            }
        }
        if (!problem.empty())
        {
            report.warnings.push_back(std::format("{}: entity {} {}; its parent is dropped", where,
                                                  scene.idOf(entity).uuid().toString(), problem));
            entities.remove<Scene::Parent>(entity);
        }
    }
    for (const entt::entity entity : created)
    {
        if (entities.all_of<Scene::LocalTransform>(entity))
        {
            hierarchy.attach(entity);
        }
    }
    if (readEnvironment)
    {
        Scene::setEnvironment(scene, *readEnvironment);
    }
    for (const auto& [desc, values] : readSettings)
    {
        std::vector<std::string> fieldWarnings;
        if (Result<void> set = Scene::fromFieldTable(*desc, desc->settingOf(scene), values, scene, fieldWarnings); !set)
        {
            fieldWarnings.push_back(set.error().message);
        }
        for (std::string& warning : fieldWarnings)
        {
            report.warnings.push_back(std::format("{}: settings.{}: {}", where, desc->name, std::move(warning)));
        }
    }
    for (const entt::entity holder : holdersOnly)
    {
        scene.destroy(holder); // an old file's "Environment" entity: its sun is the scene setting now
        --report.entities;
    }
    return report;
}

Result<void> saveScene(FileSystem::FileSystem& files, std::string_view path, const Scene::Scene& scene,
                       const Scene::ComponentRegistry& registry, const SceneWriteOptions& options)
{
    Result<std::string> text = writeScene(scene, registry, options);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    return files.writeText(path, *text);
}

Result<SceneReadReport> loadScene(FileSystem::FileSystem& files, std::string_view path, Scene::Scene& scene,
                                  Scene::TransformHierarchy& hierarchy, const Scene::ComponentRegistry& registry,
                                  PrefabLibrary* prefabs)
{
    Result<std::string> text = files.readText(path);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    return readScene(*text, scene, hierarchy, registry, path, prefabs);
}
} // namespace Meow2::Assets
