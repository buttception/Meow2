/// @file
/// @brief GpuScene's meshes that bend: copies of a mesh's vertices written by csDeform (shaders/Deform.hlsli).

#include "Meow2/Core/Assert.h"
#include "Meow2/Graphics/Renderer/GpuScene.h"
#include "Meow2/Graphics/Renderer/RenderDevice.h"
#include "Meow2/Math/Packing.h"

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <optional>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
/// @brief csDeform's [numthreads].
constexpr std::uint32_t c_deformGroupSize = 64;

/// @brief A box that holds nothing yet.
struct Box
{
    Math::Vec3 low{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                   std::numeric_limits<float>::max()};
    Math::Vec3 high{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
                    std::numeric_limits<float>::lowest()};
};

/// @brief Grows a box around another one.
void include(Box& box, const Math::Vec3& center, const Math::Vec3& extents)
{
    box.low = {std::min(box.low.x, center.x - extents.x), std::min(box.low.y, center.y - extents.y),
               std::min(box.low.z, center.z - extents.z)};
    box.high = {std::max(box.high.x, center.x + extents.x), std::max(box.high.y, center.y + extents.y),
                std::max(box.high.z, center.z + extents.z)};
}

/// @brief The box's centre and half size; an empty box gives negative extents.
Math::Aabb toAabb(const Box& box)
{
    if (box.low.x > box.high.x)
    {
        return {.center = {}, .extents = {-1.0F, -1.0F, -1.0F}};
    }
    return {
        .center = {(box.low.x + box.high.x) * 0.5F, (box.low.y + box.high.y) * 0.5F, (box.low.z + box.high.z) * 0.5F},
        .extents = {(box.high.x - box.low.x) * 0.5F, (box.high.y - box.low.y) * 0.5F, (box.high.z - box.low.z) * 0.5F}};
}

bool sameMatrices(std::span<const Math::Mat4> a, std::span<const Math::Mat4> b)
{
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size_bytes()) == 0;
}
} // namespace

GpuScene::DeformSource GpuScene::makeDeformSource(const MeshData& mesh)
{
    DeformSource source;
    if (mesh.influences.empty())
    {
        source.jointBounds = {mesh.bounds}; // one matrix moves it all
    }
    else
    {
        std::vector<Box> boxes;
        for (std::size_t v = 0; v < mesh.vertices.size() && v < mesh.influences.size(); ++v)
        {
            const Shader::PackedVertex& vertex = mesh.vertices[v];
            const Math::Vec3 position = Math::dequantizePosition(
                {{static_cast<std::uint16_t>(vertex.xy & 0xFFFFU), static_cast<std::uint16_t>(vertex.xy >> 16U),
                  static_cast<std::uint16_t>(vertex.z & 0xFFFFU)}},
                mesh.bounds);
            const Shader::VertexInfluences& by = mesh.influences[v];
            for (const auto& [joints, weights] : {std::pair{by.joints01, by.weights01}, {by.joints23, by.weights23}})
            {
                for (const std::uint32_t shift : {0U, 16U})
                {
                    if (((weights >> shift) & 0xFFFFU) != 0)
                    {
                        const std::uint32_t joint = (joints >> shift) & 0xFFFFU;
                        boxes.resize(std::max<std::size_t>(boxes.size(), std::size_t{joint} + 1));
                        include(boxes[joint], position, {});
                    }
                }
            }
        }
        for (const Box& box : boxes)
        {
            source.jointBounds.push_back(toAabb(box));
        }
    }
    for (const std::vector<Shader::MorphDelta>& target : mesh.morphs)
    {
        Math::Vec3 reach{};
        for (const Shader::MorphDelta& delta : target)
        {
            reach = {std::max(reach.x, std::abs(delta.x)), std::max(reach.y, std::abs(delta.y)),
                     std::max(reach.z, std::abs(delta.z))};
        }
        source.morphReach.push_back(reach);
    }
    return source;
}

Result<std::uint32_t> GpuScene::acquireDeformedMesh(std::uint32_t mesh)
{
    const auto source = m_deformSources.find(mesh);
    if (source == m_deformSources.end())
    {
        return fail(ErrorCode::InvalidArgument, "The mesh has neither a skin nor morph targets");
    }
    std::uint32_t index = 0;
    if (!source->second.freeCopies.empty())
    {
        index = source->second.freeCopies.back();
        source->second.freeCopies.pop_back();
    }
    else
    {
        if (m_meshes.size() == c_maxMeshes)
        {
            return fail(ErrorCode::OutOfMemory, "Too many meshes");
        }
        index = static_cast<std::uint32_t>(m_meshes.size());
        Deformed deformed{.source = mesh};
        if (Result<void> made = uploadDeformed(m_device.device(), index, deformed); !made)
        {
            return Unexpected<Error>{made.error()};
        }
        // Whatever the pose, its vertices fill the cube from -1 to 1 (setPose()).
        m_meshes.push_back(MeshData{.bounds = {.center = {}, .extents = {1.0F, 1.0F, 1.0F}}});
        m_deformed.emplace(index, std::move(deformed));
    }
    Deformed& deformed = m_deformed.at(index);
    deformed.used = true;
    deformed.fresh = true; // what a former user left isn't last frame's shape
    deformed.joints.clear();
    deformed.weights.clear();
    deformed.framesLeft = 0;
    return index;
}

void GpuScene::releaseDeformedMesh(std::uint32_t mesh)
{
    const auto deformed = m_deformed.find(mesh);
    if (deformed == m_deformed.end() || !deformed->second.used)
    {
        return;
    }
    deformed->second.used = false;
    m_deformSources.at(deformed->second.source).freeCopies.push_back(mesh);
}

Result<void> GpuScene::uploadDeformed(Rhi::IRhiDevice& device, std::uint32_t mesh, Deformed& deformed)
{
    const auto count = static_cast<std::uint32_t>(m_meshes[deformed.source].vertices.size());
    Result<Rhi::BufferHandle> buffer = device.createBuffer(
        {.size = std::max<std::uint64_t>(std::uint64_t{count} * 2, 1) * sizeof(Shader::PackedVertex),
         .memory = Rhi::RhiMemory::GpuOnly,
         .tag = Memory::MemTag::Renderer,
         .name = std::format("Deformed vertices {}", mesh)});
    if (!buffer)
    {
        return Unexpected<Error>{buffer.error()};
    }
    deformed.vertices = *buffer;
    deformed.state = Rhi::ResourceState::Undefined;
    deformed.fresh = true;
    deformed.framesLeft = 2;
    Shader::MeshDraw draw = m_meshDraws[deformed.source];
    draw.vertexBuffer = device.bindlessIndex(*buffer);
    draw.previousVertices = count;
    draw.flags = MEOW2_MESH_DEFORMED;
    draw.boundsCenter = {0.0F, 0.0F, 0.0F, std::sqrt(3.0F)};
    draw.boundsExtents = {1.0F, 1.0F, 1.0F, 0.0F};
    // The copy's units are the pose's reach, about the rest pose's: the levels' errors in those.
    const Math::Vec3& rest = m_meshes[deformed.source].bounds.extents;
    const float reach = std::max({rest.x, rest.y, rest.z, 1e-6F});
    draw.levelErrors = {draw.levelErrors.x / reach, draw.levelErrors.y / reach, draw.levelErrors.z / reach, 0.0F};
    writeMeshDraw(device, mesh, draw);
    m_indexBuffers.resize(std::max<std::size_t>(m_indexBuffers.size(), std::size_t{mesh} + 1));
    m_indexBuffers[mesh] = m_indexBuffers[deformed.source];
    return {};
}

DeformedPose GpuScene::setPose(std::uint32_t mesh, std::span<const Math::Mat4> joints, std::span<const float> weights)
{
    using namespace DirectX;
    MEOW2_ASSERT(!joints.empty(), "A pose needs a matrix");
    const auto found = m_deformed.find(mesh);
    MEOW2_ASSERT(found != m_deformed.end() && found->second.used, "setPose() of a mesh that isn't a deformed copy");
    if (found == m_deformed.end() || joints.empty())
    {
        return {};
    }
    Deformed& deformed = found->second;
    if (sameMatrices(joints, deformed.joints) && std::ranges::equal(weights, deformed.weights))
    {
        return deformed.pose;
    }
    // The pose's box: every vertex lies between where its joints alone would put it, so the boxes around each joint's
    // rest vertices, moved by the joint, hold them all. Morph targets first push the vertices around inside the box.
    const DeformSource& source = m_deformSources.at(deformed.source);
    Math::Vec3 reach{};
    for (std::size_t morph = 0; morph < std::min(weights.size(), source.morphReach.size()); ++morph)
    {
        const float weight = std::abs(weights[morph]);
        const Math::Vec3& full = source.morphReach[morph];
        reach = {reach.x + weight * full.x, reach.y + weight * full.y, reach.z + weight * full.z};
    }
    Box box;
    for (std::size_t joint = 0; joint < source.jointBounds.size(); ++joint)
    {
        Math::Aabb rest = source.jointBounds[joint];
        if (rest.extents.x < 0.0F)
        {
            continue; // moves nothing
        }
        rest.extents = {rest.extents.x + reach.x, rest.extents.y + reach.y, rest.extents.z + reach.z};
        const Math::Aabb moved = Math::transformAabb(rest, Math::load(joints[std::min(joint, joints.size() - 1)]));
        include(box, moved.center, moved.extents);
    }
    const Math::Aabb bounds = box.low.x > box.high.x ? Math::Aabb{} : toAabb(box);
    // A little larger, so rounding doesn't push a vertex out; never 0, for a mesh scaled to nothing.
    const float radius = std::max({bounds.extents.x, bounds.extents.y, bounds.extents.z, 1e-5F}) * 1.0001F;
    if (!std::isfinite(radius) || !std::isfinite(bounds.center.x + bounds.center.y + bounds.center.z))
    {
        return deformed.pose;
    }
    const bool mirrored = XMVectorGetX(XMMatrixDeterminant(Math::load(joints.front()))) < 0.0F;
    const float scale = mirrored ? -radius : radius;
    deformed.joints.assign(joints.begin(), joints.end());
    deformed.weights.assign(weights.begin(), weights.end());
    deformed.center = bounds.center;
    deformed.scale = 1.0F / scale;
    deformed.framesLeft = 2;
    if (++m_poseVersions == 0)
    {
        ++m_poseVersions; // 0 means "no pose"
    }
    deformed.pose.version = m_poseVersions;
    deformed.pose.world = Math::storeMat4(XMMatrixScaling(scale, scale, scale) *
                                          XMMatrixTranslation(bounds.center.x, bounds.center.y, bounds.center.z));
    return deformed.pose;
}

void GpuScene::addDeformPass(RenderGraph& graph, std::uint32_t frameSlot)
{
    using Rhi::ResourceState;
    m_lastDeformed = 0;
    if (m_deformed.empty())
    {
        return;
    }
    Rhi::IRhiDevice& device = m_device.device();
    const bool rays = rayStructuresWanted();
    /// One mesh to bend, with where its joints and morphs go in the input buffer.
    struct Work
    {
        Deformed* deformed = nullptr;
        std::uint32_t firstJoint = 0;
        std::uint32_t firstMorph = 0;
        std::vector<Shader::ActiveMorph> morphs{};
    };
    std::vector<Work> work;
    for (auto& [mesh, deformed] : m_deformed)
    {
        const std::size_t vertices = m_meshes[deformed.source].vertices.size();
        if (!deformed.used || deformed.joints.empty() || vertices == 0)
        {
            continue;
        }
        if (rays && !deformed.positions.isSet())
        {
            Result<Rhi::BufferHandle> made = device.createBuffer({.size = vertices * sizeof(Math::Vec3),
                                                                  .memory = Rhi::RhiMemory::GpuOnly,
                                                                  .tag = Memory::MemTag::Renderer,
                                                                  .name = std::format("Deformed positions {}", mesh)});
            deformed.positions = made ? *made : Rhi::BufferHandle{}; // without: no ray-traced shadow
        }
        const bool positionsStale =
            rays && deformed.positions.isSet() && deformed.positionsVersion != deformed.pose.version;
        if (deformed.framesLeft == 0 && !positionsStale)
        {
            continue;
        }
        Work item{.deformed = &deformed};
        for (std::uint32_t morph = 0;
             morph < std::min(deformed.weights.size(), m_deformSources.at(deformed.source).morphReach.size()); ++morph)
        {
            if (deformed.weights[morph] != 0.0F)
            {
                item.morphs.push_back({.morph = morph, .weight = deformed.weights[morph]});
            }
        }
        work.push_back(std::move(item));
    }
    // The buffer: a DeformConstants for each, then each one's joints and morphs.
    std::uint64_t bytes = work.size() * sizeof(Shader::DeformConstants);
    for (Work& item : work)
    {
        item.firstJoint = static_cast<std::uint32_t>(bytes);
        bytes += item.deformed->joints.size() * sizeof(Shader::DeformJoint);
        item.firstMorph = static_cast<std::uint32_t>(bytes);
        bytes += item.morphs.size() * sizeof(Shader::ActiveMorph);
    }
    if (!work.empty() && (m_deformCapacity[frameSlot] < bytes || !m_deformInputs[frameSlot].isSet()))
    {
        const std::uint64_t capacity = std::max({bytes, m_deformCapacity[frameSlot] * 2, std::uint64_t{16384}});
        device.destroy(m_deformInputs[frameSlot]); // deferred until the GPU is done with it
        Result<Rhi::BufferHandle> made = device.createBuffer({.size = capacity,
                                                              .memory = Rhi::RhiMemory::Upload,
                                                              .tag = Memory::MemTag::Renderer,
                                                              .name = "Deform inputs"});
        m_deformInputs[frameSlot] = made ? *made : Rhi::BufferHandle{};
        m_deformCapacity[frameSlot] = made ? capacity : 0;
        if (!made)
        {
            work.clear(); // out of memory: the meshes keep their shape, and the next frame tries again
        }
    }

    /// One dispatch, and the states its buffers are in before it.
    struct Dispatch
    {
        Rhi::BufferHandle vertices;
        ResourceState state;
        Rhi::BufferHandle positions; ///< Unset when they aren't written.
        ResourceState positionsState;
        std::uint32_t groups;
    };
    std::vector<Dispatch> dispatches;
    std::byte* const mapped = work.empty() ? nullptr : device.mappedMemory(m_deformInputs[frameSlot]).data();
    for (std::size_t i = 0; i < work.size(); ++i)
    {
        Work& item = work[i];
        Deformed& deformed = *item.deformed;
        const MeshData& mesh = m_meshes[deformed.source];
        const DeformSource& source = m_deformSources.at(deformed.source);
        const auto vertices = static_cast<std::uint32_t>(mesh.vertices.size());
        const bool positions = rays && deformed.positions.isSet();
        const Shader::DeformConstants constants{
            .restCenter = {mesh.bounds.center.x, mesh.bounds.center.y, mesh.bounds.center.z, 0.0F},
            .restExtents = {mesh.bounds.extents.x, mesh.bounds.extents.y, mesh.bounds.extents.z, 0.0F},
            .scale = deformed.scale,
            .vertexCount = vertices,
            .restVertices = m_meshDraws[deformed.source].vertexBuffer,
            .influences = source.influences,
            .morphs = source.morphs,
            .output = device.bindlessStorageIndex(deformed.vertices),
            .positions = positions ? device.bindlessStorageIndex(deformed.positions) : 0U,
            .firstJoint = item.firstJoint,
            .jointCount = static_cast<std::uint32_t>(deformed.joints.size()),
            .firstMorph = item.firstMorph,
            .morphCount = static_cast<std::uint32_t>(item.morphs.size()),
            .fresh = deformed.fresh ? 1U : 0U};
        std::memcpy(mapped + i * sizeof(constants), &constants, sizeof(constants));
        for (std::size_t j = 0; j < deformed.joints.size(); ++j)
        {
            // Relative to the pose's centre, so positions far from the origin keep their precision on the GPU.
            const Math::Mat4& m = deformed.joints[j];
            const Shader::DeformJoint joint{.row0 = {m.m[0][0], m.m[1][0], m.m[2][0], m.m[3][0] - deformed.center.x},
                                            .row1 = {m.m[0][1], m.m[1][1], m.m[2][1], m.m[3][1] - deformed.center.y},
                                            .row2 = {m.m[0][2], m.m[1][2], m.m[2][2], m.m[3][2] - deformed.center.z}};
            std::memcpy(mapped + item.firstJoint + j * sizeof(joint), &joint, sizeof(joint));
        }
        if (!item.morphs.empty())
        {
            std::memcpy(mapped + item.firstMorph, item.morphs.data(), item.morphs.size() * sizeof(Shader::ActiveMorph));
        }
        dispatches.push_back(
            {.vertices = deformed.vertices,
             .state = std::exchange(deformed.state, ResourceState::ShaderRead),
             .positions = positions ? deformed.positions : Rhi::BufferHandle{},
             .positionsState = positions ? std::exchange(deformed.positionsState, ResourceState::AccelerationInput)
                                         : ResourceState::Undefined,
             .groups = (vertices + c_deformGroupSize - 1) / c_deformGroupSize});
        deformed.fresh = false;
        deformed.framesLeft -= deformed.framesLeft > 0 ? 1U : 0U;
        deformed.positionsVersion = positions ? deformed.pose.version : deformed.positionsVersion;
    }
    m_lastDeformed = static_cast<std::uint32_t>(dispatches.size());
    Shader::PushConstants push{};
    push.userData = dispatches.empty() ? 0U : device.bindlessIndex(m_deformInputs[frameSlot]);
    const bool nothing = dispatches.empty();
    // The vertex buffers aren't graph resources: there may be hundreds, and every pass that draws would have to list
    // them. The pass moves them to the state all its later readers want.
    graph.addPass({.name = "Deform meshes",
                   .accesses = {},
                   .record =
                       [this, push, dispatches = std::move(dispatches)](Rhi::IRhiCommandList& list)
                   {
                       for (const Dispatch& dispatch : dispatches)
                       {
                           list.barrier(dispatch.vertices, dispatch.state, ResourceState::ShaderWrite);
                           if (dispatch.positions.isSet())
                           {
                               list.barrier(dispatch.positions, dispatch.positionsState, ResourceState::ShaderWrite);
                           }
                       }
                       list.setPipeline(m_pipelines.get(*m_deformPipeline));
                       for (std::uint32_t i = 0; i < dispatches.size(); ++i)
                       {
                           Shader::PushConstants own = push;
                           own.instance = i;
                           list.setPushConstants(own);
                           list.dispatch(dispatches[i].groups);
                       }
                       for (const Dispatch& dispatch : dispatches)
                       {
                           list.barrier(dispatch.vertices, ResourceState::ShaderWrite, ResourceState::ShaderRead);
                           if (dispatch.positions.isSet())
                           {
                               list.barrier(dispatch.positions, ResourceState::ShaderWrite,
                                            ResourceState::AccelerationInput);
                           }
                       }
                   },
                   .small = true,
                   .skipped = nothing});
}
} // namespace Meow2::Renderer
