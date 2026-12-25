// Occlusion culling: is something hidden behind what's already drawn? Read by GpuDriven.hlsl (instances and meshlets),
// written by DepthPyramid.hlsl. See docs/wiki/Occlusion.md.
//
// The depth pyramid is a chain of images in one raw buffer, a float per texel. Level 0 is the view's depth at the
// largest power of two that fits its size; each level halves the one before. A texel holds the farthest depth (reversed
// Z: the smallest) of everything it covers, so whatever is farther than it is hidden there, whichever pixel it's in.
#ifndef MEOW2_OCCLUSION_HLSLI
#define MEOW2_OCCLUSION_HLSLI

#include "Common.hlsli"

/// Texels before a level. Every level has a quarter of the one before, so the sum is closed: 4/3 of the difference.
uint pyramidOffset(uint2 size, uint level)
{
    const uint2 current = size >> level;
    return (size.x * size.y - current.x * current.y) / 3 * 4;
}

/// Whether a box is certainly hidden behind the pyramid's depth. `center` and the half axes are in world space, the
/// axes from the centre to three of its faces.
///
/// The box's corners go through the camera the pyramid was drawn with, giving a rectangle and the nearest depth of any
/// of them. The level where that rectangle is at most a texel wide has at most 2 × 2 texels under it: if the nearest
/// corner is farther than all of them, nothing of the box can be seen. Anything unclear counts as visible.
bool hiddenByDepth(CullConstants cull, float3 center, float3 axisX, float3 axisY, float3 axisZ)
{
    const float4 middle =
        mul(float4(center - cull.occlusionCamera.xyz, 1.0), MEOW2_ROWS(cull, occlusionViewProjection));
    const float4 x = mul(float4(axisX, 0.0), MEOW2_ROWS(cull, occlusionViewProjection));
    const float4 y = mul(float4(axisY, 0.0), MEOW2_ROWS(cull, occlusionViewProjection));
    const float4 z = mul(float4(axisZ, 0.0), MEOW2_ROWS(cull, occlusionViewProjection));
    float2 low = float2(1e30, 1e30);
    float2 high = float2(-1e30, -1e30);
    float nearest = 0.0;
    for (uint corner = 0; corner < 8; ++corner)
    {
        const float4 clip = middle + ((corner & 1) != 0 ? x : -x) + ((corner & 2) != 0 ? y : -y) +
                            ((corner & 4) != 0 ? z : -z);
        if (clip.w <= 1e-5 || clip.z >= clip.w)
        {
            return false; // it reaches the camera
        }
        const float3 position = clip.xyz / clip.w;
        low = min(low, position.xy);
        high = max(high, position.xy);
        nearest = max(nearest, position.z);
    }
    if (any(low >= 1.0) || any(high <= -1.0))
    {
        return false; // outside that camera's picture, which says nothing about it
    }
    // To texture coordinates: y goes down.
    const float2 from = saturate(float2(low.x, -high.y) * 0.5 + 0.5);
    const float2 to = saturate(float2(high.x, -low.y) * 0.5 + 0.5);
    const uint2 size = uint2(cull.pyramidWidth, cull.pyramidHeight);
    const float2 texels = (to - from) * float2(size);
    const uint level = uint(ceil(log2(max(max(texels.x, texels.y), 1.0))));
    if (level >= cull.pyramidLevels)
    {
        return false; // covers most of the screen
    }
    const uint2 levelSize = size >> level;
    const uint2 first = min(uint2(from * float2(levelSize)), levelSize - 1);
    const uint2 last = min(uint2(to * float2(levelSize)), levelSize - 1);
    if (any(last - first > 1))
    {
        return false; // rounding: more than the four texels read below
    }
    ByteAddressBuffer pyramid = ResourceDescriptorHeap[cull.pyramidBuffer];
    const uint offset = pyramidOffset(size, level);
    const float farthest = min(min(asfloat(pyramid.Load((offset + first.y * levelSize.x + first.x) * 4)),
                                   asfloat(pyramid.Load((offset + first.y * levelSize.x + last.x) * 4))),
                               min(asfloat(pyramid.Load((offset + last.y * levelSize.x + first.x) * 4)),
                                   asfloat(pyramid.Load((offset + last.y * levelSize.x + last.x) * 4))));
    // A little nearer than computed, so a surface isn't hidden by one it touches.
    return nearest * 1.0001 + 1e-7 < farthest;
}

#endif
