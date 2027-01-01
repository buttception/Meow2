/// @file
/// @brief Tests for cooking a project's compute shaders: both backends, errors, changes, and broken ones being watched.

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Shader/ComputeProgram.h>
#include <Meow2/Assets/Shader/ShaderAsset.h>
#include <Meow2/Assets/Shader/ShaderCooker.h>
#include <Meow2/Assets/Shader/ShaderHotReload.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <format>
#include <memory_resource>
#include <optional>
#include <string>
#include <vector>

namespace Meow2::Assets
{
namespace
{
namespace fs = std::filesystem;

constexpr std::string_view c_program = R"(version = 1
shader = "Swarm.hlsl"
[[buffer]]
name = "points"
stride = 32
count = 100
[[buffer]]
name = "hits"
read = "uint"
[[value]]
name = "speed"
default = 2.0
[[step]]
entry = "csMove"
over = "points"
[draw]
buffer = "points"
)";

constexpr std::string_view c_shader = R"(#include "Speed.hlsli"
[numthreads(64, 1, 1)]
void csMove(uint3 id : SV_DispatchThreadID)
{
    Instance point_ = points.read<Instance>(id.x);
    point_.position += float3(0, 0, speedOf(inputs()) * inputs().deltaTime) + random(id.x, inputs().seed);
    points.write(id.x, point_);
    hits.add(0, 1);
}
)";

class ComputeCookTest : public ::testing::Test
{
protected:
    ComputeCookTest()
        : m_directory(fs::temp_directory_path() /
                      std::format("meow2_compute_{}_{}",
                                  ::testing::UnitTest::GetInstance()->current_test_info()->name(),
                                  std::chrono::steady_clock::now().time_since_epoch().count()))
        , m_logSystem({.appName = "Test", .directory = m_directory / "logs", .console = false})
        , m_log(m_logSystem.createLogger("Engine"))
        , m_events(*std::pmr::new_delete_resource())
        , m_files(m_log)
        , m_assets(m_files, m_ids, m_log)
    {
    }

    void SetUp() override
    {
        fs::create_directories(m_directory / "game");
        fs::create_directories(m_directory / "cache");
        using FileSystem::MountAccess;
        ASSERT_TRUE(m_files.mountDirectory("game", m_directory / "game", MountAccess::ReadWrite));
        ASSERT_TRUE(m_files.mountDirectory(c_projectCacheMount, m_directory / "cache", MountAccess::ReadWrite));
        Result<Shader::ShaderCompiler> compiler = Shader::ShaderCompiler::create(m_files);
        ASSERT_TRUE(compiler) << compiler.error().message;
        m_compiler.emplace(std::move(*compiler));
        m_cooker.emplace(m_files, *m_compiler, m_jobs, m_log);
        write("Swarm.m2compute", c_program);
        write("Swarm.hlsl", c_shader);
        write("Speed.hlsli", "float speedOf(Inputs given) { return given.speed; }\n");
        const Result<AssetId> id = m_assets.importSource("game/Swarm.m2compute");
        ASSERT_TRUE(id) << id.error().message;
        m_id = *id;
    }

    void TearDown() override
    {
        m_reload.reset();
        std::error_code error;
        fs::remove_all(m_directory / "game", error);
        fs::remove_all(m_directory / "cache", error);
    }

    /// @brief Writes a file with a clearly later time each time: file times are too coarse for edits within a test.
    void write(const std::string& name, std::string_view text)
    {
        ASSERT_TRUE(m_files.writeText(std::format("game/{}", name), text));
        const fs::path path = m_directory / "game" / name;
        fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds{++m_edits * 10});
    }

    Result<ShaderCookResult> cook()
    {
        return m_cooker->cook(*m_assets.find(m_id), {});
    }

    std::string failure()
    {
        const Result<ShaderCookResult> cooked = cook();
        return cooked ? "it compiled" : cooked.error().message;
    }

    static std::string replaced(std::string_view text, std::string_view from, std::string_view to)
    {
        std::string out{text};
        out.replace(out.find(from), from.size(), to);
        return out;
    }

    fs::path m_directory;
    Log::LogSystem m_logSystem;
    Log::Logger m_log;
    Jobs::JobSystem m_jobs{{.threadCount = 2}, m_log};
    Events::EventBus m_events;
    UuidGenerator m_ids;
    FileSystem::FileSystem m_files;
    AssetManager m_assets;
    std::optional<Shader::ShaderCompiler> m_compiler;
    std::optional<ShaderCooker> m_cooker;
    std::optional<ShaderHotReload> m_reload;
    AssetId m_id;
    int m_edits = 0;
};

TEST_F(ComputeCookTest, CompilesForBothBackends)
{
    const Result<ShaderCookResult> cooked = cook();
    ASSERT_TRUE(cooked) << cooked.error().message;
    EXPECT_EQ(cooked->compiled, defaultShaderTargets().size());
    EXPECT_TRUE(m_files.exists(projectShaderPath(m_id))); // in the project's cache, not among the engine's shaders
    const Result<AssetHandle<ShaderAsset>> shader = m_assets.load<ShaderAsset>(m_id);
    ASSERT_TRUE(shader) << shader.error().message;
    ASSERT_TRUE(shader->get()->program());
    EXPECT_EQ(*shader->get()->program(), parseComputeProgram(c_program, "").value());
    for (const Shader::ShaderTarget target : defaultShaderTargets())
    {
        EXPECT_TRUE(shader->get()->bytecode({}, "csMove", target));
    }
    const Result<std::array<std::uint32_t, 3>> size =
        computeGroupSize(shader->get()->bytecode({}, "csMove", Shader::ShaderTarget::Spirv).value());
    ASSERT_TRUE(size) << size.error().message;
    EXPECT_EQ(*size, (std::array<std::uint32_t, 3>{64, 1, 1}));
}

TEST_F(ComputeCookTest, ErrorsNameTheFileAndLine)
{
    write("Swarm.hlsl", replaced(c_shader, "hits.add(0, 1)", "misses.add(0, 1)"));
    std::string error = failure();
    EXPECT_NE(error.find("game/Swarm.hlsl:8:"), std::string::npos) << error; // its own line, whatever is in front of it
    EXPECT_NE(error.find("misses"), std::string::npos) << error;

    write("Swarm.hlsl", replaced(c_shader, "points.read<Instance>", "points.read<float3>"));
    error = failure();
    EXPECT_NE(error.find("the_struct_is_not_as_large_as_the_buffers_stride"), std::string::npos) << error;

    write("Swarm.hlsl", replaced(c_shader, "void csMove", "void csMoves"));
    EXPECT_NE(failure().find("entry point"), std::string::npos);

    write("Swarm.hlsl", replaced(c_shader, "numthreads(64, 1, 1)", "numthreads(8, 8, 1)"));
    EXPECT_NE(failure().find("csMove runs over a buffer"), std::string::npos) << failure();

    write("Swarm.hlsl", c_shader);
    write("Swarm.m2compute", replaced(c_program, "over = \"points\"", "over = \"dots\""));
    EXPECT_NE(failure().find("game/Swarm.m2compute:15: error: there's no buffer called \"dots\""), std::string::npos)
        << failure();
    EXPECT_FALSE(m_files.exists(projectShaderPath(m_id)));
}

TEST_F(ComputeCookTest, ChangedSourceCooksAgain)
{
    ASSERT_TRUE(cook());
    EXPECT_TRUE(cook().value().upToDate);
    write("Speed.hlsli", "float speedOf(Inputs given) { return given.speed * 2; }\n");
    EXPECT_FALSE(cook().value().upToDate);
    write("Swarm.hlsl", std::string{c_shader} + "// changed\n");
    EXPECT_FALSE(cook().value().upToDate);
    write("Swarm.m2compute", replaced(c_program, "default = 2.0", "default = 3.0"));
    EXPECT_FALSE(cook().value().upToDate);
    EXPECT_TRUE(cook().value().upToDate);
}

TEST_F(ComputeCookTest, BrokenOnesAreWatched)
{
    std::vector<std::string> errors;
    int reloads = 0;
    const Events::Subscription failed = m_events.subscribe<ShaderReloadFailed>(
        [&errors](const ShaderReloadFailed& event) { errors.push_back(event.message); });
    const Events::Subscription reloaded =
        m_events.subscribe<ShaderReloaded>([&reloads](const ShaderReloaded&) { ++reloads; });
    write("Speed.hlsli", "float speedOf(Inputs given) { return given.spede; }\n");
    m_reload.emplace(ShaderHotReloadDeps{m_assets, *m_cooker, m_jobs, m_events, m_log});
    const auto poll = [this]
    {
        const std::size_t count = m_reload->poll();
        m_reload->wait();
        m_events.dispatchQueued();
        return count;
    };
    m_reload->watchLater(m_id);
    m_reload->watchLater(m_id); // twice is once
    EXPECT_EQ(poll(), 1U);
    ASSERT_EQ(errors.size(), 1U);
    EXPECT_NE(errors[0].find("Speed.hlsli:1:"), std::string::npos) << errors[0];
    EXPECT_EQ(poll(), 0U); // nothing changed since

    // The mistake is in a file that only the broken shader's text names.
    write("Speed.hlsli", "float speedOf(Inputs given) { return given.speed; }\n");
    EXPECT_EQ(poll(), 1U);
    EXPECT_EQ(reloads, 1);
    EXPECT_TRUE(m_assets.load<ShaderAsset>(m_id));

    m_reload->forget(m_id);
    write("Speed.hlsli", "float speedOf(Inputs given) { return 1; }\n");
    EXPECT_EQ(poll(), 0U);
}
} // namespace
} // namespace Meow2::Assets
