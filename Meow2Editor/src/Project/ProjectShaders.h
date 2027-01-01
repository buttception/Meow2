#pragma once

/// @file
/// @brief ProjectShaders: compiles the open project's own compute shaders (`.m2compute`) while it's edited.

#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace Meow2::Assets
{
class AssetManager;
class ShaderCooker;
class ShaderHotReload;
} // namespace Meow2::Assets

namespace Meow2::FileSystem
{
class FileSystem;
} // namespace Meow2::FileSystem

namespace Meow2::Jobs
{
class JobSystem;
} // namespace Meow2::Jobs

namespace Meow2::Shader
{
class ShaderCompiler;
} // namespace Meow2::Shader

namespace Meow2::Editor
{
/// @brief What ProjectShaders works with. Plain data; everything must outlive it.
struct ProjectShadersDeps
{
    FileSystem::FileSystem& files; ///< Where the cache is mounted.
    Assets::AssetManager& assets;  ///< The project's files, and who holds the compiled shaders.
    Jobs::JobSystem& jobs;         ///< Runs the compiler away from the GUI thread.
    Events::EventBus& events;      ///< Says what was compiled.
    Log::Logger& log;              ///< Compile errors, for the Console.
};

/// @brief What's known about a compute shader's last compile. Plain data.
struct ComputeCompileState
{
    bool done = false;   ///< It was compiled at least once since the project was opened.
    std::string error{}; ///< The compiler's messages (`path:line:column: error: ...`); "" when it compiled.
};

/// @brief Compiles the project's `.m2compute` files when it's opened and whenever they, their `.hlsl` or what that
///        includes are saved. What doesn't compile keeps its last working version.
///
/// The results go into a `.meow2` folder in the project, which git ignores (it holds a `.gitignore` of its own) and
/// which can be deleted at any time.
/// @par Thread safety
/// Not thread-safe; the GUI thread. The compiler runs on jobs.
class ProjectShaders
{
public:
    /// @brief Loads the compiler.
    /// @param deps What it works with.
    explicit ProjectShaders(const ProjectShadersDeps& deps);

    /// @brief Waits for a compile in progress.
    ~ProjectShaders();

    ProjectShaders(const ProjectShaders&) = delete;            ///< Not copyable: owns a compiler.
    ProjectShaders& operator=(const ProjectShaders&) = delete; ///< Not copyable: owns a compiler.

    /// @brief Turns to another project: its shaders are compiled from the next poll() on.
    /// @param folder The project's folder on disk.
    /// @param mount  The name it's mounted under.
    void openProject(const std::filesystem::path& folder, const std::string& mount);

    /// @brief Looks for new and changed files twice a second, and starts compiling them. Call it every frame.
    void poll();

    /// @brief Looks for changes now and waits until everything is compiled, for commands that report errors.
    void compileNow();

    /// @brief How a program's last compile went.
    /// @param program The `.m2compute` asset.
    /// @return The state; `done` is false for one that wasn't compiled yet.
    [[nodiscard]] ComputeCompileState state(AssetId program) const;

    /// @brief Why nothing can be compiled.
    /// @return "" when it can; otherwise e.g. that this build has no compiler.
    [[nodiscard]] const std::string& unavailable() const
    {
        return m_unavailable;
    }

    /// @brief The compiler for packing the project.
    /// @return It; null when there's none.
    [[nodiscard]] Assets::ShaderCooker* cooker()
    {
        return m_cooker.get();
    }

private:
    /// @brief Starts watching what wasn't yet, and compiling what changed.
    /// @return How many are being compiled.
    std::size_t look();

    ProjectShadersDeps m_deps;
    std::string m_unavailable;
    std::string m_mount;
    std::unique_ptr<Shader::ShaderCompiler> m_compiler;
    std::unique_ptr<Assets::ShaderCooker> m_cooker;
    std::unordered_set<AssetId> m_watched;
    std::unordered_map<AssetId, ComputeCompileState> m_states;
    std::chrono::steady_clock::time_point m_lastLook;
#if MEOW2_SHADER_TOOLS
    std::unique_ptr<Assets::ShaderHotReload> m_reload; ///< After what its job uses, so it finishes first.
#endif
    Events::Subscription m_onReloaded; ///< Last: gone before what the handlers use.
    Events::Subscription m_onFailed;
};
} // namespace Meow2::Editor
