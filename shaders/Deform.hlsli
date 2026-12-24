// Skinning and morph targets: GpuDriven.hlsl's csDeform, which GpuScene runs before anything reads the vertices
// (GpuSceneDeform.cpp). Its output is an ordinary PackedVertex array, so drawing, shadows, picking and rays need nothing
// special for a mesh that bends.
#ifndef MEOW2_DEFORM_HLSLI
#define MEOW2_DEFORM_HLSLI

#include "Common.hlsli"
#include "Vertices.hlsli"

/// Math::packOctahedral. The direction needn't be normalised; one of length 0 becomes up.
uint packOctahedral(float3 direction)
{
    const float size = abs(direction.x) + abs(direction.y) + abs(direction.z);
    const float3 n = size > 0.0 ? direction / size : float3(0, 1, 0);
    float2 xy = n.xy;
    if (n.z < 0.0)
    {
        xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    }
    const int2 axes = int2(round(clamp(xy, -1.0, 1.0) * 32767.0));
    return (uint(axes.x) & 0xFFFFu) | (uint(axes.y) << 16);
}

/// Poses one mesh: one thread per vertex. g_push.userData holds the DeformConstants, g_push.instance which one.
///
/// The posed positions lie in a cube from -1 to 1, which the instance's transform (a scale and a move, no rotation)
/// puts into the world. So the box they're quantised in never changes, although the mesh's own does every frame, and
/// their normals and tangents are already the world's.
[numthreads(64, 1, 1)]
void csDeform(uint3 id : SV_DispatchThreadID)
{
    const ByteAddressBuffer input = heapBuffer(g_push.userData);
    const DeformConstants deform = input.Load<DeformConstants>(g_push.instance * sizeof(DeformConstants));
    const uint index = id.x;
    if (index >= deform.vertexCount)
    {
        return;
    }
    PackedVertex vertex = loadElement<PackedVertex>(deform.restVertices, index);
    float3 position = unpackPosition(vertex, deform.restCenter.xyz, deform.restExtents.xyz);
    float3 normal = unpackOctahedral(vertex.normal);
    float3 tangent = unpackOctahedral(vertex.tangent);
    for (uint m = 0; m < deform.morphCount; ++m)
    {
        const ActiveMorph active = input.Load<ActiveMorph>(deform.firstMorph + m * sizeof(ActiveMorph));
        const MorphDelta delta = loadElement<MorphDelta>(deform.morphs, active.morph * deform.vertexCount + index);
        position += active.weight * float3(delta.x, delta.y, delta.z);
        normal += active.weight * float3(f16tof32(delta.normalXy & 0xFFFF), f16tof32(delta.normalXy >> 16),
                                         f16tof32(delta.normalZTangentX & 0xFFFF));
        tangent += active.weight * float3(f16tof32(delta.normalZTangentX >> 16), f16tof32(delta.tangentYz & 0xFFFF),
                                          f16tof32(delta.tangentYz >> 16));
    }

    // The joints' matrices, blended by weight (linear blend skinning).
    DeformJoint blended = input.Load<DeformJoint>(deform.firstJoint);
    if (deform.influences != 0)
    {
        const VertexInfluences influences = loadElement<VertexInfluences>(deform.influences, index);
        const uint joints[4] = {influences.joints01 & 0xFFFF, influences.joints01 >> 16, influences.joints23 & 0xFFFF,
                                influences.joints23 >> 16};
        const uint weights[4] = {influences.weights01 & 0xFFFF, influences.weights01 >> 16,
                                 influences.weights23 & 0xFFFF, influences.weights23 >> 16};
        // Divided by their sum: rounding to 16 bits left it a little off 1, which would shift the vertex.
        const float total = float(weights[0] + weights[1] + weights[2] + weights[3]);
        if (total > 0.0)
        {
            blended.row0 = 0.0;
            blended.row1 = 0.0;
            blended.row2 = 0.0;
            for (uint j = 0; j < 4; ++j)
            {
                if (weights[j] != 0)
                {
                    const DeformJoint joint = input.Load<DeformJoint>(
                        deform.firstJoint + min(joints[j], deform.jointCount - 1) * sizeof(DeformJoint));
                    const float weight = float(weights[j]) / total;
                    blended.row0 += weight * joint.row0;
                    blended.row1 += weight * joint.row1;
                    blended.row2 += weight * joint.row2;
                }
            }
        }
    }
    const float4 rest = float4(position, 1.0);
    const float3 posed =
        float3(dot(blended.row0, rest), dot(blended.row1, rest), dot(blended.row2, rest)) * deform.scale;
    // Normals go through the cofactor matrix, as in worldNormal(). In a mirroring pose it points them inwards, and so
    // must the stored one: the instance's transform mirrors too, and worldNormal() turns it around.
    const float3 a = blended.row0.xyz;
    const float3 b = blended.row1.xyz;
    const float3 c = blended.row2.xyz;
    vertex.normal = packOctahedral(float3(dot(cross(b, c), normal), dot(cross(c, a), normal), dot(cross(a, b), normal)));
    vertex.tangent =
        packOctahedral(float3(dot(a, tangent), dot(b, tangent), dot(c, tangent)) * (deform.scale < 0.0 ? -1.0 : 1.0));
    const uint3 cell = uint3(round(saturate(posed * 0.5 + 0.5) * 65535.0));
    vertex.xy = cell.x | (cell.y << 16);
    vertex.z = cell.z | (vertex.z & 0x80000000u); // the bitangent's sign stays

    RWByteAddressBuffer output = ResourceDescriptorHeap[deform.output];
    const uint now = index * sizeof(PackedVertex);
    const uint before = (deform.vertexCount + index) * sizeof(PackedVertex);
    PackedVertex last = vertex;
    if (deform.fresh == 0)
    {
        last = output.Load<PackedVertex>(now);
    }
    output.Store<PackedVertex>(before, last);
    output.Store<PackedVertex>(now, vertex);
    if (deform.positions != 0)
    {
        // From the rounded position, so rays hit the surface that's drawn.
        RWByteAddressBuffer positions = ResourceDescriptorHeap[deform.positions];
        positions.Store3(index * 12, asuint(float3(cell) / 65535.0 * 2.0 - 1.0));
    }
}

#endif
