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

/// The pink of missingTexture()'s squares.
static const float3 c_missingTexture = float3(1.0, 0.0, 1.0);

/// The object's axes in the world, one per row, without its scale.
/// scale: the lengths they had.
float3x3 objectAxes(InstanceTransform transform, out float3 scale)
{
    const float3 a = float3(transform.world0.x, transform.world1.x, transform.world2.x);
    const float3 b = float3(transform.world0.y, transform.world1.y, transform.world2.y);
    const float3 c = float3(transform.world0.z, transform.world1.z, transform.world2.z);
    scale = max(float3(length(a), length(b), length(c)), 1e-6);
    return float3x3(a / scale.x, b / scale.y, c / scale.z);
}

/// How much of a pixel is covered by a material's grid, 0..1. The lines are planes across the object's own axes, seen
/// where they cut its surface: so they move with it, are as far apart however it's scaled, and need no UVs. One line
/// goes through its middle on every axis.
/// world: the point, in the instances' space. dx, dy: how far it moves from a pixel to the next, across and down; the
/// lines are averaged over that, or far ones would flicker. normal: the surface's, without a normal map.
float gridCoverage(InstanceTransform transform, float3 world, float3 dx, float3 dy, float3 normal, float size,
                   float width)
{
    float3 scale;
    const float3x3 axes = objectAxes(transform, scale);
    const float3 cell = mul(axes, world - float3(transform.world0.w, transform.world1.w, transform.world2.w)) / size;
    const float3 span = max(max(abs(mul(axes, dx)), abs(mul(axes, dy))) / size, 0.002);
    // A plane that cuts the surface at a flat angle leaves a wide stripe, and one that lies in it covers it: made as
    // narrower as the angle is flat, every line is equally wide and a box's sides don't glow as a whole.
    const float3 facing = mul(axes, normal);
    const float3 slant = sqrt(saturate(1.0 - facing * facing));
    const float3 share = saturate(width / size) * slant * smoothstep(0.02, 0.1, slant);
    // The average of lines over the pixel is the difference of their integral at its two ends.
    const float3 from = cell + 0.5 * share - 0.5 * span;
    const float3 to = from + span;
    const float3 covered = saturate(((floor(to) - floor(from)) * share + min(frac(to), share) - min(frac(from), share)) /
                                    span);
    return 1.0 - (1.0 - covered.x) * (1.0 - covered.y) * (1.0 - covered.z);
}

/// What a material shows when a texture it names can't be loaded: glowing pink and black squares. They're cut through
/// the object like a solid checkerboard, along its own axes, so they move with it, are the same size all over it and
/// don't need UVs: a model that lost its texture may have none worth using. Worked out here rather than read from a
/// texture, so there's nothing that could be missing as well.
/// world: the point, in the instances' space. dx, dy: how far it moves from a pixel to the next, across and down; the
/// squares are averaged over that, or far surfaces would flicker.
float3 missingTexture(InstanceTransform transform, MeshDraw mesh, float3 world, float3 dx, float3 dy)
{
    float3 scale; // must not stretch the squares
    const float3x3 axes = objectAxes(transform, scale);
    // A quarter of a metre, or six along the longest side of something small.
    const float3 size = mesh.boundsExtents.xyz * scale * 2.0;
    const float square = clamp(max(size.x, max(size.y, size.z)) / 6.0, 1e-5, 0.25);
    const float3 origin = float3(transform.world0.w, transform.world1.w, transform.world2.w);
    // Moved a little: flat sides often lie on round numbers, where rounding would pick either colour per pixel.
    const float3 cell = mul(axes, world - origin) / square + 0.37;
    const float3 span = max(max(abs(mul(axes, dx)), abs(mul(axes, dy))) / square, 0.01);
    // The integral of a square wave is a triangle wave: the wave's average over the pixel is a difference of two.
    const float3 average = 2.0 *
                           (abs(frac((cell - 0.5 * span) * 0.5) - 0.5) - abs(frac((cell + 0.5 * span) * 0.5) - 0.5)) /
                           span;
    return c_missingTexture * (0.5 + 0.5 * average.x * average.y * average.z);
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
