/// @file
/// @brief ProjectShaders implementation (see ProjectShaders.h).

#include "Project/ProjectShaders.h"

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Shader/ComputeProgram.h>
#include <Meow2/Assets/Shader/ShaderCooker.h>
#include <Meow2/Assets/Shader/ShaderHotReload.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Graphics/Shader/ShaderCompiler.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <format>
#include <optional>
#include <system_error>
#include <utility>

namespace Meow2::Editor
{
namespace
{
constexpr auto c_lookInterval = std::chrono::milliseconds{500};
constexpr const char* c_cacheFolder = ".meow2";
} // namespace

ProjectShaders::ProjectShaders(const ProjectShadersDeps& deps)
    : m_deps(deps)
{
#if MEOW2_SHADER_TOOLS
    Result<Shader::ShaderCompiler> compiler = Shader::ShaderCompiler::create(m_deps.files);
    if (!compiler)
    {
        m_unavailable = std::format("the shader compiler can't be used: {}", compiler.error().message);
        MEOW2_LOG_WARN(m_deps.log, "Compute shaders won't be compiled: {}", compiler.error());
        return;
    }
    m_compiler = std::make_unique<Shader::ShaderCompiler>(std::move(*compiler));
    m_cooker = std::make_unique<Assets::ShaderCooker>(m_deps.files, *m_compiler, m_deps.jobs, m_deps.log);
    m_reload = std::make_unique<Assets::ShaderHotReload>(Assets::ShaderHotReloadDeps{
        .assets = m_deps.assets, .cooker = *m_cooker, .jobs = m_deps.jobs, .events = m_deps.events, .log = m_deps.log});
    m_onReloaded = m_deps.events.subscribe<Assets::ShaderReloaded>(
        [this](const Assets::ShaderReloaded& event)
        {
            if (m_watched.contains(event.id)) // not a shader of the project before
            {
                m_states[event.id] = {.done = true};
            }
        });
    m_onFailed = m_deps.events.subscribe<Assets::ShaderReloadFailed>(
        [this](const Assets::ShaderReloadFailed& event)
        {
            if (m_watched.contains(event.id))
            {
                m_states[event.id] = {.done = true, .error = event.message};
            }
        });
#else
    m_unavailable = "this build has no shader compiler (MEOW2_SHADER_TOOLS=OFF)";
#endif
}

ProjectShaders::~ProjectShaders() = default;

void ProjectShaders::openProject(const std::filesystem::path& folder, const std::string& mount)
{
#if MEOW2_SHADER_TOOLS
    if (m_reload)
    {
        m_reload->wait(); // it writes into the old project's cache
        for (const AssetId id : m_watched)
        {
            m_reload->forget(id);
        }
    }
#endif
    m_watched.clear();
    m_states.clear();
    m_lastLook = {};
    m_mount = mount;
    m_deps.files.unmount(Assets::c_projectCacheMount);
    const std::filesystem::path cache = folder / c_cacheFolder;
    std::error_code error;
    std::filesystem::create_directories(cache, error);
    Result<void> mounted =
        error ? Result<void>{fail(ErrorCode::IoError, error.message())}
              : m_deps.files.mountDirectory(Assets::c_projectCacheMount, cache, FileSystem::MountAccess::ReadWrite);
    if (mounted)
    {
        // Everything in it can be made again, so it keeps itself out of the game's repository.
        const std::string ignore = std::format("{}/.gitignore", Assets::c_projectCacheMount);
        mounted = m_deps.files.exists(ignore) ? Result<void>{} : m_deps.files.writeText(ignore, "*\n");
    }
    if (!mounted)
    {
        MEOW2_LOG_WARN(m_deps.log, "Compute shaders can't be kept in {}: {}", cache.string(), mounted.error());
    }
}

std::size_t ProjectShaders::look()
{
    m_lastLook = std::chrono::steady_clock::now();
#if MEOW2_SHADER_TOOLS
    if (!m_reload || m_mount.empty())
    {
        return 0;
    }
    const std::string prefix = m_mount + "/";
    for (const Assets::AssetRecord& record : m_deps.assets.records())
    {
        if (record.sourcePath.ends_with(Assets::c_computeExtension) && record.sourcePath.starts_with(prefix) &&
            m_watched.insert(record.id).second)
        {
            m_reload->watchLater(record.id);
        }
    }
    return m_reload->poll();
#else
    return 0;
#endif
}

void ProjectShaders::poll()
{
    if (std::chrono::steady_clock::now() - m_lastLook >= c_lookInterval)
    {
        look();
    }
}

void ProjectShaders::compileNow()
{
#if MEOW2_SHADER_TOOLS
    if (!m_reload)
    {
        return;
    }
    // One may be running already, started before the change this is asked for.
    m_reload->wait();
    look();
    m_reload->wait();
    m_deps.events.dispatchQueued(); // the results come as events
#endif
}

ComputeCompileState ProjectShaders::state(AssetId program) const
{
    const auto found = m_states.find(program);
    return found == m_states.end() ? ComputeCompileState{} : found->second;
}
} // namespace Meow2::Editor
