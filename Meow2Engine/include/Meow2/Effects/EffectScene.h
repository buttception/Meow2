/// @file
/// @brief EffectScene: runs a scene's particle emitters, trails and beams on the CPU side, and says what to draw.
/// @see docs/wiki/Effects.md

#pragma once

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Effects/EffectComponents.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <deque>
#include <span>
#include <unordered_map>
#include <vector>

namespace Meow2::Effects
{
/// @brief One emitter's particles for this frame: how many were ever made, which may still live, and how they behave.
///        Plain data; every number is finite and in range.
///
/// Particles are numbered from 0 in the order they're made. The renderer keeps them in a ring, so `firstAlive` to
/// `spawned` is all it needs to know. It remembers how many it has made and when, and catches up after frames it
/// didn't draw.
struct ParticleBatch
{
    std::uint64_t key = 0;        ///< Names the emitter while it lives; never used again.
    std::uint64_t spawned = 0;    ///< How many it has made so far.
    std::uint64_t firstAlive = 0; ///< The oldest that may still live; `spawned` when none does.
    std::uint32_t added = 0;      ///< How many of them this update made.
    std::uint32_t burst = 0;      ///< How many of the last ones were made at once at the end of this update.
    double time = 0.0;            ///< The emitter's own clock, seconds; it only goes forward.
    Math::Mat4 now{};             ///< The entity's transform.
    Math::Mat4 before{};          ///< And at the last update, so particles made in between lie on the way.
    Math::Vec3 inherited{};       ///< Velocity they start with from the entity's movement, m/s.
    Math::Vec3 gravity{};         ///< Their acceleration, m/s², in the space they live in.
    float sizeScale = 1.0F;       ///< The entity's scale, for their sizes.
    bool twoD = false;            ///< They stay in the XY plane, and +Y is ahead.
    std::uint32_t texture = 0;    ///< The texture's bindless index, filled in by whoever loads textures; 0: none.
    ParticleEmitter settings{};   ///< Its settings, with nonsense replaced.
};

/// @brief A point of a ribbon. Plain data.
struct RibbonPoint
{
    Math::Vec3 position{}; ///< Where, in the world.
    float width = 0.0F;    ///< The ribbon's width here, metres.
    Math::Vec3 tangent{};  ///< The way it runs here, length 1.
    float along = 0.0F;    ///< The texture coordinate along it.
    Math::Color color{};   ///< Linear colour, brightness included; `a` is the opacity.
};

/// @brief A ribbon that turns to face the camera: a trail or a beam. Plain data.
struct Ribbon
{
    std::uint32_t firstPoint = 0;              ///< Its first point in EffectFrame::points.
    std::uint32_t pointCount = 0;              ///< How many; at least 2.
    EffectBlend blend = EffectBlend::Additive; ///< Added, or laid over.
    float softness = 0.0F;                     ///< Metres it fades over where it goes into something.
    AssetId textureId{};                       ///< Its picture; invalid: a soft-edged band.
    std::uint32_t texture = 0;                 ///< The texture's bindless index, filled in as in ParticleBatch.
};

/// @brief Everything there is to draw of a scene's effects. Plain data.
struct EffectFrame
{
    std::vector<ParticleBatch> emitters; ///< The emitters with particles.
    std::vector<Ribbon> ribbons;         ///< The trails and beams.
    std::vector<RibbonPoint> points;     ///< The ribbons' points.
};

/// @brief What EffectScene::update() needs to know. Plain data.
struct EffectUpdate
{
    float seconds = 0.0F;                     ///< Since the last update; 0 while paused.
    bool playing = false;                     ///< Whether the game runs. While editing, emitters that don't loop show
                                              ///< only when selected, again and again, and no component is changed.
    std::span<const entt::entity> selected{}; ///< While editing: the selected entities; those under them count too.
};

/// @brief Runs a scene's ParticleEmitters, Trails and Beams: when particles are made, where trails lead and how arcs
///        jump. It knows no renderer; frame() is handed to one (Renderer::EffectPass), which moves the particles.
///
/// Call update() once a frame, after the transforms. While the game runs, the particles and trail of an entity that's
/// destroyed stay until they die, so a missile's smoke doesn't vanish with it.
/// @par Thread safety
/// Not thread-safe: use it from the thread that owns the scene.
class EffectScene
{
public:
    /// @brief Advances everything and fills frame() and finished().
    /// @param scene  The scene; always the same one until clear().
    /// @param update The time and the mode.
    void update(Scene::Scene& scene, const EffectUpdate& update);

    /// @brief What to draw since the last update().
    /// @return It; the textures' bindless indices are for the caller to fill in.
    [[nodiscard]] EffectFrame& frame()
    {
        return m_frame;
    }

    /// @brief The entities whose `destroyWhenDone` came true in the last update(), for the caller to destroy with
    ///        those under them. Only while the game runs.
    /// @return Them.
    [[nodiscard]] std::span<const entt::entity> finished() const
    {
        return m_finished;
    }

    /// @brief Starts the effects of an entity and those under it from the beginning: emitters, trails and beams.
    /// @param scene  The scene.
    /// @param entity The entity.
    /// @return Whether there are any.
    bool play(Scene::Scene& scene, entt::entity entity);

    /// @brief Stops them: nothing new is made, and what's there lives out its time. Beams go at once.
    /// @param scene  The scene.
    /// @param entity The entity.
    /// @return Whether there are any.
    bool stop(Scene::Scene& scene, entt::entity entity);

    /// @brief Makes particles at the next update, whether the emitters play or not.
    /// @param scene  The scene.
    /// @param entity The entity; the emitters under it make as many each.
    /// @param count  How many.
    /// @return Whether there are any emitters.
    bool emitParticles(Scene::Scene& scene, entt::entity entity, std::uint32_t count);

    /// @brief Whether anything of an entity's effects, or of those under it, still shows or is being made.
    /// @param scene  The scene.
    /// @param entity The entity.
    /// @return Whether.
    [[nodiscard]] bool isPlaying(const Scene::Scene& scene, entt::entity entity) const;

    /// @brief Forgets everything: call it when the scene is replaced.
    void clear();

private:
    /// @brief Particles made up to a number are all dead after a time. Plain data.
    struct Expiry
    {
        double time = 0.0;         ///< On the emitter's clock.
        std::uint64_t spawned = 0; ///< The number.
    };

    /// @brief An emitter's progress. Plain data.
    struct EmitterState
    {
        std::uint64_t key = 0;        ///< ParticleBatch::key.
        double time = 0.0;            ///< ParticleBatch::time.
        double cycle = 0.0;           ///< Seconds into the current cycle.
        double owed = 0.0;            ///< Parts of a particle still to be made.
        std::uint64_t spawned = 0;    ///< ParticleBatch::spawned.
        std::uint64_t firstAlive = 0; ///< ParticleBatch::firstAlive.
        std::uint32_t requested = 0;  ///< emitParticles() calls since the last update.
        std::deque<Expiry> expiries;  ///< When the particles made so far are dead, oldest first.
        Math::Mat4 before{};          ///< The transform at the last update.
        bool placed = false;          ///< Whether `before` is set.
        bool started = false;         ///< Whether a cycle runs.
        bool wasOn = false;           ///< Whether it was on at the last update.
        bool restart = false;         ///< play() was called.
        bool ended = false;           ///< A cycle that doesn't loop is over, until it's started again.
        bool seen = false;            ///< Its entity still has the component (this update).
        ParticleBatch last{};         ///< The last batch, for when its entity is gone.
    };

    /// @brief A place the trail's entity was. Plain data.
    struct TrailPoint
    {
        Math::Vec3 position{}; ///< Where.
        double time = 0.0;     ///< When, on the trail's clock.
        double distance = 0.0; ///< Metres from the trail's first point.
    };

    /// @brief A trail's progress. Plain data.
    struct TrailState
    {
        double time = 0.0;                          ///< Its clock.
        std::vector<std::deque<TrailPoint>> strips; ///< Oldest first; the last one grows while `growing`.
        bool growing = false;                       ///< Whether the last strip still follows the entity.
        bool restart = false;                       ///< play() was called.
        bool seen = false;                          ///< As in EmitterState.
        Trail settings{};                           ///< The last settings.
        float scale = 1.0F;                         ///< The entity's scale, for the widths.
    };

    /// @brief A beam's progress. Plain data.
    struct BeamState
    {
        double time = 0.0;      ///< Its clock.
        std::uint64_t seed = 0; ///< Makes its path differ from the other beams'.
        bool seen = false;      ///< As in EmitterState.
    };

    void updateEmitters(Scene::Scene& scene, const EffectUpdate& update);
    void updateTrails(Scene::Scene& scene, const EffectUpdate& update);
    void updateBeams(Scene::Scene& scene, const EffectUpdate& update);
    void findFinished(Scene::Scene& scene);
    void advance(EmitterState& state, const ParticleEmitter& settings, const Math::Mat4& now, bool on, bool playing,
                 bool twoD, double seconds);
    void addTrail(const TrailState& state);

    std::unordered_map<entt::entity, EmitterState> m_emitters;
    std::unordered_map<entt::entity, TrailState> m_trails;
    std::unordered_map<entt::entity, BeamState> m_beams;
    EffectFrame m_frame;
    std::vector<entt::entity> m_finished;
    std::uint64_t m_nextKey = 1; ///< Goes on after clear(), so a renderer never takes a new emitter for an old one.
};
} // namespace Meow2::Effects
