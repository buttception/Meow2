/// @file
/// @brief ShaderHotReload: file-time polling, and the reload job.

#include <Meow2/Assets/Shader/ShaderAsset.h>
#include <Meow2/Assets/Shader/ShaderCooker.h>
#include <Meow2/Assets/Shader/ShaderHotReload.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Profiling/Profile.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <algorithm>
#include <utility>

namespace Meow2::Assets
{
ShaderHotReload::ShaderHotReload(const ShaderHotReloadDeps& deps)
    : m_deps(deps)
{
}

ShaderHotReload::~ShaderHotReload() = default;

std::filesystem::file_time_type ShaderHotReload::fileTime(const std::string& path) const
{
    const Result<std::filesystem::path> native = m_deps.assets.files().nativePath(path);
    if (!native)
    {
        return {};
    }
    std::error_code error;
    const std::filesystem::file_time_type time = std::filesystem::last_write_time(*native, error);
    return error ? std::filesystem::file_time_type{} : time; // a deleted file counts as a change too
}

ShaderHotReload::FileTimes ShaderHotReload::namedTimes(const AssetRecord& record) const
{
    FileTimes times{{record.sourcePath, fileTime(record.sourcePath)}, {record.metaPath, fileTime(record.metaPath)}};
    for (const std::string& file : m_deps.cooker.namedIncludes(record))
    {
        times.emplace_back(file, fileTime(file));
    }
    return times;
}

ShaderHotReload::FileTimes ShaderHotReload::timesOf(const std::vector<std::string>& includes,
                                                    const FileTimes& before) const
{
    FileTimes times{before[0], before[1]}; // the source and its .meta
    for (const std::string& file : includes)
    {
        const auto known = std::ranges::find(before, file, &FileTimes::value_type::first);
        times.emplace_back(file, known != before.end() ? known->second : fileTime(file));
    }
    return times;
}

void ShaderHotReload::setFiles(WatchedShader& shader, const FileTimes& includes)
{
    std::vector<std::string> files;
    std::vector<std::filesystem::file_time_type> times;
    for (const auto& [file, time] : includes)
    {
        // A file watched already keeps the time it was last cooked with: it may have been edited during that cook.
        const auto known = std::ranges::find(shader.files, file);
        files.push_back(file);
        times.push_back(
            known != shader.files.end() ? shader.times[static_cast<std::size_t>(known - shader.files.begin())] : time);
    }
    shader.files = std::move(files);
    shader.times = std::move(times);
}

Result<void> ShaderHotReload::watch(AssetId id)
{
    const std::optional<AssetRecord> record = m_deps.assets.find(id);
    if (!record)
    {
        return fail(ErrorCode::NotFound, id.uuid().toString());
    }
    const FileTimes before = namedTimes(*record);
    const Result<ShaderCookResult> cooked = m_deps.cooker.cook(*record, {});
    if (!cooked)
    {
        return Unexpected<Error>{cooked.error()};
    }
    WatchedShader shader{*record, {}, {}};
    setFiles(shader, timesOf(cooked->includes, before));
    m_shaders.insert_or_assign(id, std::move(shader));
    return {};
}

void ShaderHotReload::watchLater(AssetId id)
{
    const std::optional<AssetRecord> record = m_deps.assets.find(id);
    if (!record || m_shaders.contains(id))
    {
        return;
    }
    // No file has the time it starts with, so the next poll() sees a change.
    WatchedShader shader{*record, {record->sourcePath}, {std::filesystem::file_time_type::max()}};
    m_shaders.emplace(id, std::move(shader));
}

void ShaderHotReload::forget(AssetId id)
{
    m_shaders.erase(id);
}

Result<void> ShaderHotReload::watchAll()
{
    for (const AssetRecord& record : m_deps.assets.records())
    {
        Result<void> watched = watch(record.id);
        if (!watched)
        {
            return watched;
        }
    }
    return {};
}

std::size_t ShaderHotReload::poll()
{
    MEOW2_PROFILE_ZONE();
    if (!m_job.done())
    {
        return 0;
    }
    {
        // The includes the last reload found: a shader may have gained or lost some.
        const std::scoped_lock lock{m_mutex};
        for (const auto& [id, includes] : m_newIncludes)
        {
            const auto watched = m_shaders.find(id);
            if (watched != m_shaders.end())
            {
                setFiles(watched->second, includes);
            }
        }
        m_newIncludes.clear();
    }

    std::vector<AssetRecord> changed;
    for (auto& [id, shader] : m_shaders)
    {
        bool isChanged = false;
        for (std::size_t i = 0; i < shader.files.size(); ++i)
        {
            const std::filesystem::file_time_type time = fileTime(shader.files[i]);
            if (time != shader.times[i])
            {
                shader.times[i] = time;
                isChanged = true;
            }
        }
        if (isChanged)
        {
            changed.push_back(shader.record);
        }
    }
    if (!changed.empty())
    {
        m_job = m_deps.jobs.run([this, changed] { reload(changed); });
    }
    return changed.size();
}

void ShaderHotReload::reload(const std::vector<AssetRecord>& changed)
{
    MEOW2_PROFILE_ZONE();
    for (const AssetRecord& record : changed)
    {
        FileTimes before = namedTimes(record);
        Result<ShaderCookResult> cooked = m_deps.cooker.cook(record, {});
        if (!cooked)
        {
            {
                const std::scoped_lock lock{m_mutex};
                m_newIncludes.insert_or_assign(record.id, std::move(before));
            }
            MEOW2_LOG_ERROR(m_deps.log, "Hot reload: {}", cooked.error().message);
            m_deps.events.enqueue(ShaderReloadFailed{record.id, cooked.error().message});
            continue;
        }
        FileTimes read = timesOf(cooked->includes, before);
        {
            const std::scoped_lock lock{m_mutex};
            m_newIncludes.insert_or_assign(record.id, std::move(read));
        }
        const Result<void> reloaded = m_deps.assets.reload<ShaderAsset>(record.id);
        if (!reloaded)
        {
            MEOW2_LOG_ERROR(m_deps.log, "Hot reload: {}", reloaded.error().message);
            m_deps.events.enqueue(ShaderReloadFailed{record.id, reloaded.error().message});
            continue;
        }
        m_deps.events.enqueue(ShaderReloaded{record.id});
    }
}

void ShaderHotReload::wait()
{
    m_deps.jobs.wait(m_job);
}
} // namespace Meow2::Assets
