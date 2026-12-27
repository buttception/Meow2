/// @file
/// @brief AssetManager: `.meta` sidecars and the tables of known and loaded assets.

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <toml++/toml.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <sstream>

namespace Meow2::Assets
{
namespace
{
constexpr std::string_view c_metaExtension = ".meta";

/// @brief Reads the `id` key of a `.meta` file.
Result<AssetId> readMetaId(std::string_view text, const std::string& metaPath)
{
    toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", metaPath, parsed.error().description()));
    }
    const std::optional<std::string_view> idText = parsed.table()["id"].value<std::string_view>();
    if (!idText)
    {
        return fail(ErrorCode::ParseError, std::format("{}: no id", metaPath));
    }
    Result<Uuid> uuid = Uuid::parse(*idText);
    if (!uuid)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", metaPath, uuid.error().message));
    }
    Result<AssetId> id = AssetId::fromUuid(*uuid);
    if (!id)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", metaPath, id.error().message));
    }
    return id;
}

/// @brief Reads a list of IDs from a model's `.meta`, up to the first entry that isn't one.
std::vector<AssetId> readMetaIds(const toml::table& table, std::string_view key)
{
    std::vector<AssetId> ids;
    if (const toml::array* list = table[key].as_array())
    {
        for (const toml::node& entry : *list)
        {
            const std::optional<std::string_view> text = entry.value<std::string_view>();
            if (!text)
            {
                break; // indices after a broken entry would shift, so stop there; meshIds() refills the rest
            }
            Result<Uuid> uuid = Uuid::parse(*text);
            if (!uuid)
            {
                break;
            }
            Result<AssetId> id = AssetId::fromUuid(*uuid);
            if (!id)
            {
                break; // indices after a broken entry would shift, so stop there; meshIds() refills the rest
            }
            ids.push_back(*id);
        }
    }
    return ids;
}

/// @brief Reads `animationNames`, one per animation; missing ones are empty.
std::vector<std::string> readMetaAnimationNames(const toml::table& table, std::size_t count)
{
    std::vector<std::string> names;
    if (const toml::array* list = table["animationNames"].as_array())
    {
        for (const toml::node& entry : *list)
        {
            names.emplace_back(entry.value_or(std::string_view{}));
        }
    }
    names.resize(count);
    return names;
}

/// @brief Puts events in order of time, and by name where they share one, so files are the same whoever wrote them.
void sortEvents(std::vector<AnimationEventMark>& events)
{
    std::ranges::sort(events, [](const AnimationEventMark& a, const AnimationEventMark& b)
                      { return a.time != b.time ? a.time < b.time : a.name < b.name; });
}

/// @brief Reads `[animationEvents]`: for each animation's ID a list of `{ name = "step", time = 0.4 }`.
std::vector<std::pair<AssetId, std::vector<AnimationEventMark>>> readMetaAnimationEvents(const toml::table& table)
{
    std::vector<std::pair<AssetId, std::vector<AnimationEventMark>>> out;
    const toml::table* byId = table["animationEvents"].as_table();
    if (byId == nullptr)
    {
        return out;
    }
    for (const auto& [key, value] : *byId)
    {
        const Result<Uuid> uuid = Uuid::parse(key.str());
        const Result<AssetId> id = uuid ? AssetId::fromUuid(*uuid) : Result<AssetId>{Unexpected<Error>{uuid.error()}};
        const toml::array* list = value.as_array();
        if (!id || list == nullptr)
        {
            continue;
        }
        std::vector<AnimationEventMark> events;
        for (const toml::node& entry : *list)
        {
            const toml::table* mark = entry.as_table();
            const std::optional<double> time =
                mark != nullptr ? (*mark)["time"].value<double>() : std::optional<double>{};
            if (time && std::isfinite(*time))
            {
                events.push_back({.time = static_cast<float>(*time), .name = (*mark)["name"].value_or(std::string{})});
            }
        }
        sortEvents(events);
        out.emplace_back(*id, std::move(events));
    }
    return out;
}

/// @brief Reads and parses a `.meta` file.
Result<toml::table> readMetaTable(const FileSystem::FileSystem& files, const std::string& metaPath)
{
    Result<std::string> text = files.readText(metaPath);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    toml::parse_result parsed = toml::parse(*text);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", metaPath, parsed.error().description()));
    }
    return std::move(parsed.table());
}

/// @brief Writes a `.meta` file. toml++ uses its own (sorted) layout, which for a model's is the same every time.
Result<void> writeMetaTable(FileSystem::FileSystem& files, const std::string& metaPath, const toml::table& table)
{
    std::ostringstream out;
    out << table << '\n';
    return files.writeText(metaPath, out.str());
}

toml::array idList(const std::vector<AssetId>& ids)
{
    toml::array list;
    for (const AssetId id : ids)
    {
        list.push_back(id.uuid().toString());
    }
    return list;
}
} // namespace

AssetManager::AssetManager(FileSystem::FileSystem& files, UuidGenerator& ids, Log::Logger& log)
    : m_files(files)
    , m_ids(ids)
    , m_log(log)
{
}

Result<std::size_t> AssetManager::scan(std::string_view folder)
{
    Result<std::size_t> count = scanFolder(std::string{folder});
    if (count)
    {
        MEOW2_LOG_INFO(m_log, "Assets: {} in {}", *count, folder);
    }
    return count;
}

Result<std::size_t> AssetManager::scanFolder(const std::string& folder)
{
    Result<std::vector<FileSystem::DirectoryEntry>> entries = m_files.list(folder);
    if (!entries)
    {
        return Unexpected<Error>{entries.error()};
    }
    std::size_t count = 0;
    for (const FileSystem::DirectoryEntry& entry : *entries)
    {
        const std::string path = std::format("{}/{}", folder, entry.name);
        if (entry.isDirectory)
        {
            Result<std::size_t> nested = scanFolder(path);
            if (!nested)
            {
                return nested;
            }
            count += *nested;
        }
        else if (path.ends_with(c_metaExtension))
        {
            Result<void> registered = registerMeta(path);
            if (!registered)
            {
                return Unexpected<Error>{registered.error()};
            }
            ++count;
        }
    }
    return count;
}

Result<void> AssetManager::registerMeta(const std::string& metaPath)
{
    Result<std::string> text = m_files.readText(metaPath);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    Result<AssetId> id = readMetaId(*text, metaPath);
    if (!id)
    {
        return Unexpected<Error>{id.error()};
    }
    AssetRecord record{*id, metaPath.substr(0, metaPath.size() - c_metaExtension.size()), metaPath};
    std::vector<AssetId> meshes;
    std::vector<AssetId> animations;
    std::vector<std::string> animationNames;
    std::vector<std::pair<AssetId, std::vector<AnimationEventMark>>> animationEvents;
    if (toml::parse_result parsed = toml::parse(*text))
    {
        meshes = readMetaIds(parsed.table(), "meshes");
        animations = readMetaIds(parsed.table(), "animations");
        animationNames = readMetaAnimationNames(parsed.table(), animations.size());
        animationEvents = readMetaAnimationEvents(parsed.table());
    }

    const std::unique_lock lock{m_mutex};
    const auto existing = m_records.find(*id);
    // Same path: a rescan. Another path whose .meta still exists: a copied file. Otherwise the asset was moved.
    if (existing != m_records.end() && existing->second.metaPath != metaPath &&
        m_files.exists(existing->second.metaPath))
    {
        return fail(ErrorCode::AlreadyExists,
                    std::format("{} and {} have the same ID", existing->second.metaPath, metaPath));
    }
    // A file deleted and made again under its old name is another asset with an ID of its own. The old record would
    // answer for its path, and whatever is saved next would refer to an ID no file has.
    std::erase_if(m_records,
                  [&](const auto& entry) { return entry.second.metaPath == metaPath && entry.first != *id; });
    m_records.insert_or_assign(*id, std::move(record));
    for (std::size_t i = 0; i < meshes.size(); ++i)
    {
        m_subAssets.insert_or_assign(meshes[i], SubAssetRecord{.owner = *id, .index = i});
    }
    for (std::size_t i = 0; i < animations.size(); ++i)
    {
        m_subAssets.insert_or_assign(
            animations[i],
            SubAssetRecord{.owner = *id, .index = i, .kind = SubAssetKind::Animation, .name = animationNames[i]});
        m_animationEvents.erase(animations[i]); // maybe taken out of the file since
    }
    for (auto& [animation, events] : animationEvents)
    {
        m_animationEvents.insert_or_assign(animation, std::move(events));
    }
    return {};
}

Result<AssetId> AssetManager::importSource(std::string_view sourcePath)
{
    if (!m_files.exists(sourcePath))
    {
        return fail(ErrorCode::NotFound, std::string{sourcePath});
    }
    const std::string metaPath = std::format("{}{}", sourcePath, c_metaExtension);
    if (!m_files.exists(metaPath))
    {
        const AssetId id = m_ids.next<IdKind::Asset>();
        Result<void> written = m_files.writeText(metaPath, std::format("id = \"{}\"\n", id.uuid()));
        if (!written)
        {
            return Unexpected<Error>{written.error()};
        }
    }
    Result<void> registered = registerMeta(metaPath);
    if (!registered)
    {
        return Unexpected<Error>{registered.error()};
    }
    const std::optional<AssetId> id = findBySource(sourcePath);
    MEOW2_ASSERT(id.has_value(), "just registered");
    return *id;
}

std::optional<AssetRecord> AssetManager::find(AssetId id) const
{
    const std::shared_lock lock{m_mutex};
    const auto found = m_records.find(id);
    if (found == m_records.end())
    {
        return std::nullopt;
    }
    return found->second;
}

std::optional<AssetId> AssetManager::findBySource(std::string_view sourcePath) const
{
    const std::shared_lock lock{m_mutex};
    for (const auto& [id, record] : m_records)
    {
        if (record.sourcePath == sourcePath)
        {
            return id;
        }
    }
    return std::nullopt;
}

std::vector<AssetRecord> AssetManager::records() const
{
    const std::shared_lock lock{m_mutex};
    std::vector<AssetRecord> result;
    result.reserve(m_records.size());
    for (const auto& [id, record] : m_records)
    {
        result.push_back(record);
    }
    return result;
}

Result<std::vector<AssetId>> AssetManager::meshIds(AssetId model, std::size_t count)
{
    const std::optional<AssetRecord> record = find(model);
    if (!record)
    {
        return fail(ErrorCode::NotFound, std::format("no asset {}", model.uuid().toString()));
    }
    Result<toml::table> table = readMetaTable(m_files, record->metaPath);
    if (!table)
    {
        return Unexpected<Error>{table.error()};
    }
    std::vector<AssetId> meshes = readMetaIds(*table, "meshes");
    if (meshes.size() < count)
    {
        while (meshes.size() < count)
        {
            meshes.push_back(m_ids.next<IdKind::Asset>());
        }
        table->insert_or_assign("meshes", idList(meshes)); // the other keys stay
        if (Result<void> written = writeMetaTable(m_files, record->metaPath, *table); !written)
        {
            return Unexpected<Error>{written.error()};
        }
    }
    {
        const std::unique_lock lock{m_mutex};
        for (std::size_t i = 0; i < meshes.size(); ++i)
        {
            m_subAssets.insert_or_assign(meshes[i], SubAssetRecord{.owner = model, .index = i});
        }
    }
    // A model that lost meshes keeps the extra IDs in its .meta, so they come back if the meshes do.
    meshes.resize(count);
    return meshes;
}

Result<std::vector<AssetId>> AssetManager::animationIds(AssetId model, std::span<const std::string> names)
{
    const std::optional<AssetRecord> record = find(model);
    if (!record)
    {
        return fail(ErrorCode::NotFound, std::format("no asset {}", model.uuid().toString()));
    }
    Result<toml::table> table = readMetaTable(m_files, record->metaPath);
    if (!table)
    {
        return Unexpected<Error>{table.error()};
    }
    const std::vector<AssetId> oldIds = readMetaIds(*table, "animations");
    const std::vector<std::string> oldNames = readMetaAnimationNames(*table, oldIds.size());
    std::vector<std::optional<AssetId>> found(names.size());
    std::vector<bool> taken(oldIds.size(), false);
    // The same name first, wherever it is; then whatever was in the same place, if nothing else claimed it.
    for (std::size_t i = 0; i < names.size(); ++i)
    {
        for (std::size_t old = 0; old < oldIds.size() && !found[i]; ++old)
        {
            if (!taken[old] && oldNames[old] == names[i])
            {
                found[i] = oldIds[old];
                taken[old] = true;
            }
        }
    }
    std::vector<AssetId> ids;
    std::vector<std::string> allNames{names.begin(), names.end()};
    for (std::size_t i = 0; i < names.size(); ++i)
    {
        if (!found[i] && i < oldIds.size() && !taken[i])
        {
            found[i] = oldIds[i];
            taken[i] = true;
        }
        ids.push_back(found[i] ? *found[i] : m_ids.next<IdKind::Asset>());
    }
    // Animations the model lost keep their IDs at the end, so they come back if the animations do.
    for (std::size_t old = 0; old < oldIds.size(); ++old)
    {
        if (!taken[old])
        {
            ids.push_back(oldIds[old]);
            allNames.push_back(oldNames[old]);
        }
    }
    if (ids != oldIds || allNames != oldNames)
    {
        table->insert_or_assign("animations", idList(ids));
        toml::array list;
        for (const std::string& name : allNames)
        {
            list.push_back(name);
        }
        table->insert_or_assign("animationNames", std::move(list));
        if (Result<void> written = writeMetaTable(m_files, record->metaPath, *table); !written)
        {
            return Unexpected<Error>{written.error()};
        }
    }
    {
        const std::unique_lock lock{m_mutex};
        for (std::size_t i = 0; i < ids.size(); ++i)
        {
            m_subAssets.insert_or_assign(
                ids[i],
                SubAssetRecord{.owner = model, .index = i, .kind = SubAssetKind::Animation, .name = allNames[i]});
        }
    }
    ids.resize(names.size());
    return ids;
}

std::vector<AnimationEventMark> AssetManager::animationEvents(AssetId animation) const
{
    const std::shared_lock lock{m_mutex};
    const auto found = m_animationEvents.find(animation);
    return found == m_animationEvents.end() ? std::vector<AnimationEventMark>{} : found->second;
}

Result<void> AssetManager::setAnimationEvents(AssetId animation, std::vector<AnimationEventMark> events)
{
    const std::optional<SubAssetRecord> sub = findSubAsset(animation);
    const std::optional<AssetRecord> record =
        sub && sub->kind == SubAssetKind::Animation ? find(sub->owner) : std::nullopt;
    if (!record)
    {
        return fail(ErrorCode::NotFound, std::format("no animation {}", animation.uuid().toString()));
    }
    Result<toml::table> table = readMetaTable(m_files, record->metaPath);
    if (!table)
    {
        return Unexpected<Error>{table.error()};
    }
    sortEvents(events);
    toml::table byId;
    if (const toml::table* old = (*table)["animationEvents"].as_table())
    {
        byId = *old;
    }
    const std::string key = animation.uuid().toString();
    byId.erase(key);
    if (!events.empty())
    {
        toml::array list;
        for (const AnimationEventMark& event : events)
        {
            // Rounded to 0.1 ms: a float written as a double would have a long tail of digits.
            list.push_back(
                toml::table{{"time", std::round(static_cast<double>(event.time) * 1e4) / 1e4}, {"name", event.name}});
        }
        byId.insert_or_assign(key, std::move(list));
    }
    table->erase("animationEvents");
    if (!byId.empty())
    {
        table->insert_or_assign("animationEvents", std::move(byId));
    }
    if (Result<void> written = writeMetaTable(m_files, record->metaPath, *table); !written)
    {
        return written;
    }
    const std::unique_lock lock{m_mutex};
    m_animationEvents.insert_or_assign(animation, std::move(events));
    return {};
}

std::vector<std::pair<AssetId, SubAssetRecord>> AssetManager::subAssets(SubAssetKind kind) const
{
    const std::shared_lock lock{m_mutex};
    std::vector<std::pair<AssetId, SubAssetRecord>> result;
    for (const auto& [id, record] : m_subAssets)
    {
        if (record.kind == kind)
        {
            result.emplace_back(id, record);
        }
    }
    return result;
}

std::optional<SubAssetRecord> AssetManager::findSubAsset(AssetId id) const
{
    const std::shared_lock lock{m_mutex};
    const auto found = m_subAssets.find(id);
    if (found == m_subAssets.end())
    {
        return std::nullopt;
    }
    return found->second;
}

std::shared_ptr<void> AssetManager::findSlot(AssetId id, const void* type) const
{
    const std::shared_lock lock{m_mutex};
    const auto found = m_loaded.find(id);
    if (found == m_loaded.end())
    {
        return nullptr;
    }
    MEOW2_ASSERT(found->second.type == type, "an asset is always loaded as the same type");
    return found->second.slot;
}

std::shared_ptr<void> AssetManager::insertSlot(AssetId id, const void* type, std::shared_ptr<void> slot)
{
    const std::unique_lock lock{m_mutex};
    // If another thread finished loading the same asset first, its slot wins and ours is dropped.
    const auto [entry, inserted] = m_loaded.try_emplace(id, LoadedAsset{type, std::move(slot)});
    MEOW2_ASSERT(entry->second.type == type, "an asset is always loaded as the same type");
    return entry->second.slot;
}
} // namespace Meow2::Assets
