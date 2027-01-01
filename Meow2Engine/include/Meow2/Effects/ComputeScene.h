#pragma once

/// @file
/// @brief ComputeEffect, which runs one of the project's compute shaders, and ComputeScene, which keeps the values and
///        results of all of them.
/// @see docs/wiki/ComputeShaders.md

#include <Meow2/Assets/Shader/ComputeProgram.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>

#include <entt/entity/entity.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace Meow2::Assets
{
class ShaderAsset;
}

namespace Meow2::Effects
{
/// @brief Component: runs a `.m2compute` program on the GPU every frame while the game plays. If the program draws a
///        buffer, the entity's MeshRenderer is drawn once per element instead of once. Plain data.
struct ComputeEffect
{
    AssetId program{};                 ///< The `.m2compute` asset.
    bool playing = true;               ///< Off: it stands still, and is still drawn.
    std::vector<std::string> values{}; ///< Its values for this entity: `name=1, 2, 3`, one per name; others keep the
                                       ///< program's defaults.
    float boundsRadius = 100.0F;       ///< Metres around the entity that hold everything drawn, for its shadows.
};

/// @brief A program as it's loaded now. Plain data.
struct ComputeSource
{
    std::shared_ptr<const Assets::ComputeProgram> program; ///< What its file says; null when it couldn't be loaded.
    std::shared_ptr<const Assets::ShaderAsset> shader;     ///< Its bytecode, from the same cook.
};

/// @brief Finds a program; returns an empty source when there's none.
using ComputeLookup = std::function<ComputeSource(AssetId)>;

/// @brief Numbers a script puts into a program's buffer. Plain data.
struct ComputeWrite
{
    std::uint64_t number = 0;         ///< Counts up, per entity: later ones win, and each is used once.
    std::uint32_t buffer = 0;         ///< Which, in ComputeProgram::buffers.
    std::uint32_t word = 0;           ///< Where, in 32-bit words from the buffer's start.
    std::vector<std::uint32_t> words; ///< What, as the shader has it.
};

/// @brief One entity's program in a frame. Plain data.
struct ComputeRun
{
    std::uint64_t key = 0;            ///< The entity's, never used for another one.
    std::uint32_t starts = 0;         ///< Another number when it starts from the beginning.
    entt::entity entity{entt::null};  ///< Whose it is.
    ComputeSource source;             ///< What to run.
    double time = 0.0;                ///< Seconds it has run.
    Math::Vec3 origin{};              ///< Where the entity is.
    float boundsRadius = 0.0F;        ///< ComputeEffect::boundsRadius.
    std::vector<std::byte> values;    ///< The values as the shader has them, after the inputs every program has.
    std::vector<ComputeWrite> writes; ///< What scripts wrote that no ComputeResult has confirmed yet, by number.
};

/// @brief What a buffer scripts may read held a few frames ago, or which of their writes are in. Plain data.
struct ComputeResult
{
    std::uint64_t key = 0;            ///< ComputeRun::key.
    std::uint32_t starts = 0;         ///< ComputeRun::starts when it was written.
    double time = 0.0;                ///< ComputeRun::time when it was written.
    std::string buffer;               ///< The buffer's name; empty when this is only about writes.
    std::vector<std::uint32_t> words; ///< Its contents.
    std::uint64_t written = 0;        ///< Writes up to this number are in their buffers; 0: says nothing.
};

/// @brief What ComputeScene::update() needs to know. Plain data.
struct ComputeUpdate
{
    float seconds = 0.0F; ///< Since the last update; 0 while paused.
    bool playing = false; ///< Whether the game runs. While editing nothing does.
};

/// @brief Decides what the scene's ComputeEffects run with: their time, and their values from the component and from
///        scripts. It knows no renderer: runs() is handed to one (Renderer::ComputePass), which hands results back.
/// @par Thread safety
/// Not thread-safe: use it from the thread that owns the scene.
class ComputeScene
{
public:
    /// @brief An empty one.
    /// @param lookup Finds programs, called in update() and when a script sets or reads something.
    explicit ComputeScene(ComputeLookup lookup);

    /// @brief Lets time pass and fills runs().
    /// @param scene  The scene, with its transforms up to date; always the same one until clear().
    /// @param update The time and the mode.
    void update(Scene::Scene& scene, const ComputeUpdate& update);

    /// @brief What to run since the last update().
    /// @return One per entity with a program that could be loaded; none while editing.
    [[nodiscard]] std::span<const ComputeRun> runs() const
    {
        return m_runs;
    }

    /// @brief Takes what the renderer read back. Results from before a restart are left out.
    /// @param results ComputePass::takeResults().
    void setResults(std::span<const ComputeResult> results);

    /// @brief Sets a value for an entity until the game stops, in place of the component's.
    /// @param scene   The scene.
    /// @param entity  The entity.
    /// @param name    The value's name.
    /// @param numbers As many numbers as it has.
    /// @return Nothing, or what's wrong: no ComputeEffect, no such value, or numbers that don't fit.
    [[nodiscard]] Result<void> setValue(const Scene::Scene& scene, entt::entity entity, std::string_view name,
                                        std::span<const double> numbers);

    /// @brief What a buffer held a few frames ago.
    /// @param scene  The scene.
    /// @param entity The entity.
    /// @param name   The buffer's name; its `read` must be set.
    /// @return Its numbers, none until the first have arrived; or what's wrong.
    [[nodiscard]] Result<std::vector<double>> read(const Scene::Scene& scene, entt::entity entity,
                                                   std::string_view name) const;

    /// @brief How old what read() returns is: how long the program has run since.
    /// @param scene  The scene.
    /// @param entity The entity.
    /// @param name   The buffer's name; its `read` must be set.
    /// @return Seconds, nothing until the first numbers have arrived; or what's wrong.
    [[nodiscard]] Result<std::optional<double>> age(const Scene::Scene& scene, entt::entity entity,
                                                    std::string_view name) const;

    /// @brief Puts numbers into an element of a buffer, before the next frame's steps (after its `once` steps). Kept
    ///        until the renderer has done it, so none is lost when a frame isn't drawn.
    /// @param scene   The scene.
    /// @param entity  The entity.
    /// @param name    The buffer's name; its `write` must be set.
    /// @param element Which element, from 0 as in the shader.
    /// @param numbers One or more, inside the element; the element's others stay as they are.
    /// @param first   Where in the element they start, in numbers from 0.
    /// @return Nothing, or what's wrong: no such buffer, or numbers that don't fit, or too many waiting.
    [[nodiscard]] Result<void> write(const Scene::Scene& scene, entt::entity entity, std::string_view name,
                                     std::int64_t element, std::span<const double> numbers, std::int64_t first = 0);

    /// @brief Starts an entity's program from the beginning, its buffers empty. Values set by scripts stay; what they
    ///        wrote and isn't in yet doesn't.
    /// @param scene  The scene.
    /// @param entity The entity.
    /// @return Whether it has one.
    bool restart(const Scene::Scene& scene, entt::entity entity);

    /// @brief Forgets everything: call it when the scene is replaced, and when the game starts or stops.
    void clear();

private:
    /// @brief What came back from a buffer. Plain data.
    struct Read
    {
        double time = 0.0;                ///< ComputeResult::time.
        std::vector<std::uint32_t> words; ///< ComputeResult::words.
    };
    /// @brief Buffer, first word and count: a write to the same place replaces the one waiting.
    using WritePlace = std::tuple<std::uint32_t, std::uint32_t, std::size_t>;

    /// @brief An entity's progress. Plain data.
    struct State
    {
        std::uint64_t key = 0;                                       ///< ComputeRun::key.
        std::uint32_t starts = 0;                                    ///< ComputeRun::starts.
        AssetId program{};                                           ///< The program it runs.
        double time = 0.0;                                           ///< ComputeRun::time.
        std::unordered_map<std::string, std::vector<double>> values; ///< setValue().
        std::unordered_map<std::string, Read> results;               ///< setResults().
        std::map<WritePlace, ComputeWrite> writes;                   ///< write(), until they're in.
        std::size_t waiting = 0;                                     ///< Numbers in `writes`.
        std::uint64_t nextWrite = 1;                                 ///< ComputeWrite::number.
        bool seen = false;                                           ///< Its entity still has the component.
    };

    [[nodiscard]] State& stateOf(entt::entity entity, AssetId program);
    [[nodiscard]] static Result<std::uint32_t> bufferOf(const ComputeSource& source, std::string_view name);
    [[nodiscard]] Result<ComputeSource> sourceOf(const Scene::Scene& scene, entt::entity entity) const;

    ComputeLookup m_lookup;
    std::unordered_map<entt::entity, State> m_states;
    std::vector<ComputeRun> m_runs;
    std::uint64_t m_nextKey = 1; ///< Goes on after clear(), so a renderer never takes a new one for an old one.
};

/// @brief A program's values as the shader has them, after the inputs every program has.
/// @param program The program.
/// @param effect  The component: entries that don't fit are left out, as if they weren't there.
/// @param set     Values set by scripts, which win.
/// @return The bytes: 4 per number, in the file's order.
[[nodiscard]] std::vector<std::byte> packComputeValues(const Assets::ComputeProgram& program,
                                                       const ComputeEffect& effect,
                                                       const std::unordered_map<std::string, std::vector<double>>& set);

/// @brief Registers ComputeEffect with a component registry, for scene files, the Inspector and MCP.
/// @param registry The registry.
void registerComputeComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Effects
