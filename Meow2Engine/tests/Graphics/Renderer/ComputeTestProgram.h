#pragma once

/// @file
/// @brief Compiles a compute program from text for the GPU tests, the way a project's are.

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Shader/ComputeProgram.h>
#include <Meow2/Assets/Shader/ShaderAsset.h>
#include <Meow2/Assets/Shader/ShaderCooker.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Effects/ComputeScene.h>
#include <Meow2/Graphics/Shader/ShaderCompiler.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>

namespace Meow2::Renderer
{
/// @brief A project folder of its own, deleted with it. Not thread-safe.
class ComputeTestProject
{
public:
    /// @brief Mounts an empty project.
    ComputeTestProject(FileSystem::FileSystem& files, Assets::AssetManager& assets, Jobs::JobSystem& jobs,
                       Log::Logger& log)
        : m_files(files)
        , m_assets(assets)
        , m_jobs(jobs)
        , m_log(log)
        , m_directory(std::filesystem::temp_directory_path() /
                      std::format("meow2_swarm_{}", std::chrono::steady_clock::now().time_since_epoch().count()))
    {
        std::filesystem::create_directories(m_directory / "game");
        std::filesystem::create_directories(m_directory / "cache");
        using FileSystem::MountAccess;
        EXPECT_TRUE(m_files.mountDirectory("game", m_directory / "game", MountAccess::ReadWrite));
        EXPECT_TRUE(m_files.mountDirectory(Assets::c_projectCacheMount, m_directory / "cache", MountAccess::ReadWrite));
    }

    ~ComputeTestProject()
    {
        std::error_code error;
        std::filesystem::remove_all(m_directory, error);
    }

    ComputeTestProject(const ComputeTestProject&) = delete;
    ComputeTestProject& operator=(const ComputeTestProject&) = delete;

    /// @brief Compiles `<name>.m2compute` with its `<name>.hlsl`; a failed test and an empty source if it can't be.
    [[nodiscard]] Effects::ComputeSource compile(const std::string& name, std::string_view program,
                                                 std::string_view hlsl)
    {
        const std::string path = std::format("game/{}.m2compute", name);
        EXPECT_TRUE(m_files.writeText(path, std::format("version = 1\nshader = \"{}.hlsl\"\n{}", name, program)));
        EXPECT_TRUE(m_files.writeText(std::format("game/{}.hlsl", name), hlsl));
        const Result<AssetId> id = m_assets.importSource(path);
        const Result<Shader::ShaderCompiler> compiler = Shader::ShaderCompiler::create(m_files);
        if (!id || !compiler)
        {
            ADD_FAILURE() << (id ? compiler.error().message : id.error().message);
            return {};
        }
        Assets::ShaderCooker cooker{m_files, *compiler, m_jobs, m_log};
        const Result<Assets::ShaderCookResult> cooked = cooker.cook(*m_assets.find(*id), {});
        if (!cooked)
        {
            ADD_FAILURE() << cooked.error().message;
            return {};
        }
        const Result<Assets::AssetHandle<Assets::ShaderAsset>> loaded = m_assets.load<Assets::ShaderAsset>(*id);
        if (!loaded || !loaded->get()->program())
        {
            ADD_FAILURE() << "the cooked shader can't be loaded";
            return {};
        }
        const std::shared_ptr<const Assets::ShaderAsset> shader = loaded->get();
        return {.program = std::shared_ptr<const Assets::ComputeProgram>(shader, &*shader->program()),
                .shader = shader};
    }

private:
    FileSystem::FileSystem& m_files;
    Assets::AssetManager& m_assets;
    Jobs::JobSystem& m_jobs;
    Log::Logger& m_log;
    std::filesystem::path m_directory;
};
} // namespace Meow2::Renderer
