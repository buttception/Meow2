/// @file
/// @brief NebulaScene: a scene's nebulas from frame to frame: their drift, their lightning, and what it strikes.
/// @see docs/wiki/Nebulas.md

#pragma once

#include <Meow2/Effects/EffectScene.h>
#include <Meow2/Effects/Nebula.h>
#include <Meow2/Effects/NebulaField.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace Meow2::Jobs
{
class JobSystem;
} // namespace Meow2::Jobs

namespace Meow2::Effects
{
/// @brief A flash of lightning as the light it gives. Plain data.
struct NebulaFlash
{
    std::uint64_t key = 0;  ///< Names it while it lasts.
    Math::Vec3 position{};  ///< Where, world space.
    Math::Color color{};    ///< Linear colour.
    float intensity = 0.0F; ///< Multiplies the colour: the brightness one metre away.
    float range = 0.0F;     ///< Metres it reaches.
};

/// @brief Something was struck. Plain data.
struct LightningStrike
{
    entt::entity target = entt::null; ///< What.
    entt::entity nebula = entt::null; ///< By whose lightning.
    Math::Vec3 point{};               ///< Where, world space.
    float strength = 0.0F;            ///< Nebula::strikeStrength.
};

/// @brief Keeps a scene's nebulas: places them, moves their billows, and makes their lightning.
///
/// Call update() once a frame, after the transforms. While editing, billows drift but only a selected nebula flashes,
/// and nothing is struck. The chances come from a generator with a fixed start, so the same game run with the same
/// steps has the same storms.
/// @par Thread safety
/// Not thread-safe; the main thread.
class NebulaScene
{
public:
    /// @brief Knows no nebulas yet; the noise is made when the first one comes.
    /// @param jobs Helps make the noise; null: the calling thread alone. Must outlive this.
    explicit NebulaScene(Jobs::JobSystem* jobs = nullptr)
        : m_jobs(jobs)
    {
    }

    /// @brief Moves everything on.
    /// @param scene  The scene, its world transforms up to date.
    /// @param update How long it's been, and whether the game runs. In a 2D scene nothing happens.
    void update(Scene::Scene& scene, const EffectUpdate& update);

    /// @brief The nebulas, as of the last update().
    /// @return Them all, in no particular order.
    [[nodiscard]] std::span<const NebulaVolume> volumes() const
    {
        return m_volumes;
    }

    /// @brief The noise they're made of.
    /// @return It; null while there has been no nebula.
    [[nodiscard]] const NebulaNoise* noise() const
    {
        return m_noise.get();
    }

    /// @brief The light of the lightning, as of the last update().
    /// @return One or two per streak.
    [[nodiscard]] std::span<const NebulaFlash> flashes() const
    {
        return m_flashes;
    }

    /// @brief What the last update() struck.
    /// @return The strikes; empty while not playing.
    [[nodiscard]] std::span<const LightningStrike> strikes() const
    {
        return m_strikes;
    }

    /// @brief Adds the streaks to what's drawn.
    /// @param frame [in,out] Gets a ribbon per streak and branch.
    void addStreaks(EffectFrame& frame) const;

    /// @brief How thick the clouds are at a point.
    /// @param point Where, world space.
    /// @return 0 (clear) to 1 (the thickest parts), of the thickest nebula there.
    [[nodiscard]] float density(const Math::Vec3& point) const;

    /// @brief How much of the light from one point reaches another: whether one is hidden from the other.
    /// @param from One point, world space.
    /// @param to   The other.
    /// @return 1 (clear) to 0 (nothing gets through).
    [[nodiscard]] float visibility(const Math::Vec3& from, const Math::Vec3& to) const;

    /// @brief Strikes something at the next update(), whatever the chances and with or without a LightningTarget.
    /// @param scene  The scene.
    /// @param target What; must have a WorldTransform.
    /// @return False if it isn't within the outline of a nebula, whose lightning needn't be on.
    bool strike(const Scene::Scene& scene, entt::entity target);

    /// @brief Forgets everything but the noise: another scene.
    void clear();

private:
    /// @brief A line of lightning: the streak itself or a branch.
    struct Line
    {
        std::vector<Math::Vec3> points; ///< From its start to its end.
        float share = 1.0F;             ///< How bright and wide, of the streak's.
        bool branch = false;            ///< Not the streak itself.
    };

    /// @brief A streak.
    struct Bolt
    {
        std::uint64_t key = 0;            ///< NebulaFlash::key.
        std::vector<Line> lines;          ///< The streak first.
        double age = 0.0;                 ///< Seconds.
        float life = 0.4F;                ///< How long it lasts.
        std::array<float, 2> again{};     ///< When it lights up again, as shares of its life.
        float length = 0.0F;              ///< From end to end.
        Math::Color color{};              ///< Linear, brightness included.
        entt::entity target = entt::null; ///< What it struck: its end follows that.
        Math::Vec3 struckAt{};            ///< Where that was.
    };

    /// @brief One nebula's memory.
    struct State
    {
        std::uint64_t key = 0;   ///< NebulaVolume::key.
        double time = 0.0;       ///< How long its billows have moved.
        Math::Random random{0};  ///< Decides its lightning.
        std::vector<Bolt> bolts; ///< What flashes now.
        bool seen = false;       ///< Still there (this update).
    };

    void addBolt(State& state, const Nebula& settings, const Math::Vec3& from, const Math::Vec3& to,
                 entt::entity target);
    void flash(State& state, const Nebula& settings, const NebulaVolume& volume);
    void strikeTarget(State& state, const Nebula& settings, entt::entity nebula, entt::entity target,
                      const Math::Vec3& at);
    static void moveBolts(const Scene::Scene& scene, State& state, float seconds);
    void light(const State& state, const NebulaVolume& volume);

    Jobs::JobSystem* m_jobs;
    std::unique_ptr<const NebulaNoise> m_noise;
    std::unordered_map<entt::entity, State> m_states;
    std::vector<NebulaVolume> m_volumes;
    std::vector<NebulaFlash> m_flashes;
    std::vector<LightningStrike> m_strikes;
    std::vector<entt::entity> m_wanted; ///< strike() calls since the last update.
    std::uint64_t m_nextKey = 1;        ///< Goes on after clear(), as EffectScene's.
};
} // namespace Meow2::Effects
