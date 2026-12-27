// Reading the vertices of GpuScene's meshes (PackedVertex, Math/Packing.h), for drawing them and for shading where a ray
// hits them.
#ifndef MEOW2_VERTICES_HLSLI
#define MEOW2_VERTICES_HLSLI

#include "Common.hlsli"

/// The inverse of Math::packOctahedral.
float3 unpackOctahedral(uint encoded)
{
    const int2 axes = int2(int(encoded << 16) >> 16, int(encoded) >> 16);
    float2 xy = max(float2(axes) / 32767.0, -1.0);
    const float z = 1.0 - abs(xy.x) - abs(xy.y);
    if (z < 0.0)
    {
        const float2 folded = (1.0 - abs(xy.yx)) * float2(xy.x >= 0.0 ? 1.0 : -1.0, xy.y >= 0.0 ? 1.0 : -1.0);
        xy = folded;
    }
    return normalize(float3(xy, z));
}

/// The inverse of Math::quantizePosition, for a position quantised in a box.
float3 unpackPosition(PackedVertex stored, float3 center, float3 extents)
{
    const float3 fraction = float3(stored.xy & 0xFFFF, stored.xy >> 16, stored.z & 0xFFFF) / 65535.0;
    return center - extents + fraction * 2.0 * extents;
}

/// A mesh's vertex.
float3 unpackPosition(PackedVertex stored, MeshDraw mesh)
{
    return unpackPosition(stored, mesh.boundsCenter.xyz, mesh.boundsExtents.xyz);
}

/// A vertex's texture coordinates.
float2 unpackUv(PackedVertex stored)
{
    return float2(f16tof32(stored.uv & 0xFFFF), f16tof32(stored.uv >> 16));
}

/// A vertex's linear colour.
float4 unpackColor(PackedVertex stored)
{
    return float4(stored.color & 255, (stored.color >> 8) & 255, (stored.color >> 16) & 255, stored.color >> 24) / 255.0;
}

/// One corner (0..2) of the triangle a ray hit.
PackedVertex hitVertex(MeshDraw mesh, uint primitive, uint corner)
{
    const uint index =
        loadElement<uint>(NonUniformResourceIndex(mesh.indexBuffer), mesh.firstIndex + primitive * 3 + corner);
    return loadElement<PackedVertex>(NonUniformResourceIndex(mesh.vertexBuffer), index);
}

/// A material's texture where a ray hit it, at a mip level; white without one.
float4 sampleHit(uint texture, uint sampler, float2 uv, float lod)
{
    if (texture == 0)
    {
        return float4(1, 1, 1, 1);
    }
    const Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(texture)];
    return image.SampleLevel(heapSampler(NonUniformResourceIndex(sampler)), uv, lod);
}

/// What a material shows when a texture it names can't be loaded: a pink and black checker, 8 squares per unit of UV.
/// Worked out here rather than read from a texture, so there's nothing that could be missing as well.
/// width: how much UV a pixel covers. The checker is averaged over it, or far surfaces would flicker.
float3 missingTexture(float2 uv, float2 width)
{
    const float2 cell = uv * 8.0;
    const float2 span = max(width * 8.0, 0.01);
    // The integral of a square wave is a triangle wave: the wave's average over the pixel is a difference of two.
    const float2 average = 2.0 *
                           (abs(frac((cell - 0.5 * span) * 0.5) - 0.5) - abs(frac((cell + 0.5 * span) * 0.5) - 0.5)) /
                           span;
    return float3(1.0, 0.0, 1.0) * (0.5 + 0.5 * average.x * average.y);
}

/// Whether a ray's candidate on an alpha-masked surface is really there, as psShadow decides it for the shadow maps.
bool alphaSolid(FrameConstants frame, uint meshBuffer, uint slot, uint primitive, float2 barycentrics)
{
    const InstanceInfo info = loadElement<InstanceInfo>(frame.instanceInfoBuffer, slot);
    const MeshDraw mesh = loadElement<MeshDraw>(meshBuffer, info.mesh);
    const MaterialData material = loadElement<MaterialData>(frame.materialBuffer, info.material);
    const float3 weights = float3(1.0 - barycentrics.x - barycentrics.y, barycentrics);
    float2 uv = float2(0, 0);
    float alpha = 0.0;
    for (uint corner = 0; corner < 3; ++corner)
    {
        const PackedVertex vertex = hitVertex(mesh, primitive, corner);
        uv += weights[corner] * unpackUv(vertex);
        alpha += weights[corner] * unpackColor(vertex).a;
    }
    alpha *= material.baseColorFactor.a *
             sampleHit(material.baseColorTexture, material.baseColorSampler,
                       transformUv(material.baseColorUv0, material.baseColorUv1, uv), 0.0).a;
    return alpha >= material.parameters.x;
}

#endif
