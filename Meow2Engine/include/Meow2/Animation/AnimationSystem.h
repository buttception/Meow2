/// @file
/// @brief Plays a scene's Animators and finds where the joints of its skinned meshes are.
/// @see docs/wiki/Animation.md

#pragma once

#include <Meow2/Animation/AnimationComponents.h>
#include <Meow2/Animation/AnimationLibrary.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace Meow2::Animation
{
/// @brief How AnimationSystem::play() plays an animation. Plain data.
struct PlayOptions
{
    std::optional<float> fade{}; ///< Seconds to fade to it; empty: Animator::fade as it is.
    bool loop = true;            ///< Start again at the end.
    float speed = 1.0F;          ///< As Animator::speed; a negative one starts at the end.
    bool restart = false;        ///< Start again when it's already playing; otherwise it just goes on.
    bool returnToBlend = true;   ///< As Animator::returnToBlend.
};

/// @brief What an AnimationEvent tells of.
enum class AnimationEventKind : std::uint8_t
{
    Mark, ///< A named moment of the animation passed (Assets::AnimationEventMark).
    End   ///< An animation that doesn't loop reached its end.
};

/// @brief Something that happened in an animation during the last AnimationSystem::update(). Plain data.
struct AnimationEvent
{
    entt::entity entity = entt::null;                   ///< The Animator's entity.
    AssetId animation{};                                ///< The animation.
    AnimationEventKind kind = AnimationEventKind::Mark; ///< What happened.
    std::string name{};                                 ///< The mark's name; at an end the animation's.
};

/// @brief Moves the entities of one scene by its Animators, and turns joints into matrices for its SkinnedMeshes.
///
/// - **update()** (each frame of a running game) advances every Animator and writes the animated parts of its nodes'
///   local transforms and morph weights. Parts an animation doesn't move are left alone.
/// - **Fades:** each Animator keeps what it played before as layers under the newest, which fades in over them, so a
///   change in the middle of a fade starts from the pose shown. Among mixed animations, one that doesn't move a part
///   counts with the part's rest pose. An AnimationBlend is one layer.
/// - **Events** of the newest layer (in a blend, of its heaviest animation) are in events() until the next update().
/// - **setPreview()** shows an animation at one moment without changing what the scene saves.
/// - **jointMatrices()** (after TransformHierarchy::update(), also while editing) reads the joints' world transforms,
///   whoever moved them.
/// - **Names:** both find entities by walking the model's node tree and the scene's side by side (see Animator). The
///   result is kept until an entity in it is destroyed or gets another parent. A node without an entity stays at rest
///   relative to its parent.
/// @par Thread safety
/// Not thread-safe: the scene's owner thread.
/// @par Lifetime
/// The scene, the hierarchy and the library must outlive it.
class AnimationSystem
{
public:
    /// @brief Makes one for a scene.
    /// @param scene     The scene.
    /// @param hierarchy Its transforms.
    /// @param library   The animations and rigs.
    AnimationSystem(Scene::Scene& scene, Scene::TransformHierarchy& hierarchy, const AnimationLibrary& library);

    /// @brief Advances the Animators and poses their entities.
    /// @param seconds Since the last call.
    void update(float seconds);

    /// @brief Plays an animation on an Animator, by setting its fields. One that already plays goes on from where it
    /// is,
    ///        so this may be called every frame.
    /// @param entity    An entity with an Animator.
    /// @param animation The animation.
    /// @param options   How.
    void play(entt::entity entity, AssetId animation, const PlayOptions& options);

    /// @brief Ends the animation of an Animator: fades to its AnimationBlend, or without one stops in the pose shown.
    /// @param entity An entity with an Animator.
    /// @param fade   Seconds; empty: Animator::fade as it is.
    void stop(entt::entity entity, std::optional<float> fade);

    /// @brief The model whose animations an Animator plays, to find them by name.
    /// @param entity An entity.
    /// @return The rig of its animation or its blend's, or of the last one it played; null when there's none.
    [[nodiscard]] std::shared_ptr<const Rig> rigOf(entt::entity entity) const;

    /// @brief What happened in the last update().
    /// @return The events, in the order the Animators were updated and each one's by time; valid until the next one.
    [[nodiscard]] std::span<const AnimationEvent> events() const
    {
        return m_events;
    }

    /// @brief Shows an animation at one moment, for the editor: applyPreview() then poses the entities below `entity`.
    ///        Only what TransformHierarchy derives changes, never a LocalTransform or a component.
    /// @param entity    The animated model's root, usually with an Animator; null ends the preview.
    /// @param animation The animation.
    /// @param time      Seconds from its start.
    void setPreview(entt::entity entity, AssetId animation, float time);

    /// @brief Writes the preview's world transforms. Call after every TransformHierarchy::update().
    void applyPreview();

    /// @brief A skinned mesh's morph weights: the preview's if it has some, else the component's.
    /// @param entity  The entity.
    /// @param skinned Its component.
    /// @return The weights; valid until the preview or the component changes.
    [[nodiscard]] std::span<const float> weightsOf(entt::entity entity, const SkinnedMesh& skinned) const;

    /// @brief The matrices that take a skinned mesh's vertices from the file's space to the world.
    /// @param skinned The entity's component.
    /// @param rig     Its mesh's rig (AnimationLibrary::rigOfMesh()).
    /// @param out     Gets one matrix per joint of the skin; cleared when `skinned.skin` isn't one of the rig's.
    void jointMatrices(const SkinnedMesh& skinned, const std::shared_ptr<const Rig>& rig, std::vector<Math::Mat4>& out);

private:
    /// @brief Which entity each node of a rig is, below one root. Plain data.
    struct Binding
    {
        std::shared_ptr<const Rig> rig;
        entt::entity root = entt::null;
        std::vector<entt::entity> entities; ///< One per node; null where there's none.
        std::vector<entt::entity> parents;  ///< Each one's parent when it was found.
        bool complete = false;              ///< Every node has an entity.
        std::size_t entityCount = 0;        ///< The scene's when nodes were last looked for.
    };

    /// @brief One animation, or the entity's AnimationBlend, playing on an Animator. Plain data.
    struct Layer
    {
        AssetId animation;                ///< Invalid: the blend.
        std::shared_ptr<const Clip> clip; ///< Null for the blend.
        float time = 0.0F;                ///< Seconds; of a blend the fraction of its length, 0..1.
        float speed = 1.0F;               ///< Animator::speed; kept when a newer layer comes.
        bool loop = true;                 ///< Animator::loop.
        bool playing = true;              ///< Animator::playing.
        float fade = 0.0F;                ///< Seconds it takes to cover the layers below.
        float faded = 0.0F;               ///< How many have passed.
    };

    /// @brief What an Animator is doing. Plain data.
    struct State
    {
        std::vector<Layer> layers;          ///< Oldest first; the last is the Animator's own.
        bool restart = false;               ///< play() asked for a new start of the same animation.
        float writtenTime = 0.0F;           ///< Animator::time as update() left it, to notice when others set it.
        std::optional<float> blendValue;    ///< AnimationBlend::value, smoothed.
        float posedValue = 0.0F;            ///< `blendValue` when last posed.
        float blendSpeed = 1.0F;            ///< Animator::speed to go back to with the blend.
        bool posed = false;                 ///< The pose shown is up to date but for time.
        std::shared_ptr<const Rig> lastRig; ///< rigOf() while nothing else tells.
    };

    /// @brief One animation at one moment, and how much of it is in the mix. Plain data.
    struct Source
    {
        std::shared_ptr<const Clip> clip;
        float time = 0.0F;
        float weight = 0.0F; ///< 0: only names what must go back to rest.
    };

    /// @brief One entity's mixed pose. Plain data.
    struct Mixed
    {
        entt::entity entity = entt::null;
        float weight = 0.0F;         ///< Of all sources that know the entity.
        Math::Vec3 position{};       ///< Weighted sum.
        Math::Vec4 rotation{};       ///< Weighted sum of quaternions on one side.
        Math::Vec3 scale{};          ///< Weighted sum.
        std::vector<float> morphs{}; ///< Weighted sums.
        std::array<bool, 4> moved{}; ///< By AnimationPath: some source animates it.
    };

    /// @brief The binding of a rig below a root, made or refreshed if needed.
    const Binding& bind(const std::shared_ptr<const Rig>& rig, entt::entity root);
    [[nodiscard]] bool isCurrent(const Binding& binding) const;
    void findEntities(Binding& binding) const;
    void pose(const Clip& clip, float time, const Binding& binding);
    /// @brief Brings an Animator's layers up to its fields: a new one when what it plays changed.
    /// @return Whether it's a new one.
    bool followFields(const Animator& animator, const AnimationBlend* blend, State& state);
    /// @brief Moves an Animator's layers on in time, and notes the events passed.
    void advance(entt::entity entity, Animator& animator, const AnimationBlend* blend, State& state, float seconds,
                 bool started);
    /// @brief Adds a layer's animations to m_sources, at `weight` together.
    void addSources(const Layer& layer, const AnimationBlend* blend, const State& state, float weight);
    /// @brief Poses the entities below `root` by m_sources, mixed.
    void poseMixed(entt::entity root);
    /// @brief The mix of an entity, made when it has none yet.
    Mixed& mixedOf(entt::entity entity);
    /// @brief How long one round of a blend takes at a value, in seconds.
    [[nodiscard]] float blendLength(const AnimationBlend& blend, float value) const;
    /// @brief Notes the marks an animation passes between two unwrapped times.
    void passMarks(entt::entity entity, AssetId animation, const Clip& clip, float from, float to, bool loop,
                   bool first);
    /// @brief Drops what belongs to entities that are gone.
    void forgetGone();

    Scene::Scene& m_scene;
    Scene::TransformHierarchy& m_hierarchy;
    const AnimationLibrary& m_library;
    std::unordered_map<entt::entity, std::vector<Binding>> m_bindings;     ///< By root; usually one rig each.
    std::unordered_map<entt::entity, State> m_states;                      ///< By Animator.
    std::vector<AnimationEvent> m_events;                                  ///< events().
    std::vector<Source> m_sources;                                         ///< Reused by update().
    std::vector<Mixed> m_mixed;                                            ///< Reused by poseMixed().
    std::unordered_map<entt::entity, std::size_t> m_mixedOf;               ///< Entity → its place in m_mixed.
    std::vector<Math::Transform> m_locals;                                 ///< Reused by poseMixed().
    std::vector<std::array<bool, 4>> m_moved;                              ///< Reused by poseMixed().
    entt::entity m_previewRoot = entt::null;                               ///< setPreview().
    AssetId m_previewAnimation;                                            ///< setPreview().
    float m_previewTime = 0.0F;                                            ///< setPreview().
    std::unordered_map<entt::entity, std::vector<float>> m_previewWeights; ///< weightsOf(), while previewing.
    std::vector<Math::Mat4> m_nodeWorlds;                                  ///< Reused by jointMatrices().
};

/// @brief Gives the entities made from a model what it takes to bend and play it: a SkinnedMesh on each one whose mesh
///        has a skin or morph targets, and an Animator with the first animation on the root, when there is one.
/// @param scene        The scene.
/// @param model        The model.
/// @param entities     One entity per `model.nodes`, in order (Renderer::instantiateModel()).
/// @param root         The entity the model's root nodes are children of; null: none, so no Animator is made.
/// @param animationIds One ID per `model.animations`; may be empty.
void addModelAnimation(Scene::Scene& scene, const Assets::ImportedModel& model, std::span<const entt::entity> entities,
                       entt::entity root, std::span<const AssetId> animationIds);
} // namespace Meow2::Animation
