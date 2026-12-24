/// @file
/// @brief AnimationLibrary (AnimationLibrary.h).

#include <Meow2/Animation/AnimationLibrary.h>
#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Memory/MemTag.h>

#include <algorithm>

namespace Meow2::Animation
{
void AnimationLibrary::addModel(const Assets::ImportedModel& model, std::span<const AssetId> meshIds,
                                std::span<const AssetId> animationIds)
{
    MEOW2_ASSERT(meshIds.size() == model.meshes.size() &&
                     (animationIds.empty() || animationIds.size() == model.animations.size()),
                 "one ID per mesh and per animation");
    const Memory::MemTagScope tag{Memory::MemTag::Assets};
    const bool deforms = std::ranges::any_of(model.nodes, [](const Assets::ImportedNode& node)
                                             { return node.skin >= 0 || !node.weights.empty(); });
    if (model.animations.empty() && !deforms)
    {
        for (const AssetId mesh : meshIds)
        {
            m_rigs.erase(mesh); // its file may have had a skin before
        }
        return;
    }
    const auto rig = std::make_shared<Rig>();
    rig->nodes.reserve(model.nodes.size());
    for (const Assets::ImportedNode& node : model.nodes)
    {
        rig->nodes.push_back({.name = node.name, .parent = node.parent, .rest = node.local});
    }
    rig->skins = model.skins;
    for (const AssetId mesh : meshIds)
    {
        m_rigs.insert_or_assign(mesh, rig);
    }
    for (std::size_t i = 0; i < animationIds.size(); ++i)
    {
        const Assets::ImportedAnimation& animation = model.animations[i];
        m_clips.insert_or_assign(
            animationIds[i],
            std::make_shared<Clip>(Clip{
                .name = animation.name, .duration = animation.duration, .channels = animation.channels, .rig = rig}));
    }
}

std::shared_ptr<const Clip> AnimationLibrary::clip(AssetId id) const
{
    const auto found = m_clips.find(id);
    return found == m_clips.end() ? nullptr : found->second;
}

std::shared_ptr<const Rig> AnimationLibrary::rigOfMesh(AssetId mesh) const
{
    const auto found = m_rigs.find(mesh);
    return found == m_rigs.end() ? nullptr : found->second;
}

void AnimationLibrary::clear()
{
    m_clips.clear();
    m_rigs.clear();
}
} // namespace Meow2::Animation
