/// @file
/// @brief Implementation of MeshPoser.

#include "Meow2/Game/MeshPoser.h"

#include "Meow2/Core/Profiling/Profile.h"
#include "Meow2/Scene/TransformHierarchy.h"

#include <algorithm>
#include <iterator>
#include <memory>
#include <span>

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
        if (skinned.skin >= 0)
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
            copy->posed.pose = m_gpu.setPose(copy->posed.mesh, m_joints, animations.weightsOf(entity, skinned));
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
}
} // namespace Meow2::Game
