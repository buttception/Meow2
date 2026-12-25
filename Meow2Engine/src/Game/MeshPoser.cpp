/// @file
/// @brief Implementation of MeshPoser.

#include "Meow2/Game/MeshPoser.h"

#include "Meow2/Core/Profiling/Profile.h"
#include "Meow2/Scene/TransformHierarchy.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <span>
#include <utility>

namespace Meow2::Game
{
MeshPoser::MeshPoser(Renderer::GpuScene& gpu, Log::Logger& log)
    : m_gpu(gpu)
    , m_log(log)
{
}

void MeshPoser::update(Scene::Scene& scene, Animation::AnimationSystem& animations,
                       const Animation::AnimationLibrary& library, const Renderer::RenderMeshes& meshes)
{
    MEOW2_PROFILE_ZONE_NAMED("Pose meshes");
    ++m_update;
    Scene::Scene::Registry& registry = scene.registry();
    for (const auto [entity, skinned] : registry.view<Animation::SkinnedMesh>().each())
    {
        const auto* renderer = registry.try_get<Renderer::MeshRenderer>(entity);
        const auto* world = registry.try_get<Scene::WorldTransform>(entity);
        if (renderer == nullptr || world == nullptr)
        {
            continue;
        }
        const std::span<const Renderer::GpuSubmesh> parts = meshes.find(renderer->mesh);
        if (std::ranges::none_of(parts, [this](const auto& part) { return m_gpu.deformable(part.mesh); }))
        {
            continue;
        }
        const auto* root = skinned.root != entt::null && registry.valid(skinned.root)
                               ? registry.try_get<Scene::WorldTransform>(skinned.root)
                               : nullptr;
        const std::optional<Animation::PoseTurn> turn =
            skinned.skin >= 0 && root != nullptr ? animations.turnOf(skinned.root) : std::nullopt;
        std::optional<bool> changed;
        if (turn)
        {
            changed = glide(entity, skinned, *turn, root->matrix, animations, library.rigOfMesh(renderer->mesh));
        }
        if (changed)
        {
            // m_joints has them.
        }
        else if (skinned.skin >= 0)
        {
            animations.jointMatrices(skinned, library.rigOfMesh(renderer->mesh), m_joints);
            if (m_joints.empty())
            {
                continue; // no such skin: drawn at rest
            }
        }
        else
        {
            m_joints.assign(1, world->matrix); // morph targets alone: the entity's transform places it
        }
        std::vector<Copy>& copies = m_copies[entity];
        for (const Renderer::GpuSubmesh& part : parts)
        {
            if (!m_gpu.deformable(part.mesh))
            {
                continue;
            }
            auto copy = std::ranges::find(copies, part.mesh, &Copy::source);
            if (copy == copies.end())
            {
                const Result<std::uint32_t> acquired = m_gpu.acquireDeformedMesh(part.mesh);
                if (!acquired)
                {
                    if (!m_warned)
                    {
                        MEOW2_LOG_WARN(m_log, "A skinned mesh is drawn at rest: {}", acquired.error());
                        m_warned = true;
                    }
                    continue;
                }
                copies.push_back({.source = part.mesh, .posed = {.mesh = *acquired, .pose = {}}});
                copy = copies.end() - 1;
            }
            if (changed.value_or(true) || copy->seen == 0)
            {
                if (!changed.value_or(true))
                {
                    placeJoints(m_glides.at(entity), root->matrix); // a new mesh, in the middle of a held shape
                }
                copy->posed.pose = m_gpu.setPose(copy->posed.mesh, m_joints, animations.weightsOf(entity, skinned));
                if (root != nullptr)
                {
                    extendReach(skinned.root, root->matrix, copy->posed.pose.world);
                }
                if (changed)
                {
                    DirectX::XMVECTOR determinant;
                    copy->toRoot = Math::storeMat4(
                        DirectX::XMMatrixMultiply(Math::load(copy->posed.pose.world),
                                                  DirectX::XMMatrixInverse(&determinant, Math::load(root->matrix))));
                }
            }
            else
            {
                // The same shape, moved along with the character: nothing for the GPU to bend.
                copy->posed.pose.world =
                    Math::storeMat4(DirectX::XMMatrixMultiply(Math::load(copy->toRoot), Math::load(root->matrix)));
            }
            copy->seen = m_update;
        }
    }
    // Copies nothing used this time: their entity, or its mesh, is gone.
    for (auto entry = m_copies.begin(); entry != m_copies.end();)
    {
        std::erase_if(entry->second,
                      [this](const Copy& copy)
                      {
                          const bool gone = copy.seen != m_update;
                          if (gone)
                          {
                              m_gpu.releaseDeformedMesh(copy.posed.mesh);
                          }
                          return gone;
                      });
        entry = entry->second.empty() ? m_copies.erase(entry) : std::next(entry);
    }
    std::erase_if(m_glides, [this](const auto& entry) { return entry.second.seen != m_update; });
    std::erase_if(m_reaches, [&registry](const auto& entry) { return !registry.valid(entry.first); });
}

std::optional<bool> MeshPoser::glide(entt::entity entity, const Animation::SkinnedMesh& skinned,
                                     const Animation::PoseTurn& turn, const Math::Mat4& root,
                                     Animation::AnimationSystem& animations,
                                     const std::shared_ptr<const Animation::Rig>& rig)
{
    using namespace DirectX;
    Glide& glide = m_glides[entity];
    glide.seen = m_update;
    const XMMATRIX rootWorld = Math::load(root);
    const bool posed = glide.to.empty() || glide.posedAt != turn.posedAt;
    if (posed)
    {
        animations.jointMatrices(skinned, rig, m_joints);
        XMVECTOR determinant;
        const XMMATRIX toRoot = XMMatrixInverse(&determinant, rootWorld);
        if (m_joints.empty() || std::abs(XMVectorGetX(determinant)) < 1e-12F)
        {
            m_glides.erase(entity);
            return std::nullopt;
        }
        for (Math::Mat4& joint : m_joints)
        {
            XMStoreFloat4x4(&joint, XMMatrixMultiply(Math::load(joint), toRoot));
        }
        glide.to = m_joints;
        glide.posedAt = turn.posedAt;
        // From where it's seen now, so it never jumps, however late the pose comes.
        glide.from = !glide.unseen && glide.shown.size() == glide.to.size() ? glide.shown : glide.to;
    }
    if (!turn.rate.shown)
    {
        glide.unseen = true;
        if (!posed)
        {
            return false;
        }
        glide.from = glide.to; // posed only to know where it is
    }
    else if (std::exchange(glide.unseen, false))
    {
        glide.from = glide.to;
    }
    if (!posed && (turn.now + turn.place) % turn.rate.hold != 0)
    {
        return false;
    }
    // As far as it should be at the end of the hold.
    const float t = std::min(
        static_cast<float>(turn.now - turn.posedAt + turn.rate.hold) / static_cast<float>(turn.rate.interval), 1.0F);
    glide.shown.resize(glide.to.size());
    for (std::size_t i = 0; i < glide.to.size(); ++i)
    {
        // Matrices, not rotations: over a few frames, at the sizes this is for, nobody sees the difference.
        const XMMATRIX from = Math::load(glide.from[i]);
        const XMMATRIX to = Math::load(glide.to[i]);
        XMMATRIX between;
        for (std::size_t row = 0; row < 4; ++row)
        {
            between.r[row] = XMVectorLerp(from.r[row], to.r[row], t);
        }
        XMStoreFloat4x4(&glide.shown[i], between);
    }
    placeJoints(glide, root);
    return true;
}

void MeshPoser::placeJoints(const Glide& glide, const Math::Mat4& root)
{
    m_joints.resize(glide.shown.size());
    std::ranges::transform(glide.shown, m_joints.begin(), [world = Math::load(root)](const Math::Mat4& joint)
                           { return Math::storeMat4(DirectX::XMMatrixMultiply(Math::load(joint), world)); });
}

void MeshPoser::extendReach(entt::entity root, const Math::Mat4& rootWorld, const Math::Mat4& pose)
{
    using namespace DirectX;
    XMVECTOR determinant;
    const XMMATRIX toRoot = XMMatrixInverse(&determinant, Math::load(rootWorld));
    if (std::abs(XMVectorGetX(determinant)) < 1e-12F)
    {
        return;
    }
    // The pose's matrix takes a cube from -1 to 1 to the box around it.
    const XMMATRIX box = XMMatrixMultiply(Math::load(pose), toRoot);
    Math::Sphere sphere{.center = Math::storeVec3(box.r[3])};
    sphere.radius = std::sqrt(XMVectorGetX(XMVector3LengthSq(box.r[0])) + XMVectorGetX(XMVector3LengthSq(box.r[1])) +
                              XMVectorGetX(XMVector3LengthSq(box.r[2])));
    Reach& reach = m_reaches[root];
    if (reach.seen != m_update)
    {
        reach = {.sphere = sphere, .seen = m_update};
        return;
    }
    // Another of its meshes: the smallest sphere around both.
    const XMVECTOR first = Math::load(reach.sphere.center);
    const XMVECTOR offset = XMVectorSubtract(Math::load(sphere.center), first);
    const float distance = XMVectorGetX(XMVector3Length(offset));
    if (distance + sphere.radius <= reach.sphere.radius)
    {
        return;
    }
    if (distance + reach.sphere.radius <= sphere.radius)
    {
        reach.sphere = sphere;
        return;
    }
    const float radius = (distance + reach.sphere.radius + sphere.radius) * 0.5F;
    reach.sphere.center =
        Math::storeVec3(XMVectorAdd(first, XMVectorScale(offset, (radius - reach.sphere.radius) / distance)));
    reach.sphere.radius = radius;
}

std::optional<Math::Sphere> MeshPoser::reachOf(entt::entity root) const
{
    const auto found = m_reaches.find(root);
    return found != m_reaches.end() ? std::optional{found->second.sphere} : std::nullopt;
}

std::optional<Renderer::PosedPart> MeshPoser::find(entt::entity entity, std::uint32_t mesh) const
{
    const auto copies = m_copies.find(entity);
    if (copies == m_copies.end())
    {
        return std::nullopt;
    }
    const auto copy = std::ranges::find(copies->second, mesh, &Copy::source);
    return copy != copies->second.end() ? std::optional{copy->posed} : std::nullopt;
}

Renderer::PoseLookup MeshPoser::lookup() const
{
    return [this](entt::entity entity, std::uint32_t mesh)
    {
        return find(entity, mesh);
    };
}

void MeshPoser::clear()
{
    for (const auto& [entity, copies] : m_copies)
    {
        for (const Copy& copy : copies)
        {
            m_gpu.releaseDeformedMesh(copy.posed.mesh);
        }
    }
    m_copies.clear();
    m_glides.clear();
    m_reaches.clear();
}
} // namespace Meow2::Game
