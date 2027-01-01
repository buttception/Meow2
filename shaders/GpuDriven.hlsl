// The GPU-driven path. csCull tests every instance against the frustum and sorts each survivor into one of three lists
// (MEOW2_DRAW_LIST_*). psMain shades every path with metallic-roughness PBR. Indices and vertices are pulled from heap
// buffers: no vertex input at all.
//
// - Indirect path: the lists hold one IndirectDraw per instance, which vsMain draws; vsBlend draws the blended
//   instances the CPU sorted.
// - Meshlet path (GPUs with mesh shaders): the lists hold TaskItems, up to 32 meshlets of an instance each. csTaskArgs
//   turns their counts into mesh dispatches; asMain culls each meshlet against the frustum and by its normal cone, and
//   msMain draws the ones left.
//
// With occlusion culling both run twice a frame: first without what last frame's depth hides, then, with a depth pyramid
// made from that, once more for what was skipped but can be seen after all.
#include "Common.hlsli"
#include "DebugColors.hlsli"
#include "Deform.hlsli" // csDeform
#include "Fog.hlsli"
#include "Lighting.hlsli" // shading, shared with Deferred.hlsl
#include "NebulaSeen.hlsli"
#include "Occlusion.hlsli"
#include "Vertices.hlsli"

#ifndef GBUFFER
#define GBUFFER 0
#endif
#if GBUFFER && DEBUG_VIEW != 0
// The G-buffer variant has no debug views: they draw forward. (The cooker still builds every combination of options.)
#undef DEBUG_VIEW
#define DEBUG_VIEW 0
#endif

/// Signed distance from a plane, positive inside.
float planeDistance(float4 plane, float3 position)
{
    return dot(plane.xyz, position) + plane.w;
}

/// Whether a sphere is at least partly inside the frustum.
bool sphereInFrustum(CullConstants cull, float3 center, float radius)
{
    return planeDistance(cull.plane0, center) >= -radius && planeDistance(cull.plane1, center) >= -radius &&
           planeDistance(cull.plane2, center) >= -radius && planeDistance(cull.plane3, center) >= -radius &&
           planeDistance(cull.plane4, center) >= -radius && planeDistance(cull.plane5, center) >= -radius;
}

/// An instance as the shading code reads it: its world matrix as the four rows of a row-vector float4x4 (local × world),
/// rebuilt from the 3 × 4 InstanceTransform, plus its InstanceInfo.
struct Instance
{
    float4 worldRow0; ///< The local X axis in world space.
    float4 worldRow1; ///< The local Y axis.
    float4 worldRow2; ///< The local Z axis.
    float4 worldRow3; ///< The translation; w = 1.
    uint material;    ///< Index of the material.
    uint mesh;        ///< Index of the mesh.
    uint flags;       ///< MEOW2_INSTANCE_* bits.
#if GBUFFER
    float4 previous0; ///< Last frame's placement, as InstanceTransform has it, for motion vectors.
    float4 previous1;
    float4 previous2;
#endif
};

/// Loads instance `index` from GpuScene's two instance buffers.
Instance loadInstance(uint transformBuffer, uint infoBuffer, uint index)
{
    const InstanceTransform transform = loadElement<InstanceTransform>(transformBuffer, index);
    const InstanceInfo info = loadElement<InstanceInfo>(infoBuffer, index);
    Instance instance;
    instance.worldRow0 = float4(transform.world0.x, transform.world1.x, transform.world2.x, 0.0);
    instance.worldRow1 = float4(transform.world0.y, transform.world1.y, transform.world2.y, 0.0);
    instance.worldRow2 = float4(transform.world0.z, transform.world1.z, transform.world2.z, 0.0);
    instance.worldRow3 = float4(transform.world0.w, transform.world1.w, transform.world2.w, 1.0);
    instance.material = info.material;
    instance.mesh = info.mesh;
    instance.flags = info.flags;
#if GBUFFER
    instance.previous0 = transform.previous0;
    instance.previous1 = transform.previous1;
    instance.previous2 = transform.previous2;
#endif
    return instance;
}

/// Copies this frame's changed instances (InstanceUpdate records) into place, before anything reads them. One thread per
/// record: g_push.userData holds the records, g_push.instance their count, g_push.instanceBuffer and g_push.frameBuffer
/// the writable InstanceTransform and InstanceInfo arrays. Slots never repeat within a frame, so threads don't race.
[numthreads(64, 1, 1)]
void csScatter(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_push.instance)
    {
        return;
    }
    const InstanceUpdate update = loadElement<InstanceUpdate>(g_push.userData, id.x);
    InstanceTransform transform;
    transform.world0 = update.world0;
    transform.world1 = update.world1;
    transform.world2 = update.world2;
    transform.previous0 = update.previous0;
    transform.previous1 = update.previous1;
    transform.previous2 = update.previous2;
    InstanceInfo info;
    info.material = update.material;
    info.mesh = update.mesh;
    info.flags = update.flags;
    info.padding0 = 0;
    RWByteAddressBuffer transforms = ResourceDescriptorHeap[g_push.instanceBuffer];
    RWByteAddressBuffer infos = ResourceDescriptorHeap[g_push.frameBuffer];
    transforms.Store<InstanceTransform>(update.slot * sizeof(InstanceTransform), transform);
    infos.Store<InstanceInfo>(update.slot * sizeof(InstanceInfo), info);
}

/// Makes instances of the elements of a compute shader's buffer, in slots kept for them, before anything reads them.
/// g_push.userData holds SwarmPlacements and g_push.instance picks one; the other two are as in csScatter. An element
/// without a size above zero, or that isn't a number, leaves its slot free: the shader's way to draw fewer.
[numthreads(64, 1, 1)]
void csPlaceSwarm(uint3 id : SV_DispatchThreadID)
{
    const SwarmPlacement swarm = loadElement<SwarmPlacement>(g_push.userData, g_push.instance);
    if (id.x >= swarm.count)
    {
        return;
    }
    RWByteAddressBuffer transforms = ResourceDescriptorHeap[g_push.instanceBuffer];
    RWByteAddressBuffer infos = ResourceDescriptorHeap[g_push.frameBuffer];
    const uint slot = swarm.first + id.x;
    InstanceInfo info;
    info.material = swarm.material;
    info.mesh = swarm.mesh;
    info.flags = MEOW2_INSTANCE_FREE;
    info.padding0 = 0;
    float4 place = 0.0;
    float4 turn = 0.0;
    if (swarm.source != 0)
    {
        ByteAddressBuffer elements = ResourceDescriptorHeap[swarm.source];
        place = asfloat(elements.Load4(id.x * swarm.stride));
        turn = asfloat(elements.Load4(id.x * swarm.stride + 16));
    }
    // Compared this way round, NaN fails too.
    const bool shown = place.w > 0.0 && dot(abs(place), 1.0) < 1e30 && dot(abs(turn), 1.0) < 1e30;
    if (!shown)
    {
        infos.Store<InstanceInfo>(slot * sizeof(InstanceInfo), info);
        return;
    }
    const float size = length(turn);
    turn = size > 1e-6 ? turn / size : float4(0.0, 0.0, 0.0, 1.0);
    float3 axes[3] = {swarm.local0.xyz, swarm.local1.xyz, swarm.local2.xyz};
    for (uint i = 0; i < 3; ++i)
    {
        axes[i] = (axes[i] + 2.0 * cross(turn.xyz, cross(turn.xyz, axes[i]) + turn.w * axes[i])) * place.w;
    }
    InstanceTransform transform;
    transform.world0 = float4(axes[0].x, axes[1].x, axes[2].x, place.x);
    transform.world1 = float4(axes[0].y, axes[1].y, axes[2].y, place.y);
    transform.world2 = float4(axes[0].z, axes[1].z, axes[2].z, place.z);
    transform.previous0 = transform.world0;
    transform.previous1 = transform.world1;
    transform.previous2 = transform.world2;
    const InstanceInfo old = infos.Load<InstanceInfo>(slot * sizeof(InstanceInfo));
    if (swarm.reset == 0 && (old.flags & MEOW2_INSTANCE_FREE) == 0)
    {
        const InstanceTransform before = transforms.Load<InstanceTransform>(slot * sizeof(InstanceTransform));
        transform.previous0 = before.world0;
        transform.previous1 = before.world1;
        transform.previous2 = before.world2;
    }
    info.flags = swarm.flags;
    transforms.Store<InstanceTransform>(slot * sizeof(InstanceTransform), transform);
    infos.Store<InstanceInfo>(slot * sizeof(InstanceInfo), info);
}

/// Marks the point and spot lights that touch each screen tile: one thread per tile tests every light's sphere against
/// the tile's four side planes and writes a bit per light. Depth isn't tested here: each pixel also looks up its depth
/// bin (Lighting.hlsli), which is finer than a tile's depth range and works for blended surfaces too.
/// g_push.frameBuffer: the frame's FrameConstants; g_push.userData: the writable tile masks.
[numthreads(8, 8, 1)]
void csCullLights(uint3 id : SV_DispatchThreadID)
{
    const FrameConstants frame = frameConstants();
    const uint2 size = uint2(frame.viewport.xy);
    if (any(id.xy * MEOW2_LIGHT_TILE_SIZE >= size))
    {
        return;
    }
    // The tile's edges in clip space (x right, y up), and the planes through them: a point is inside the left one when
    // clip.x >= left × clip.w, which is linear in the position, so each plane is a combination of the matrix's columns.
    // That holds for perspective and orthographic cameras alike.
    const float2 low = float2(id.xy * MEOW2_LIGHT_TILE_SIZE) * frame.viewport.zw * 2.0 - 1.0;
    const float2 high = float2((id.xy + 1) * MEOW2_LIGHT_TILE_SIZE) * frame.viewport.zw * 2.0 - 1.0;
    const float4x4 columns = transpose(MEOW2_ROWS(frame, viewProjectionRelative));
    float4 planes[4] = {columns[0] - low.x * columns[3], high.x * columns[3] - columns[0],
                        columns[1] + high.y * columns[3], -low.y * columns[3] - columns[1]};
    [unroll]
    for (uint p = 0; p < 4; ++p)
    {
        planes[p] /= length(planes[p].xyz);
    }

    RWByteAddressBuffer tiles = ResourceDescriptorHeap[g_push.userData];
    const uint tile = (id.y * frame.lightTilesWide + id.x) * frame.lightTileWords;
    for (uint word = 0; word < frame.lightTileWords; ++word)
    {
        uint mask = 0;
        const uint end = min(frame.lightCount, word * 32 + 32);
        for (uint i = word * 32; i < end; ++i)
        {
            const LightData light = loadElement<LightData>(frame.lightBuffer, i);
            // A spot's sphere is fitted round its cone; its radius is in color.w.
            const float4 center = float4(light.bounds.xyz - frame.cameraPosition.xyz, 1.0);
            const float nearest = min(min(dot(planes[0], center), dot(planes[1], center)),
                                      min(dot(planes[2], center), dot(planes[3], center)));
            if (nearest >= -light.color.w)
            {
                mask |= 1u << (i & 31);
            }
        }
        tiles.Store((tile + word) * 4, mask);
    }
}

/// How much an instance's world matrix scales each local axis: the lengths of its first three rows.
float3 axisScales(Instance instance)
{
    return float3(length(instance.worldRow0.xyz), length(instance.worldRow1.xyz), length(instance.worldRow2.xyz));
}

/// A local normal in world space: through the inverse transpose, written as the cofactor rows cross(b, c),
/// cross(c, a), cross(a, b) of the rows a, b, c (only the determinant's sign matters before normalising). For a
/// mirrored instance the sign keeps it pointing out of the surface. Not normalised.
float3 worldNormal(Instance instance, float3 normal)
{
    const float3 a = instance.worldRow0.xyz;
    const float3 b = instance.worldRow1.xyz;
    const float3 c = instance.worldRow2.xyz;
    const float side = (instance.flags & MEOW2_INSTANCE_MIRRORED) != 0 ? -1.0 : 1.0;
    return side * (normal.x * cross(b, c) + normal.y * cross(c, a) + normal.z * cross(a, b));
}

/// Which part of a mesh's indices and meshlets to draw: the simplest level nobody can tell from the full mesh. As
/// MeshDraw::level0: first index, indices, first meshlet, meshlets.
uint4 pickLevel(CullConstants cull, MeshDraw mesh, float3 center, float radius, float scale, out uint level)
{
    const float away = max(length(center - cull.levelOrigin.xyz) - radius, 0.0);
    const float allowed = (cull.levelError + away * cull.levelOrigin.w) / max(scale, 1e-12);
    level = 3;
    if (mesh.levelCount > 2 && mesh.levelErrors.z < allowed)
    {
        return mesh.level2;
    }
    level = 2;
    if (mesh.levelCount > 1 && mesh.levelErrors.y < allowed)
    {
        return mesh.level1;
    }
    level = 1;
    if (mesh.levelCount > 0 && mesh.levelErrors.x < allowed)
    {
        return mesh.level0;
    }
    level = 0;
    return uint4(mesh.firstIndex, mesh.indexCount, 0, mesh.meshletCount);
}

[numthreads(64, 1, 1)]
void csCull(uint3 id : SV_DispatchThreadID)
{
    // g_push.instance picks the record: the camera's are MEOW2_CULL_RECORD_*; the sun's shadow passes keep one per
    // cascade and caster set.
    const CullConstants cull = loadElement<CullConstants>(g_push.userData, g_push.instance);
    if (id.x >= cull.instanceCount)
    {
        return;
    }
    if ((cull.flags & MEOW2_CULL_REMEMBER) != 0)
    {
        RWByteAddressBuffer hidden = ResourceDescriptorHeap[cull.hiddenBuffer];
        hidden.Store(id.x * 4, 0);
    }
    else if ((cull.flags & MEOW2_CULL_RETRY) != 0)
    {
        RWByteAddressBuffer hidden = ResourceDescriptorHeap[cull.hiddenBuffer];
        if (hidden.Load(id.x * 4) == 0)
        {
            return; // drawn in the first phase, or never will be
        }
    }
    const Instance instance = loadInstance(cull.instanceBuffer, cull.instanceInfoBuffer, id.x);
    if ((instance.flags & MEOW2_INSTANCE_FREE) != 0)
    {
        return; // an empty slot
    }
    const bool movable = (instance.flags & MEOW2_INSTANCE_MOVABLE) != 0;
    if ((cull.mobility == 1 && movable) || (cull.mobility == 2 && !movable))
    {
        return; // not in the caster set this pass draws (the static shadow cache, or the movable casters)
    }
    const MeshDraw mesh = loadElement<MeshDraw>(cull.meshBuffer, instance.mesh);

    const float3 center = mul(float4(mesh.boundsCenter.xyz, 1.0), MEOW2_ROWS(instance, world)).xyz;
    const float3 scales = axisScales(instance);
    const float largest = max(scales.x, max(scales.y, scales.z));
    const float radius = mesh.boundsCenter.w * largest;
    if (!sphereInFrustum(cull, center, radius))
    {
        return;
    }

    // Which list: decided by the material's sides and the instance's winding. Blended ones are drawn by the CPU.
    uint drawList = (instance.flags & MEOW2_INSTANCE_MIRRORED) != 0 ? MEOW2_DRAW_LIST_MIRRORED : MEOW2_DRAW_LIST_BACK;
    if (instance.material < cull.materialCount)
    {
        const MaterialData material = loadElement<MaterialData>(cull.materialBuffer, instance.material);
        if ((material.flags & MEOW2_MATERIAL_BLEND) != 0)
        {
            return;
        }
        if ((material.flags & MEOW2_MATERIAL_DOUBLE_SIDED) != 0)
        {
            drawList = MEOW2_DRAW_LIST_DOUBLE_SIDED;
        }
        if ((cull.flags & MEOW2_CULL_COATED) != 0 && material.coating != 0)
        {
            drawList += MEOW2_DRAW_LIST_COATED;
        }
    }

    // Both phases of occlusion culling have this frame's camera here, so they pick the same level.
    uint level = 0;
    const uint4 part = pickLevel(cull, mesh, center, radius, largest, level);

    if ((cull.flags & MEOW2_CULL_COUNT) != 0)
    {
        RWByteAddressBuffer counts = ResourceDescriptorHeap[cull.taskCounts];
        counts.InterlockedAdd(MEOW2_TASK_COUNT_INSTANCES * 4, 1);
        if (level != 0)
        {
            counts.InterlockedAdd(MEOW2_TASK_COUNT_SIMPLER * 4, 1);
        }
    }
    if ((cull.flags & MEOW2_CULL_TEST_DEPTH) != 0)
    {
        const float3 extents = mesh.boundsExtents.xyz;
        if (hiddenByDepth(cull, center, instance.worldRow0.xyz * extents.x, instance.worldRow1.xyz * extents.y,
                          instance.worldRow2.xyz * extents.z))
        {
            if ((cull.flags & MEOW2_CULL_REMEMBER) != 0)
            {
                RWByteAddressBuffer hidden = ResourceDescriptorHeap[cull.hiddenBuffer];
                hidden.Store(id.x * 4, 1);
            }
            else
            {
                RWByteAddressBuffer counts = ResourceDescriptorHeap[cull.taskCounts];
                counts.InterlockedAdd(MEOW2_TASK_COUNT_HIDDEN * 4, 1);
            }
            return;
        }
    }
    drawList += cull.listBase;

    if (cull.meshlets != 0)
    {
        // Meshlet path: one TaskItem per 32 meshlets, in consecutive slots taken with one atomic add.
        const uint items = (part.w + MEOW2_TASK_MESHLETS - 1) / MEOW2_TASK_MESHLETS;
        if (items == 0)
        {
            return;
        }
        RWByteAddressBuffer counts = ResourceDescriptorHeap[cull.taskCounts];
        uint first = 0;
        counts.InterlockedAdd((MEOW2_TASK_COUNT_ITEMS + drawList) * 4, items, first);
        if (first + items > cull.taskCapacity)
        {
            return; // can't happen while the capacity counts every instance's items; csTaskArgs clamps the count
        }
        RWByteAddressBuffer tasks = ResourceDescriptorHeap[cull.taskBuffer];
        for (uint k = 0; k < items; ++k)
        {
            TaskItem item;
            item.instance = id.x;
            item.firstMeshlet = part.z + k * MEOW2_TASK_MESHLETS;
            item.meshletCount = min(MEOW2_TASK_MESHLETS, part.w - k * MEOW2_TASK_MESHLETS);
            item.mask = 0xFFFFFFFFu;
            tasks.Store<TaskItem>((drawList * cull.taskCapacity + first + k) * sizeof(TaskItem), item);
        }
        return;
    }

    RWByteAddressBuffer count = ResourceDescriptorHeap[cull.countBuffer];
    uint slot = 0;
    count.InterlockedAdd(drawList * 4, 1, slot);
    if (slot >= cull.drawCapacity)
    {
        return; // can't happen while every list has room for every instance; a guard against writing past the list
    }

    RWByteAddressBuffer draws = ResourceDescriptorHeap[cull.drawBuffer];
    IndirectDraw draw;
    draw.instance = id.x | (level << MEOW2_LEVEL_SHIFT);
    draw.vertexCount = part.y;
    draw.instanceCount = 1;
    draw.firstVertex = 0;
    draw.firstInstance = draw.instance;
    draw.padding0 = 0;
    draw.padding1 = 0;
    draw.padding2 = 0;
    draws.Store<IndirectDraw>((drawList * cull.drawCapacity + slot) * sizeof(IndirectDraw), draw);
}

/// The meshlet path's dispatches: one task group per TaskItem of each list. Above 65535 groups the dispatch goes 2D,
/// MEOW2_TASK_GROUPS_X wide, which keeps it under the 2^22 groups a dispatch may have in all.
[numthreads(8, 1, 1)]
void csTaskArgs(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= MEOW2_DRAW_LIST_SLOTS)
    {
        return;
    }
    const CullConstants cull = loadElement<CullConstants>(g_push.userData, g_push.instance);
    const uint drawList = cull.listBase + id.x;
    RWByteAddressBuffer counts = ResourceDescriptorHeap[cull.taskCounts];
    const uint items = min(min(counts.Load((MEOW2_TASK_COUNT_ITEMS + drawList) * 4), cull.taskCapacity),
                           MEOW2_TASK_GROUPS_X * 128);
    const uint3 groups = items <= 65535 ? uint3(items, 1, 1)
                                        : uint3(MEOW2_TASK_GROUPS_X, (items + MEOW2_TASK_GROUPS_X - 1) / MEOW2_TASK_GROUPS_X, 1);
    RWByteAddressBuffer arguments = ResourceDescriptorHeap[cull.taskArguments];
    arguments.Store4(drawList * 16, uint4(groups, 0));
}

struct VertexOutput
{
    float4 position : SV_Position;
    float3 worldPosition : POSITION0; ///< Camera relative: the camera is at the origin.
    float3 normal : NORMAL0;
    float4 tangent : TANGENT0; ///< xyz along +U; w: the bitangent's sign, already corrected for mirroring.
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    nointerpolation uint material : MATERIAL0;
    nointerpolation uint mirrored : MIRRORED0; ///< Bit 0: a mirrored instance; above it, the instance's index.
#if GBUFFER
    float3 previousClip : PREVIOUS0; ///< x, y and w of where the vertex was in clip space last frame.
#endif
#if DEBUG_VIEW == 1
    nointerpolation uint instance : INSTANCE0; ///< For the instance view.
    nointerpolation uint triangleIndex : TRIANGLE0; ///< For the triangle view: draws are non-indexed, so vertex / 3.
    nointerpolation uint meshlet : MESHLET0; ///< For the meshlet view; c_noMeshlet on the indirect path.
#endif
};

#if DEBUG_VIEW == 1
/// VertexOutput::meshlet of a vertex the indirect path drew: it has no meshlets.
static const uint c_noMeshlet = 0xFFFFFFFFu;
#endif

/// Where a vertex was in clip space last frame, without that frame's shift: x, y and w.
/// `local`: its position in the mesh; `previous0` to `previous2`: the instance's last placement.
float3 clipBefore(FrameConstants frame, MeshDraw mesh, uint index, float4 local, float4 previous0, float4 previous1,
                  float4 previous2)
{
    if (mesh.previousVertices != 0) // it bends: where this vertex was, in last frame's shape
    {
        local.xyz = unpackPosition(loadElement<PackedVertex>(mesh.vertexBuffer, mesh.previousVertices + index), mesh);
    }
    const float3 before = float3(dot(previous0, local), dot(previous1, local), dot(previous2, local));
    return mul(float4(before - frame.previousCameraPosition.xyz, 1.0), MEOW2_ROWS(frame, previousViewProjectionRelative))
        .xyw;
}

/// How far a pixel moved since last frame, in normalised device coordinates: where it is comes from the rasterizer,
/// less this frame's shift; where it was from the vertices' last placement and camera (clipBefore()), which had none.
float2 motionSince(FrameConstants frame, float2 pixel, float3 previousClip)
{
    const float2 now = float2(pixel.x * frame.viewport.z * 2.0 - 1.0, 1.0 - pixel.y * frame.viewport.w * 2.0) -
                       frame.jitter.xy;
    return now - previousClip.xy / max(previousClip.z, 1e-6);
}

/// One vertex of an instance, by its index in the mesh's vertex buffer: for every path.
VertexOutput shadeStoredVertex(uint instanceIndex, Instance instance, MeshDraw mesh, uint index)
{
    const FrameConstants frame = frameConstants();
    const PackedVertex stored = loadElement<PackedVertex>(mesh.vertexBuffer, index);

    VertexOutput output;
    const float4x4 worldMatrix = MEOW2_ROWS(instance, world);
    const float4 local = float4(unpackPosition(stored, mesh), 1.0);
    const float4 world = mul(local, worldMatrix);
    // The camera is subtracted first, so a position far from the origin loses no precision in the projection.
    // `precise`: the coated pass draws over the G-buffer pass's depth with another variant of this shader, and must
    // get exactly the same depth, however the compiler arranges the rest.
    precise const float4 position =
        mul(float4(world.xyz - frame.cameraPosition.xyz, 1.0), MEOW2_ROWS(frame, viewProjectionRelative));
    output.position = position;
    output.worldPosition = world.xyz;
#if GBUFFER
    output.previousClip =
        clipBefore(frame, mesh, index, local, instance.previous0, instance.previous1, instance.previous2);
#endif

    // Normals go through the inverse transpose (worldNormal()), so non-uniform scale doesn't tilt them.
    const bool mirrored = (instance.flags & MEOW2_INSTANCE_MIRRORED) != 0;
    const float side = mirrored ? -1.0 : 1.0;
    output.normal = worldNormal(instance, unpackOctahedral(stored.normal));
    // Tangents follow the surface like positions do. Mirroring flips the handedness of normal × tangent, so the
    // bitangent's sign flips with it.
    output.tangent.xyz = mul(float4(unpackOctahedral(stored.tangent), 0.0), worldMatrix).xyz;
    output.tangent.w = ((stored.z & 0x80000000u) != 0 ? -1.0 : 1.0) * side;
    output.uv = unpackUv(stored);
    output.color = unpackColor(stored);
    output.material = instance.material;
    output.mirrored = (instanceIndex << 1) | (mirrored ? 1 : 0);
#if DEBUG_VIEW == 1
    output.instance = instanceIndex;
    output.triangleIndex = 0;
    output.meshlet = c_noMeshlet;
#endif
    return output;
}

/// One vertex of an instance on the indirect path: draws are non-indexed, so the index comes from the index buffer.
/// `level`: which of the mesh's levels of detail, as in IndirectDraw::instance.
VertexOutput shadeVertex(uint instanceIndex, uint vertexId, uint level)
{
    const Instance instance = loadInstance(g_push.instanceBuffer, frameConstants().instanceInfoBuffer, instanceIndex);
    const MeshDraw mesh = loadElement<MeshDraw>(g_push.userData, instance.mesh);
    const uint firstIndex = level == 0   ? mesh.firstIndex
                            : level == 1 ? mesh.level0.x
                            : level == 2 ? mesh.level1.x
                                         : mesh.level2.x;
    const uint index = loadElement<uint>(mesh.indexBuffer, firstIndex + vertexId);
    VertexOutput output = shadeStoredVertex(instanceIndex, instance, mesh, index);
#if DEBUG_VIEW == 1
    // Not SV_PrimitiveID: in a pixel shader it needs geometry-shader support on Vulkan, which many GPUs lack.
    output.triangleIndex = vertexId / 3;
#endif
    return output;
}

/// The indirect lists.
VertexOutput vsMain(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    const uint instance = indirectInstance(instanceId);
    return shadeVertex(instance & ((1u << MEOW2_LEVEL_SHIFT) - 1), vertexId, instance >> MEOW2_LEVEL_SHIFT);
}

/// Blended instances: one direct draw each, the instance in g_push.instance.
VertexOutput vsBlend(uint vertexId : SV_VertexID)
{
    return shadeVertex(g_push.instance, vertexId, 0);
}

/// A vertex of a see-through surface drawn over deferred lighting: vsBlend's, and where it was last frame.
struct GlassVertex
{
    VertexOutput vertex;
    float3 before : GLASSBEFORE0; ///< clipBefore().
};

/// Glass and blended instances over deferred lighting: one direct draw each, like vsBlend.
GlassVertex vsGlass(uint vertexId : SV_VertexID)
{
    const FrameConstants frame = frameConstants();
    const InstanceTransform transform = loadElement<InstanceTransform>(g_push.instanceBuffer, g_push.instance);
    const InstanceInfo info = loadElement<InstanceInfo>(frame.instanceInfoBuffer, g_push.instance);
    const MeshDraw mesh = loadElement<MeshDraw>(g_push.userData, info.mesh);
    const uint index = loadElement<uint>(mesh.indexBuffer, mesh.firstIndex + vertexId);
    const float4 local =
        float4(unpackPosition(loadElement<PackedVertex>(mesh.vertexBuffer, index), mesh), 1.0);
    GlassVertex output;
    output.vertex = shadeVertex(g_push.instance, vertexId, 0);
    output.before =
        clipBefore(frame, mesh, index, local, transform.previous0, transform.previous1, transform.previous2);
    return output;
}

/// What a task group hands its mesh groups: the instance, and its meshlets that survived, one per mesh group.
struct TaskPayload
{
    uint instance;
    uint meshlets[MEOW2_TASK_MESHLETS];
};

groupshared TaskPayload s_payload;
groupshared uint s_visible[MEOW2_TASK_MESHLETS];   ///< 1 for each thread whose meshlet survived.
groupshared uint s_triangles[MEOW2_TASK_MESHLETS]; ///< Its triangles, for the statistics.
groupshared uint s_hidden[MEOW2_TASK_MESHLETS];    ///< 1 for each thread whose meshlet the depth pyramid hides.

/// Whether a meshlet can be seen: its sphere is in the frustum and, unless both sides are drawn, some of its triangles
/// face the camera.
///
/// The cone test is meshoptimizer's: every triangle faces away when the direction from the camera to the sphere's
/// centre lies within the cone's angle of its axis, with the radius as a margin. It needs a camera point (a perspective
/// frustum) and a world matrix that keeps angles: under non-uniform scale or shear the normals' spread changes, so
/// those instances skip it.
bool meshletVisible(CullConstants cull, Instance instance, Meshlet meshlet, uint drawList)
{
    const float3 center = mul(float4(meshlet.sphere.xyz, 1.0), MEOW2_ROWS(instance, world)).xyz;
    const float3 scales = axisScales(instance);
    const float largest = max(scales.x, max(scales.y, scales.z));
    const float radius = meshlet.sphere.w * largest;
    if (!sphereInFrustum(cull, center, radius))
    {
        return false;
    }
    const float smallest = min(scales.x, min(scales.y, scales.z));
    if (drawList % MEOW2_DRAW_LIST_COUNT == MEOW2_DRAW_LIST_DOUBLE_SIDED || cull.origin.w == 0.0 || meshlet.cone.w >= 1.0 ||
        largest > smallest * 1.001)
    {
        return true;
    }
    const float3 axis = normalize(worldNormal(instance, meshlet.cone.xyz));
    const float3 fromCamera = center - cull.origin.xyz;
    return dot(fromCamera, axis) < meshlet.cone.w * length(fromCamera) + radius;
}

/// Whether the depth pyramid hides a meshlet, by the cube around its sphere.
bool meshletHidden(CullConstants cull, Instance instance, Meshlet meshlet)
{
    const float3 center = mul(float4(meshlet.sphere.xyz, 1.0), MEOW2_ROWS(instance, world)).xyz;
    const float3 scales = axisScales(instance);
    const float radius = meshlet.sphere.w * max(scales.x, max(scales.y, scales.z));
    return hiddenByDepth(cull, center, float3(radius, 0, 0), float3(0, radius, 0), float3(0, 0, radius));
}

/// The meshlet path's task shader: one group per TaskItem, one thread per meshlet. The survivors are packed in their
/// original order (not by an atomic, whose order changes between runs), so a frame draws the same way every time.
/// g_push.instance is the draw list, and from bit 8 the camera's cull record; g_push.userData the MeshDraw array.
///
/// In the first phase of occlusion culling, the meshlets hidden by last frame's depth go into the second phase's list as
/// one more TaskItem, with a bit each.
///
/// The coated pass (MEOW2_COATED_PASS) goes through the same lists again, after both phases: it looks at every meshlet of
/// what the first phase's culling listed, hidden or not (the depth test decides), so it skips the items added for them.
[numthreads(MEOW2_TASK_MESHLETS, 1, 1)]
void asMain(uint3 groupId : SV_GroupID, uint thread : SV_GroupIndex)
{
    const FrameConstants frame = frameConstants();
    const uint drawList = g_push.instance & 0xFFu;
    const bool coatedPass = (g_push.frameBuffer & MEOW2_COATED_PASS) != 0;
    const CullConstants cull = loadElement<CullConstants>(frame.cullBuffer, (g_push.instance >> 8) & 0xFFu);
    const uint listIndex = cull.listBase + drawList;
    RWByteAddressBuffer tasks = ResourceDescriptorHeap[frame.taskBuffer];
    RWByteAddressBuffer counts = ResourceDescriptorHeap[frame.taskCounts];
    const uint itemCount = min(counts.Load((MEOW2_TASK_COUNT_ITEMS + listIndex) * 4), frame.taskCapacity);
    const uint itemIndex = groupId.y * MEOW2_TASK_GROUPS_X + groupId.x; // 2D past 65535 groups (csTaskArgs)

    bool visible = false;
    bool hidden = false;
    TaskItem item = (TaskItem)0;
    uint meshletIndex = 0;
    uint triangles = 0;
    if (itemIndex < itemCount)
    {
        item = tasks.Load<TaskItem>((listIndex * frame.taskCapacity + itemIndex) * sizeof(TaskItem));
        if (thread == 0)
        {
            s_payload.instance = item.instance;
        }
        const bool drawnAlready = coatedPass && item.mask != 0xFFFFFFFFu;
        if (thread < item.meshletCount && (item.mask & (1u << thread)) != 0 && !drawnAlready)
        {
            const Instance instance = loadInstance(g_push.instanceBuffer, frame.instanceInfoBuffer, item.instance);
            const MeshDraw mesh = loadElement<MeshDraw>(g_push.userData, instance.mesh);
            meshletIndex = item.firstMeshlet + thread;
            const Meshlet meshlet = loadElement<Meshlet>(mesh.meshletBuffer, meshletIndex);
            if ((mesh.flags & MEOW2_MESH_DEFORMED) != 0)
            {
                visible = true;
            }
            else if (meshletVisible(cull, instance, meshlet, drawList))
            {
                hidden = !coatedPass && (cull.flags & MEOW2_CULL_TEST_DEPTH) != 0 && meshletHidden(cull, instance, meshlet);
                visible = !hidden;
            }
            triangles = meshlet.triangleCount;
        }
    }
    s_visible[thread] = visible ? 1 : 0;
    s_triangles[thread] = visible ? triangles : 0;
    s_hidden[thread] = hidden ? 1 : 0;
    GroupMemoryBarrierWithGroupSync();

    uint slot = 0;
    uint survivors = 0;
    uint drawnTriangles = 0;
    uint hiddenMask = 0;
    for (uint k = 0; k < MEOW2_TASK_MESHLETS; ++k)
    {
        slot += k < thread ? s_visible[k] : 0;
        survivors += s_visible[k];
        drawnTriangles += s_triangles[k];
        hiddenMask |= s_hidden[k] << k;
    }
    if (visible)
    {
        s_payload.meshlets[slot] = meshletIndex;
    }
    if (thread == 0 && survivors > 0 && !coatedPass) // counted once
    {
        counts.InterlockedAdd(MEOW2_TASK_COUNT_MESHLETS * 4, survivors);
        counts.InterlockedAdd(MEOW2_TASK_COUNT_TRIANGLES * 4, drawnTriangles);
    }
    if (thread == 0 && hiddenMask != 0)
    {
        if ((cull.flags & MEOW2_CULL_REMEMBER) != 0)
        {
            uint retry = 0;
            const uint retryList = MEOW2_DRAW_LIST_SLOTS + drawList;
            counts.InterlockedAdd((MEOW2_TASK_COUNT_ITEMS + retryList) * 4, 1, retry);
            if (retry < frame.taskCapacity) // always: each TaskItem is in the second list at most once
            {
                item.mask = hiddenMask;
                tasks.Store<TaskItem>((retryList * frame.taskCapacity + retry) * sizeof(TaskItem), item);
            }
        }
        else
        {
            counts.InterlockedAdd(MEOW2_TASK_COUNT_MESHLETS_HIDDEN * 4, countbits(hiddenMask));
        }
    }
    GroupMemoryBarrierWithGroupSync(); // every slot of the payload is written before it's handed on
    DispatchMesh(survivors, 1, 1, s_payload);
}

/// The meshlet path's mesh shader: one group per meshlet, one thread per vertex and per triangle. Vertices are shaded
/// as vsMain shades them.
[outputtopology("triangle")]
[numthreads(128, 1, 1)]
void msMain(uint thread : SV_GroupThreadID, uint3 groupId : SV_GroupID, in payload TaskPayload payload,
            out vertices VertexOutput outVertices[MEOW2_MESHLET_MAX_VERTICES],
            out indices uint3 outTriangles[MEOW2_MESHLET_MAX_TRIANGLES])
{
    const uint meshletIndex = payload.meshlets[groupId.x];
    const Instance instance = loadInstance(g_push.instanceBuffer, frameConstants().instanceInfoBuffer, payload.instance);
    const MeshDraw mesh = loadElement<MeshDraw>(g_push.userData, instance.mesh);
    const Meshlet meshlet = loadElement<Meshlet>(mesh.meshletBuffer, meshletIndex);
    SetMeshOutputCounts(meshlet.vertexCount, meshlet.triangleCount);
    if (thread < meshlet.vertexCount)
    {
        const uint index = loadElement<uint>(mesh.meshletVertexBuffer, meshlet.firstVertex + thread);
        VertexOutput output = shadeStoredVertex(payload.instance, instance, mesh, index);
#if DEBUG_VIEW == 1
        output.meshlet = meshletIndex;
#endif
        outVertices[thread] = output;
    }
    if (thread < meshlet.triangleCount)
    {
        const uint packed = loadElement<uint>(mesh.meshletTriangleBuffer, meshlet.firstTriangle + thread);
        outTriangles[thread] = uint3(packed & 255, (packed >> 8) & 255, (packed >> 16) & 255);
    }
}

/// A texture of a material, or `fallback` when it has none (index 0).
float4 sampleMaterial(uint texture, uint sampler, float2 uv, float4 fallback)
{
    if (texture == 0)
    {
        return fallback;
    }
    // The index differs between draws, so it's marked non-uniform for drivers that need to know.
    Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(texture)];
    return image.SampleBias(heapSampler(NonUniformResourceIndex(sampler)), uv, frameConstants().jitter.z);
}

/// A normal map's normal in world space. Tangent space: X along +U, Y along the bitangent (towards decreasing V, glTF's
/// +Y up), Z the normal. Only X and Y are read: BC5 normal maps keep just those two, so Z is rebuilt from them (a unit
/// vector facing out of the surface). For uncompressed maps it's the same Z, up to rounding.
/// `tangent`: at a right angle to the normal. `bitangentSign`: which way the bitangent goes.
float3 mappedNormal(uint texture, uint sampler, float2 uv, float scale, float3 normal, float3 tangent, float bitangentSign)
{
    float3 local;
    local.xy = sampleMaterial(texture, sampler, uv, float4(0.5, 0.5, 1, 1)).xy * 2.0 - 1.0;
    local.z = sqrt(saturate(1.0 - dot(local.xy, local.xy)));
    local.xy *= scale;
    const float3 bitangent = cross(normal, tangent) * bitangentSign;
    return normalize(local.x * tangent + local.y * bitangent + local.z * normal);
}

/// Fills in what a coated material puts on a surface: its MaterialCoating and textures. The mesh's normal is the coat's
/// unless it has a map of its own: a coat levels out the bumps under it.
void applyCoating(MaterialCoating coating, float2 uv, float3 meshNormal, float3 tangent, float bitangentSign,
                  inout Surface surface)
{
    const float4 white = float4(1, 1, 1, 1);
    surface.coat = coating.coat.x * sampleMaterial(coating.coatTexture, coating.coatSampler,
                                                   transformUv(coating.coatUv0, coating.coatUv1, uv), white).r;
    surface.coatRoughness =
        clamp(coating.coat.y * sampleMaterial(coating.coatRoughnessTexture, coating.coatRoughnessSampler,
                                              transformUv(coating.coatRoughnessUv0, coating.coatRoughnessUv1, uv), white).g,
              0.045, 1.0);
    surface.coatNormal = meshNormal;
    if (coating.coatNormalTexture != 0)
    {
        surface.coatNormal =
            mappedNormal(coating.coatNormalTexture, coating.coatNormalSampler,
                         transformUv(coating.coatNormalUv0, coating.coatNormalUv1, uv), coating.coat.z, meshNormal,
                         normalize(tangent - meshNormal * dot(meshNormal, tangent)), bitangentSign);
    }
    surface.sheenColor = coating.sheen.rgb *
                         sampleMaterial(coating.sheenColorTexture, coating.sheenColorSampler,
                                        transformUv(coating.sheenColorUv0, coating.sheenColorUv1, uv), white).rgb;
    surface.sheenRoughness =
        clamp(coating.sheen.w * sampleMaterial(coating.sheenRoughnessTexture, coating.sheenRoughnessSampler,
                                               transformUv(coating.sheenRoughnessUv0, coating.sheenRoughnessUv1, uv), white).a,
              0.1, 1.0);
    const float specular = coating.specular.w *
                           sampleMaterial(coating.specularTexture, coating.specularSampler,
                                          transformUv(coating.specularUv0, coating.specularUv1, uv), white).a;
    const float3 headOn = coating.specular.rgb *
                          sampleMaterial(coating.specularColorTexture, coating.specularColorSampler,
                                         transformUv(coating.specularColorUv0, coating.specularColorUv1, uv), white).rgb;
    surface.f0 = min(headOn, 1.0) * specular;
    surface.f90 = specular;
}

/// Whether psMain draws glass. Only psGlass and psGlassMotion set it, so the compiler drops all of glass elsewhere.
static bool g_glass = false;

/// Whether this surface is mixed with what's behind it: drawn after the fog pass, so it fogs itself.
static bool g_blended = false;

/// A smooth lookup of one level: a cubic B-spline from four bilinear samples (Sigg and Hadwiger 2005). Bilinear alone
/// would show the small levels' texels as squares.
float3 smoothLevel(Texture2D<float4> picture, SamplerState clamped, float2 uv, float2 levelSize, float level)
{
    const float2 at = uv * levelSize - 0.5;
    const float2 texel = floor(at);
    const float2 f = at - texel;
    const float2 g = 1.0 - f;
    const float2 w0 = g * g * g / 6.0;
    const float2 w1 = (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0;
    const float2 w3 = f * f * f / 6.0;
    const float2 low = w0 + w1;
    const float2 high = 1.0 - low;
    const float2 a = (texel - 0.5 + w1 / low) / levelSize;
    const float2 b = (texel + 1.5 + w3 / high) / levelSize;
    return low.y * (low.x * picture.SampleLevel(clamped, a, level).rgb +
                    high.x * picture.SampleLevel(clamped, float2(b.x, a.y), level).rgb) +
           high.y * (low.x * picture.SampleLevel(clamped, float2(a.x, b.y), level).rgb +
                     high.x * picture.SampleLevel(clamped, b, level).rgb);
}

/// The picture behind glass, blurred as much as a level of it (0: as it is; between two levels, between them).
float3 blurredPicture(Texture2D<float4> picture, SamplerState clamped, float2 uv, float level)
{
    uint width;
    uint height;
    uint levels;
    picture.GetDimensions(0, width, height, levels);
    level = clamp(level, 0.0, float(levels - 1));
    const float lower = min(floor(level), max(float(levels) - 2.0, 0.0));
    const float share = level - lower;
    const float2 size = float2(width, height);
    float3 light = lower == 0.0 ? picture.SampleLevel(clamped, uv, 0.0).rgb
                                : smoothLevel(picture, clamped, uv, max(floor(size / exp2(lower)), 1.0), lower);
    if (share > 0.0)
    {
        const float3 blurrier =
            smoothLevel(picture, clamped, uv, max(floor(size / exp2(lower + 1.0)), 1.0), lower + 1.0);
        light = lerp(light, blurrier, share);
    }
    return light;
}

/// Where a position in the instances' space is in the picture, 0..1, Y down.
float2 pictureUv(FrameConstants frame, float3 position)
{
    const float4 clip =
        mul(float4(position - frame.cameraPosition.xyz, 1.0), MEOW2_ROWS(frame, viewProjectionRelative));
    return clip.xy / max(clip.w, 1e-6) * float2(0.5, -0.5) + 0.5;
}

/// The light that reaches the eye through glass, exposed: what's behind it, bent by the index of refraction, blurred by
/// the roughness and tinted by the base colour and by what the glass inside takes away (glTF's KHR_materials_volume).
///
/// Only what's on screen can be seen through it, and no other glass. Without the picture, the surroundings show.
/// `depth`: the glass' own; `thickness`: in the world's units.
float3 lightThrough(FrameConstants frame, Surface surface, LightTerms terms, MaterialGlass glass, float depth,
                    float thickness)
{
    const float3 onward = thickness > 0.0 ? refract(-terms.view, surface.normal, 1.0 / glass.ior) : -terms.view;
    // An index of 1 is air: nothing bends, and nothing blurs either.
    const float blur = surface.roughness <= 0.045 ? 0.0 : surface.roughness * saturate(glass.ior * 2.0 - 2.0);
    float3 behind;
    const uint index = uint(frame.skyColor.w);
    if (index != 0)
    {
        const Texture2D<float4> picture = ResourceDescriptorHeap[index];
        const SamplerState clamped = heapSampler(uint(frame.previousCameraPosition.w));
        // The picture's own size, not frame.viewport: not everyone who draws a scene sets that (the golden tests don't).
        uint width;
        uint height;
        picture.GetDimensions(width, height);
        const float2 size = float2(width, height);
        // By how far the way out is from the way in, so glass that bends nothing shows each pixel exactly.
        const float2 here = (float2(surface.pixel) + 0.5) / size;
        float2 uv = here;
        if (thickness > 0.0)
        {
            uv += pictureUv(frame, surface.position + onward * thickness) - pictureUv(frame, surface.position);
            uv = clamp(uv, 0.5 / size, 1.0 - 0.5 / size);
            if (picture.Load(int3(uv * size, 0)).a > depth)
            {
                uv = here; // something in front of the glass is there
            }
        }
        behind = blurredPicture(picture, clamped, uv, blur * log2(size.y));
    }
    else
    {
        behind = skyReflection(frame, onward, blur) * frame.sunColor.w;
    }
    if (glass.attenuation.w > 0.0)
    {
        behind *= pow(max(glass.attenuation.rgb, 1e-6), thickness / glass.attenuation.w);
    }
    const float3 f0 = lerp(surface.f0, surface.baseColor, surface.metallic);
    const float3 reflected = saturate(environmentBrdf(f0, terms.f90, terms.nDotV, surface.roughness));
    return behind * surface.baseColor * (1.0 - reflected) *
           (surface.transmission * (1.0 - surface.metallic) * terms.underCoat * terms.underSheen);
}

/// The sun's shadow casters (depth only, no colour target): only alpha-masked materials need a pixel shader, to cut out
/// what their alpha says is empty, so leaves and fences cast the shadow of their shape, not of their quads.
void psShadow(VertexOutput input)
{
    const FrameConstants frame = frameConstants();
    if (input.material >= frame.materialCount)
    {
        return;
    }
    const MaterialData material = loadElement<MaterialData>(frame.materialBuffer, input.material);
    if ((material.flags & MEOW2_MATERIAL_ALPHA_MASK) == 0)
    {
        return;
    }
    const float alpha = input.color.a * material.baseColorFactor.a *
                        sampleMaterial(material.baseColorTexture, material.baseColorSampler,
                                       transformUv(material.baseColorUv0, material.baseColorUv1, input.uv),
                                       float4(1, 1, 1, 1))
                            .a;
    if (alpha < material.parameters.x)
    {
        discard;
    }
}

#if GBUFFER
/// The G-buffer variant's targets (GpuScene's G-buffer textures, in this order).
struct GBufferOutput
{
    float4 albedo : SV_Target0;   ///< rgb: base colour (an sRGB target); a: 1, or 0 under a clear coat.
    float4 normal : SV_Target1;   ///< xyz: the shading normal; w: the x of a clear coat's normal, octahedral.
    float4 material : SV_Target2; ///< r: metallic, g: roughness, b: occlusion, a: a clear coat's roughness.
    float4 emissive : SV_Target3; ///< rgb: emitted light; a: the y of a clear coat's normal.
    float2 motion : SV_Target4;   ///< How far the surface moved since last frame, in normalised device coordinates.
};

GBufferOutput psMain(VertexOutput input, bool frontFace : SV_IsFrontFace)
#else
float4 psMain(VertexOutput input, bool frontFace : SV_IsFrontFace) : SV_Target
#endif
{
#if DEBUG_VIEW == 2
    // The wireframe overlay (a line-fill pipeline): every edge in the bright accent, whatever the material.
    return float4(c_wireColor, 1.0);
#endif
    const FrameConstants frame = frameConstants();

    float4 baseColor = input.color;
    float metallic = 0.0;
    float roughness = 0.5;
    float occlusion = 1.0;
    float3 emissive = float3(0.0, 0.0, 0.0);
    float3 normal = normalize(input.normal);
    float3 tangent = input.tangent.xyz;
    float bitangentSign = input.tangent.w;
    // Back faces of double-sided surfaces are lit from their own side. A mirrored triangle's front face shows up as a
    // back face to the rasterizer, so the instance's flag is taken into account.
    const bool facing = frontFace != ((input.mirrored & 1) != 0);
    if (!facing)
    {
        normal = -normal;
        tangent = -tangent;
        bitangentSign = -bitangentSign;
    }

    const float3 geometricNormal = normal;
    uint coating = 0;
    uint glassRecord = 0;
#if DEBUG_VIEW == 1
    float mipLevel = -1.0; // no base colour texture
#endif
    if (input.material < frame.materialCount)
    {
        const MaterialData material = loadElement<MaterialData>(frame.materialBuffer, input.material);
#if DEBUG_VIEW == 1
        if (material.baseColorTexture != 0)
        {
            const Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(material.baseColorTexture)];
            mipLevel = image.CalculateLevelOfDetail(
                heapSampler(NonUniformResourceIndex(material.baseColorSampler)),
                transformUv(material.baseColorUv0, material.baseColorUv1, input.uv));
        }
#endif
        float3 missing = 0.0; // what a missing texture glows with
        baseColor *= material.baseColorFactor *
                     sampleMaterial(material.baseColorTexture, material.baseColorSampler,
                                    transformUv(material.baseColorUv0, material.baseColorUv1, input.uv), float4(1, 1, 1, 1));
        if ((material.flags & MEOW2_MATERIAL_MISSING_TEXTURE) != 0)
        {
            const CullConstants cull = loadElement<CullConstants>(frame.cullBuffer, 0);
            const uint instance = input.mirrored >> 1;
            const InstanceInfo info = loadElement<InstanceInfo>(frame.instanceInfoBuffer, instance);
            missing = missingTexture(loadElement<InstanceTransform>(cull.instanceBuffer, instance),
                                     loadElement<MeshDraw>(cull.meshBuffer, info.mesh), input.worldPosition,
                                     ddx(input.worldPosition), ddy(input.worldPosition));
            baseColor = float4(missing, 1.0);
        }
        if ((material.flags & MEOW2_MATERIAL_ALPHA_MASK) != 0 && baseColor.a < material.parameters.x)
        {
            discard;
        }
        // glTF packs roughness in G and metallic in B.
        const float4 metalRough = sampleMaterial(
            material.metallicRoughnessTexture, material.metallicRoughnessSampler,
            transformUv(material.metallicRoughnessUv0, material.metallicRoughnessUv1, input.uv), float4(1, 1, 1, 1));
        metallic = material.parameters.y * metalRough.b;
        roughness = material.parameters.z * metalRough.g;
        const float ao = sampleMaterial(material.occlusionTexture, material.occlusionSampler,
                                        transformUv(material.occlusionUv0, material.occlusionUv1, input.uv),
                                        float4(1, 1, 1, 1)).r;
        occlusion = 1.0 + material.emissiveFactor.w * (ao - 1.0);
        emissive = material.emissiveFactor.rgb *
                   sampleMaterial(material.emissiveTexture, material.emissiveSampler,
                                  transformUv(material.emissiveUv0, material.emissiveUv1, input.uv), float4(1, 1, 1, 1)).rgb +
                   missing;
        if (material.normalTexture != 0)
        {
            tangent = normalize(tangent - normal * dot(normal, tangent)); // re-orthogonalised after interpolation
            normal = mappedNormal(material.normalTexture, material.normalSampler,
                                  transformUv(material.normalUv0, material.normalUv1, input.uv), material.parameters.w,
                                  normal, tangent, bitangentSign);
        }
        if (material.glow != 0)
        {
            const MaterialGlow glow = heapBuffer(frame.materialBuffer).Load<MaterialGlow>(material.glow);
            const float3 toCamera = normalize(frame.cameraPosition.xyz - input.worldPosition);
            const float edge = any(glow.edge.rgb > 0.0) ? pow(1.0 - saturate(dot(normal, toCamera)), glow.edge.w) : 0.0;
            float grid = 0.0;
            if (any(glow.grid.rgb > 0.0))
            {
                const CullConstants cull = loadElement<CullConstants>(frame.cullBuffer, 0);
                grid = gridCoverage(loadElement<InstanceTransform>(cull.instanceBuffer, input.mirrored >> 1),
                                    input.worldPosition, ddx(input.worldPosition), ddy(input.worldPosition),
                                    geometricNormal, glow.grid.w, glow.gridWidth);
            }
            float3 light = glow.edge.rgb * edge + glow.grid.rgb * grid;
            if ((material.flags & (MEOW2_MATERIAL_BLEND | MEOW2_MATERIAL_IGNORE_ALPHA)) == MEOW2_MATERIAL_BLEND)
            {
                // Blending multiplies by alpha, and a shield that's only its outline has none: the surface is as solid
                // as it glows, and the light is as bright as it would be on a solid one.
                baseColor.a = lerp(baseColor.a, 1.0, max(edge, grid));
                light /= max(baseColor.a, 1e-4);
            }
            emissive += light;
        }
        coating = material.coating;
        glassRecord = material.glass;
        g_blended = (material.flags & MEOW2_MATERIAL_BLEND) != 0;
        if ((material.flags & MEOW2_MATERIAL_BLEND) == 0 || (material.flags & MEOW2_MATERIAL_IGNORE_ALPHA) != 0)
        {
            baseColor.a = 1.0;
        }
    }
    else
    {
        // No material (test scenes of many cubes): a colour from the index, so neighbours differ.
        const uint hash = input.material * 2654435761u;
        baseColor = float4(float3(hash & 255, (hash >> 8) & 255, (hash >> 16) & 255) / 255.0, 1.0);
    }

    roughness = clamp(roughness, 0.045, 1.0); // a perfect mirror would turn the sun into a single bright pixel
#if GBUFFER
    // Deferred: the surface goes into the G-buffer, and Deferred.hlsl's psLighting shades it with the same
    // lightSurface(). No position: lighting rebuilds it from depth.
    GBufferOutput gbuffer;
    gbuffer.albedo = float4(baseColor.rgb, 1.0);
    gbuffer.normal = float4(normal, 1.0);
    gbuffer.material = float4(metallic, roughness, occlusion, 1.0);
    gbuffer.emissive = float4(emissive, 1.0);
    if (coating != 0)
    {
        // Reflections are traced from the G-buffer, before the coated pass: they need to know which way the coat faces.
        Surface coated = (Surface)0;
        applyCoating(heapBuffer(frame.materialBuffer).Load<MaterialCoating>(coating), input.uv, geometricNormal,
                     input.tangent.xyz * (facing ? 1.0 : -1.0), bitangentSign, coated);
        if (coated.coat > 0.0)
        {
            const float2 coatNormal = octahedralUv(coated.coatNormal);
            gbuffer.albedo.a = 0.0;
            gbuffer.normal.a = coatNormal.x;
            gbuffer.material.a = coated.coatRoughness;
            gbuffer.emissive.a = coatNormal.y;
        }
    }
    gbuffer.motion = motionSince(frame, input.position.xy, input.previousClip);
    return gbuffer;
#else
    Surface surface;
    surface.baseColor = baseColor.rgb;
    surface.metallic = metallic;
    surface.roughness = roughness;
    surface.occlusion = occlusion;
    surface.emissive = emissive;
    surface.normal = normal;
    surface.position = input.worldPosition;
    surface.pixel = uint2(input.position.xy);
    clearCoating(surface);
    if (coating != 0)
    {
        applyCoating(heapBuffer(frame.materialBuffer).Load<MaterialCoating>(coating), input.uv, geometricNormal,
                     input.tangent.xyz * (facing ? 1.0 : -1.0), bitangentSign, surface);
    }
    if ((g_push.frameBuffer & MEOW2_COATED_PASS) != 0)
    {
        // Over deferred lighting, whose shadows, occlusion and reflections are of these surfaces.
        useScreenResults(loadElement<DeferredInputs>(uint(frame.jitter.w), 0));
    }
    MaterialGlass glass = (MaterialGlass)0;
    if (g_glass)
    {
        glass = heapBuffer(frame.materialBuffer).Load<MaterialGlass>(glassRecord);
        surface.transmission =
            glass.transmission * sampleMaterial(glass.transmissionTexture, glass.transmissionSampler,
                                                transformUv(glass.transmissionUv0, glass.transmissionUv1, input.uv),
                                                float4(1, 1, 1, 1)).r;
    }
    const LightTerms terms = lightSurface(frame, surface);
    const float3 view = terms.view;
    // Exposed, in linear light: the tone curve is its own pass (ToneMap.hlsl).
    const float3 color = sumLight(frame, surface, terms);
#if DEBUG_VIEW == 1
    // Debug views: one property instead of the shaded colour. Written as display values; the debug tone-map pass shows
    // them without the tone curve. Lighting views keep the exposure, like the scene.
    const float3 white = float3(1.0, 1.0, 1.0);
    switch (frame.debugView)
    {
        case MEOW2_DEBUG_VIEW_TRIANGLES:
            return float4(hashColor(input.triangleIndex) * (0.6 + 0.4 * saturate(dot(normal, view))), 1.0);
        case MEOW2_DEBUG_VIEW_INSTANCES:
            return float4(hashColor(input.instance), 1.0);
        case MEOW2_DEBUG_VIEW_MESHLETS:
            if (input.meshlet == c_noMeshlet)
            {
                return float4(0.25, 0.25, 0.25, 1.0); // drawn by the indirect path: no meshlets
            }
            // Mixed with the instance, so two copies of a mesh side by side don't look the same.
            return float4(hashColor(input.meshlet ^ (input.instance * 7919u)) * (0.6 + 0.4 * saturate(dot(normal, view))),
                          1.0);
        case MEOW2_DEBUG_VIEW_MATERIALS:
            return float4(hashColor(input.material), 1.0);
        case MEOW2_DEBUG_VIEW_OVERDRAW:
            return float4(0.0625, 0.0625, 0.0625, 1.0); // 1/16 per layer, added up by the additive pipelines
        case MEOW2_DEBUG_VIEW_DEPTH:
        {
            // Reversed infinite Z: depth = near / distance, and the projection's [3][2] is near.
            const float nearZ = frame.projectionRow3.z;
            const float distance = nearZ / max(input.position.z, 1e-7);
            const float shade = 1.0 - saturate(log2(max(distance / nearZ, 1.0)) / 16.0);
            return float4(shade, shade, shade, 1.0);
        }
        case MEOW2_DEBUG_VIEW_GEOMETRY_NORMAL:
            return float4(geometricNormal * 0.5 + 0.5, 1.0);
        case MEOW2_DEBUG_VIEW_SHADING_NORMAL:
            return float4(normal * 0.5 + 0.5, 1.0);
        case MEOW2_DEBUG_VIEW_TANGENT:
            return float4(normalize(tangent) * 0.5 + 0.5, 1.0);
        case MEOW2_DEBUG_VIEW_UV:
            return float4(frac(input.uv), 0.0, 1.0);
        case MEOW2_DEBUG_VIEW_MIP_LEVEL:
        {
            if (mipLevel < 0.0)
            {
                return float4(c_noneColor, 1.0); // no texture
            }
            return float4(mipColor(mipLevel), 1.0);
        }
        case MEOW2_DEBUG_VIEW_BASE_COLOR:
            return float4(baseColor.rgb, 1.0);
        case MEOW2_DEBUG_VIEW_METALLIC:
            return float4(white * metallic, 1.0);
        case MEOW2_DEBUG_VIEW_ROUGHNESS:
            return float4(white * roughness, 1.0);
        case MEOW2_DEBUG_VIEW_OCCLUSION:
            return float4(white * occlusion, 1.0);
        case MEOW2_DEBUG_VIEW_EMISSIVE:
            return float4(emissive, 1.0);
        case MEOW2_DEBUG_VIEW_ALPHA:
            return float4(white * baseColor.a, 1.0);
        case MEOW2_DEBUG_VIEW_LIGHTING:
        {
            // A white dielectric under the same light: diffuse plus a 4 % specular.
            const float3 whiteFresnel = fresnelSchlick(float3(0.04, 0.04, 0.04), 1.0, terms.vDotH);
            const float3 lit = ((1.0 - whiteFresnel) / c_pi + whiteFresnel * distributionGgx(terms.nDotH, terms.alpha) *
                                                                  visibilitySmithGgx(terms.nDotL, terms.nDotV, terms.alpha)) *
                                   terms.sun * terms.nDotL +
                               terms.skyDiffuse * occlusion;
            Surface plain = surface;
            clearCoating(plain);
            LightTerms local = terms;
            local.f90 = 1.0;
            local.underCoat = 1.0;
            local.underSheen = 1.0;
            addLocalLights(frame, plain, float3(1.0, 1.0, 1.0), float3(0.04, 0.04, 0.04), local);
            return float4((lit + local.localDiffuse + local.localSpecular) * frame.sunColor.w, 1.0);
        }
        case MEOW2_DEBUG_VIEW_DIFFUSE:
            return float4((terms.sunDiffuse + terms.ambientDiffuse + terms.localDiffuse) * frame.sunColor.w, 1.0);
        case MEOW2_DEBUG_VIEW_SPECULAR:
            return float4((terms.sunSpecular + terms.ambientSpecular + terms.localSpecular) * frame.sunColor.w, 1.0);
        case MEOW2_DEBUG_VIEW_BOUNCED:
        case MEOW2_DEBUG_VIEW_PROBES: // the probes themselves are drawn over it
            return float4(terms.bounced * frame.sunColor.w, 1.0);
        case MEOW2_DEBUG_VIEW_LIGHTS:
        {
            // What addLocalLights() loops over at this pixel: the tile's lights within its depth bin's range.
            uint count = 0;
            if (frame.lightCount != 0)
            {
                const uint range = lightBinRange(frame, surface.position);
                const uint first = range & 0xFFFF;
                const uint last = range >> 16;
                for (uint word = first / 32; first <= last && word <= last / 32; ++word)
                {
                    count += countbits(lightMask(frame, surface.pixel, word, first, last));
                }
            }
            return float4(lightCountColor(count) * (0.5 + 0.5 * saturate(dot(normal, view))), 1.0);
        }
        case MEOW2_DEBUG_VIEW_CASCADES:
        {
            if (frame.shadowBuffer == 0)
            {
                return float4(0.25, 0.25, 0.25, 1.0); // no shadows
            }
            const ShadowConstants shadows = loadElement<ShadowConstants>(frame.shadowBuffer, 0);
            const float3 colors[5] = {float3(1.0, 0.25, 0.2), float3(0.3, 0.9, 0.3), float3(0.3, 0.5, 1.0),
                                      float3(1.0, 0.9, 0.2), float3(0.4, 0.4, 0.4)};
            const uint index = min(shadowCascadeIndex(frame, shadows, input.worldPosition), 4u);
            const float lit = sunShadow(frame, input.worldPosition, normal, uint2(input.position.xy));
            return float4(colors[index] * (0.35 + 0.65 * lit), 1.0); // grey past the last cascade
        }
        case MEOW2_DEBUG_VIEW_BLACK:
            return float4(0.0, 0.0, 0.0, 1.0);
        default:
            break;
    }
#endif
    if (g_glass)
    {
        const float3 scales = axisScales(
            loadInstance(g_push.instanceBuffer, frame.instanceInfoBuffer, g_push.instance)); // glass: a draw each
        const float thickness =
            glass.thickness * (scales.x + scales.y + scales.z) / 3.0 *
            sampleMaterial(glass.thicknessTexture, glass.thicknessSampler,
                           transformUv(glass.thicknessUv0, glass.thicknessUv1, input.uv), float4(1, 1, 1, 1)).g;
        // The picture behind has the fog in front of it already; the glass's own light doesn't.
        float3 own = color;
        if (fogIndex(frame) != 0)
        {
            const FogSeen fog = fogInFrontOf(frame, input.worldPosition);
            own = color * fog.through + fog.light * ((1.0 - surface.transmission) * frame.sunColor.w);
        }
        // Likewise the nebulas: they are in the picture behind, but still hide the glass's own light.
        own *= nebulaThrough(frame.nebulas, input.position.xy * frame.viewport.zw,
                             mul(float4(input.worldPosition, 1.0), MEOW2_ROWS(frame, view)).z);
        float3 seen = own + lightThrough(frame, surface, terms, glass, input.position.z, thickness);
        if (baseColor.a < 1.0 && uint(frame.skyColor.w) != 0)
        {
            // Blended glass: it replaces what's behind it in the target, so it's mixed here.
            const Texture2D<float4> picture = ResourceDescriptorHeap[uint(frame.skyColor.w)];
            seen = lerp(picture.Load(int3(surface.pixel, 0)).rgb, seen, baseColor.a);
        }
        return float4(seen, 1.0);
    }
    float alpha = baseColor.a;
    if (g_blended && frame.nebulas != 0)
    {
        // The nebulas are in the picture already, so a surface inside or behind one is thinned by what's in front.
        alpha *= nebulaThrough(frame.nebulas, input.position.xy * frame.viewport.zw,
                               mul(float4(input.worldPosition, 1.0), MEOW2_ROWS(frame, view)).z);
    }
    if (g_blended && fogIndex(frame) != 0)
    {
        const FogSeen fog = fogInFrontOf(frame, input.worldPosition);
        return float4(color * fog.through + fog.light * frame.sunColor.w, alpha);
    }
    return float4(color, alpha);
#endif
}

#if GBUFFER
// The entries exist in every variant of the shader; glass is always shaded where it's drawn, never through the G-buffer.
float4 psGlass(VertexOutput input) : SV_Target
{
    discard;
    return float4(input.color.rgb * 0.0, 0.0);
}

float4 psGlassMotion(GlassVertex input) : SV_Target
{
    discard;
    return float4(input.vertex.color.rgb * 0.0, 0.0);
}

float4 psBlendMotion(GlassVertex input) : SV_Target
{
    discard;
    return float4(input.vertex.color.rgb * 0.0, 0.0);
}
#else
/// Glass and liquids: lit like everything else, plus what's seen through them.
float4 psGlass(VertexOutput input, bool frontFace : SV_IsFrontFace) : SV_Target
{
    g_glass = true;
    return psMain(input, frontFace);
}

/// How much of a blended surface must be seen for its pixel to move with it. Little: a glowing line far away covers a
/// hundredth of its pixel and still shows.
#define MEOW2_BLEND_MOTION_ALPHA 0.01

/// psGlassMotion's targets.
struct GlassOutput
{
    float4 color : SV_Target0;  ///< As psGlass's.
    float2 motion : SV_Target1; ///< As the G-buffer's: glass writes depth, so its motion must go with it.
};

/// The same over deferred lighting, with motion vectors for temporal anti-aliasing.
GlassOutput psGlassMotion(GlassVertex input, bool frontFace : SV_IsFrontFace)
{
    g_glass = true;
    GlassOutput output;
    output.color = psMain(input.vertex, frontFace);
    output.motion = motionSince(frameConstants(), input.vertex.position.xy, input.before);
    return output;
}

/// psBlendMotion's targets. Both are blended by their own alpha.
struct BlendOutput
{
    float4 color : SV_Target0;  ///< As psMain's.
    float4 motion : SV_Target1; ///< xy: as the G-buffer's; w: 1 to replace what's there, 0 to keep it.
};

/// A blended surface over deferred lighting, with its motion where it can be seen: without it, temporal anti-aliasing
/// looks for it where the surface behind was, and thin glowing lines fade away as the camera flies (#374). A pixel has
/// one motion, so a surface seen only faintly leaves the one of what shines through.
BlendOutput psBlendMotion(GlassVertex input, bool frontFace : SV_IsFrontFace)
{
    BlendOutput output;
    output.color = psMain(input.vertex, frontFace);
    float2 motion = motionSince(frameConstants(), input.vertex.position.xy, input.before);
    // Zero means nothing was drawn here (csMotion in TemporalAA.hlsl), and over the sky there's no depth to tell.
    motion.x = all(motion == 0.0) ? 1e-6 : motion.x;
    output.motion = float4(motion, 0.0, output.color.a > MEOW2_BLEND_MOTION_ALPHA ? 1.0 : 0.0);
    return output;
}
#endif

#if DEBUG_VIEW == 1
/// Whether an alpha-masked surface is cut away at this fragment (the cutoff of psShadow and the shading).
bool cutAway(VertexOutput input, FrameConstants frame)
{
    if (input.material >= frame.materialCount)
    {
        return false;
    }
    const MaterialData material = loadElement<MaterialData>(frame.materialBuffer, input.material);
    if ((material.flags & MEOW2_MATERIAL_ALPHA_MASK) == 0)
    {
        return false;
    }
    const float alpha = input.color.a * material.baseColorFactor.a *
                        sampleMaterial(material.baseColorTexture, material.baseColorSampler,
                                       transformUv(material.baseColorUv0, material.baseColorUv1, input.uv),
                                       float4(1, 1, 1, 1))
                            .a;
    return alpha < material.parameters.x;
}

/// The editor's picking: every fragment within MEOW2_PICK_RADIUS pixels of FrameConstants::pickPixel appends its
/// instance, depth and distance from that pixel to the pick buffer, so the CPU can sort what's under the cursor (what
/// covers the pixel itself first, then the nearest: reversed Z, the larger depth) and step through it. Drawn without a
/// depth test, so it sees what's hidden too, into a target nothing reads (the selection mask, cleared after it).
/// Everything else is discarded.
float4 psPick(VertexOutput input) : SV_Target
{
    const FrameConstants frame = frameConstants();
    const int2 pixel = int2(input.position.xy);
    const int2 target = int2(frame.pickPixel & 0xFFFFu, frame.pickPixel >> 16);
    if (frame.pickBuffer == 0 || any(abs(pixel - target) > MEOW2_PICK_RADIUS) || cutAway(input, frame))
    {
        discard;
    }
    RWByteAddressBuffer records = ResourceDescriptorHeap[frame.pickBuffer];
    uint slot;
    records.InterlockedAdd(0, 1, slot);
    if (slot < MEOW2_PICK_CAPACITY)
    {
        const int2 offset = pixel - target;
        records.Store4(MEOW2_PICK_HEADER_BYTES + slot * MEOW2_PICK_RECORD_BYTES,
                       uint4(input.instance, asuint(input.position.z), uint(dot(offset, offset)), 0));
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}

/// The selection outline's mask: 1 where a selected instance (MEOW2_INSTANCE_SELECTED) covers the pixel, drawn without
/// a depth test, so the outline also shows a selected object behind others. Everything else is discarded.
float4 psSelectionMask(VertexOutput input) : SV_Target
{
    const FrameConstants frame = frameConstants();
    const InstanceInfo info = loadElement<InstanceInfo>(frame.instanceInfoBuffer, input.instance);
    if ((info.flags & MEOW2_INSTANCE_SELECTED) == 0 || cutAway(input, frame))
    {
        discard;
    }
    return float4(1.0, 1.0, 1.0, 1.0);
}
#else
// The entries exist in every variant of the shader; only DEBUG_VIEW = 1 knows the instance index, so the others draw
// nothing (the editor builds its pick and mask pipelines from DEBUG_VIEW = 1).
float4 psPick(VertexOutput input) : SV_Target
{
    discard;
    return float4(input.color.rgb * 0.0, 0.0);
}

float4 psSelectionMask(VertexOutput input) : SV_Target
{
    discard;
    return float4(input.color.rgb * 0.0, 0.0);
}
#endif
