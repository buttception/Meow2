/// @file
/// @brief AnimationSystem (AnimationSystem.h).

#include <Meow2/Animation/AnimationSystem.h>
#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Profiling/Profile.h>

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace Meow2::Animation
{
namespace
{
entt::entity parentOf(const Scene::Scene::Registry& registry, entt::entity entity)
{
    const auto* parent = registry.try_get<Scene::Parent>(entity);
    return parent != nullptr ? parent->entity : entt::entity{entt::null};
}

std::string_view nameOf(const Scene::Scene::Registry& registry, entt::entity entity)
{
    const auto* name = registry.try_get<Scene::NameComponent>(entity);
    return name != nullptr ? std::string_view{name->name} : std::string_view{};
}

/// @brief `time` moved by `step` within a clip: wrapped around when looping, else stopped at the end it runs into.
/// @param playing Cleared at that end.
float advanced(float time, float step, float duration, bool loop, bool& playing)
{
    const float moved = time + step;
    if (!std::isfinite(moved) || !(duration > 0.0F))
    {
        return 0.0F;
    }
    if (loop)
    {
        const float wrapped = std::fmod(moved, duration);
        return wrapped < 0.0F ? wrapped + duration : wrapped;
    }
    if ((step > 0.0F && moved >= duration) || (step < 0.0F && moved <= 0.0F))
    {
        playing = false;
    }
    return std::clamp(moved, 0.0F, duration);
}
} // namespace

AnimationSystem::AnimationSystem(Scene::Scene& scene, Scene::TransformHierarchy& hierarchy,
                                 const AnimationLibrary& library)
    : m_scene(scene)
    , m_hierarchy(hierarchy)
    , m_library(library)
{
    scene.registerComponent<Animator>();
    scene.registerComponent<SkinnedMesh>();
}

void AnimationSystem::update(float seconds)
{
    MEOW2_PROFILE_ZONE_NAMED("Animation");
    for (const auto [entity, animator] : m_scene.registry().view<Animator>().each())
    {
        const std::shared_ptr<const Clip> clip = m_library.clip(animator.animation);
        if (clip == nullptr)
        {
            continue;
        }
        const auto posed = m_posed.find(entity);
        const bool fresh = posed == m_posed.end() || posed->second.clip != clip;
        if (animator.playing && !fresh) // the first frame shows the time it starts at
        {
            animator.time =
                advanced(animator.time, seconds * animator.speed, clip->duration, animator.loop, animator.playing);
        }
        if (!fresh && posed->second.time == animator.time)
        {
            continue;
        }
        pose(*clip, animator.time, bind(clip->rig, entity));
        if (posed == m_posed.end())
        {
            forgetGone();
        }
        m_posed.insert_or_assign(entity, Posed{.clip = clip, .time = animator.time});
    }
}

void AnimationSystem::pose(const Clip& clip, float time, const Binding& binding)
{
    Scene::Scene::Registry& registry = m_scene.registry();
    for (const Assets::ImportedChannel& channel : clip.channels)
    {
        const entt::entity entity = binding.entities[static_cast<std::size_t>(channel.node)];
        if (entity == entt::null)
        {
            continue;
        }
        if (channel.path == Assets::AnimationPath::Weights)
        {
            if (auto* skinned = registry.try_get<SkinnedMesh>(entity))
            {
                Assets::sampleWeights(channel, time, skinned->weights);
            }
            continue;
        }
        // A script or the Inspector may have taken the joint's transform away.
        if (const auto* placed = registry.try_get<Scene::LocalTransform>(entity))
        {
            Math::Transform local = placed->value;
            Assets::applyChannel(channel, time, local);
            m_hierarchy.setLocal(entity, local);
        }
    }
}

void AnimationSystem::jointMatrices(const SkinnedMesh& skinned, const std::shared_ptr<const Rig>& rig,
                                    std::vector<Math::Mat4>& out)
{
    using namespace DirectX;
    out.clear();
    if (rig == nullptr || skinned.skin < 0 || static_cast<std::size_t>(skinned.skin) >= rig->skins.size())
    {
        return;
    }
    const Scene::Scene::Registry& registry = m_scene.registry();
    const bool rooted = skinned.root != entt::null && registry.valid(skinned.root);
    const Binding& binding = bind(rig, rooted ? skinned.root : entt::entity{entt::null});
    const auto worldOf = [&registry](entt::entity entity, FXMMATRIX fallback)
    {
        const auto* world =
            entity != entt::null && registry.valid(entity) ? registry.try_get<Scene::WorldTransform>(entity) : nullptr;
        return world != nullptr ? XMLoadFloat4x4(&world->matrix) : fallback;
    };
    const XMMATRIX root = worldOf(binding.root, XMMatrixIdentity());
    const auto parentWorld = [&](std::size_t node)
    {
        const std::int32_t parent = rig->nodes[node].parent;
        return parent < 0 ? root : XMLoadFloat4x4(&m_nodeWorlds[static_cast<std::size_t>(parent)]);
    };
    // Parents come first, so a node without an entity can hang at rest under its parent.
    m_nodeWorlds.resize(rig->nodes.size());
    for (std::size_t node = 0; node < rig->nodes.size(); ++node)
    {
        const entt::entity entity = binding.entities[node];
        const XMMATRIX world = entity != entt::null
                                   ? worldOf(entity, root)
                                   : XMMatrixMultiply(Math::toMatrix(rig->nodes[node].rest), parentWorld(node));
        XMStoreFloat4x4(&m_nodeWorlds[node], world);
    }
    const Assets::ImportedSkin& skin = rig->skins[static_cast<std::size_t>(skinned.skin)];
    out.resize(skin.joints.size());
    for (std::size_t joint = 0; joint < skin.joints.size(); ++joint)
    {
        const std::int32_t node = skin.joints[joint];
        // A joint outside the model's scene: the vertices it holds stay where they were modelled.
        const XMMATRIX matrix = node < 0
                                    ? root
                                    : XMMatrixMultiply(XMLoadFloat4x4(&skin.inverseBinds[joint]),
                                                       XMLoadFloat4x4(&m_nodeWorlds[static_cast<std::size_t>(node)]));
        XMStoreFloat4x4(&out[joint], matrix);
    }
}

const AnimationSystem::Binding& AnimationSystem::bind(const std::shared_ptr<const Rig>& rig, entt::entity root)
{
    std::vector<Binding>& bindings = m_bindings[root];
    auto found = std::ranges::find(bindings, rig, &Binding::rig);
    if (found == bindings.end())
    {
        // Rigs only this holds are from models that were loaded again.
        std::erase_if(bindings, [](const Binding& binding) { return binding.rig.use_count() == 1; });
        bindings.push_back({.rig = rig, .root = root, .entities = {}, .parents = {}});
        found = bindings.end() - 1;
    }
    if (!isCurrent(*found))
    {
        findEntities(*found);
    }
    return *found;
}

bool AnimationSystem::isCurrent(const Binding& binding) const
{
    const Scene::Scene::Registry& registry = m_scene.registry();
    if (binding.entities.size() != binding.rig->nodes.size() ||
        (!binding.complete && binding.entityCount != m_scene.entityCount()))
    {
        return false;
    }
    for (std::size_t i = 0; i < binding.entities.size(); ++i)
    {
        const entt::entity entity = binding.entities[i];
        if (entity != entt::null && (!registry.valid(entity) || parentOf(registry, entity) != binding.parents[i]))
        {
            return false;
        }
    }
    return true;
}

void AnimationSystem::findEntities(Binding& binding) const
{
    const Scene::Scene::Registry& registry = m_scene.registry();
    const Rig& rig = *binding.rig;
    // Every entity's children, in the order they were made (IDs sort by time), as loading a scene also orders them: so
    // of two children with one name, the first is the model's first.
    std::unordered_map<entt::entity, std::vector<entt::entity>> children;
    for (const auto [entity, local] : registry.view<Scene::LocalTransform>().each())
    {
        children[parentOf(registry, entity)].push_back(entity);
    }
    const auto order = [this](entt::entity a, entt::entity b)
    {
        const EntityId idA = m_scene.idOf(a);
        const EntityId idB = m_scene.idOf(b);
        return idA != idB ? idA < idB : entt::to_integral(a) < entt::to_integral(b);
    };
    binding.entities.assign(rig.nodes.size(), entt::null);
    binding.parents.assign(rig.nodes.size(), entt::null);
    binding.complete = true;
    binding.entityCount = m_scene.entityCount();
    for (std::size_t node = 0; node < rig.nodes.size(); ++node)
    {
        const std::int32_t parentNode = rig.nodes[node].parent;
        const entt::entity parent =
            parentNode < 0 ? binding.root : binding.entities[static_cast<std::size_t>(parentNode)];
        entt::entity match = entt::null;
        if (parentNode < 0 || parent != entt::null)
        {
            // The first one with the name that no earlier node took.
            for (const entt::entity child : children[parent])
            {
                if (nameOf(registry, child) == rig.nodes[node].name && (match == entt::null || order(child, match)) &&
                    std::ranges::find(binding.entities, child) == binding.entities.end())
                {
                    match = child;
                }
            }
        }
        binding.entities[node] = match;
        binding.parents[node] = parent;
        binding.complete = binding.complete && match != entt::null;
    }
}

void AnimationSystem::forgetGone()
{
    const Scene::Scene::Registry& registry = m_scene.registry();
    std::erase_if(m_posed, [&registry](const auto& entry) { return !registry.valid(entry.first); });
    std::erase_if(m_bindings,
                  [&registry](const auto& entry) { return entry.first != entt::null && !registry.valid(entry.first); });
}

void addModelAnimation(Scene::Scene& scene, const Assets::ImportedModel& model, std::span<const entt::entity> entities,
                       entt::entity root, std::span<const AssetId> animationIds)
{
    MEOW2_ASSERT(entities.size() == model.nodes.size(), "One entity per node");
    scene.registerComponent<Animator>();
    scene.registerComponent<SkinnedMesh>();
    for (std::size_t i = 0; i < entities.size(); ++i)
    {
        const Assets::ImportedNode& node = model.nodes[i];
        if (node.skin >= 0 || !node.weights.empty())
        {
            scene.registry().emplace<SkinnedMesh>(
                entities[i], SkinnedMesh{.root = root, .skin = node.skin, .weights = node.weights});
        }
    }
    if (root != entt::null && !animationIds.empty())
    {
        scene.registry().emplace<Animator>(root, Animator{.animation = animationIds.front()});
    }
}
} // namespace Meow2::Animation
