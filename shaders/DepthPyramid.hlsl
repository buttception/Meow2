// Builds the depth pyramid that occlusion culling tests against (Occlusion.hlsli). One dispatch per level.
//
// g_push.frameBuffer: heap index of the view's depth texture (level 0 reads it). g_push.instanceBuffer: writable heap
// index of the pyramid. g_push.userData: level 0's width and height, 16 bits each. g_push.instance: the level to write.
#include "Occlusion.hlsli"

[numthreads(8, 8, 1)]
void csBuild(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = uint2(g_push.userData & 0xFFFFu, g_push.userData >> 16);
    const uint level = g_push.instance;
    const uint2 levelSize = size >> level;
    if (any(id.xy >= levelSize))
    {
        return;
    }
    RWByteAddressBuffer pyramid = ResourceDescriptorHeap[g_push.instanceBuffer];
    float farthest = 1.0; // reversed Z: the smallest
    if (level == 0)
    {
        // Every pixel the texel touches, wholly or partly: level 0 is less than twice smaller, so at most three across.
        Texture2D<float> depth = ResourceDescriptorHeap[g_push.frameBuffer];
        uint2 pixels;
        depth.GetDimensions(pixels.x, pixels.y);
        const uint2 first = id.xy * pixels / size;
        const uint2 last = min(((id.xy + 1) * pixels + size - 1) / size, pixels);
        for (uint y = first.y; y < last.y; ++y)
        {
            for (uint x = first.x; x < last.x; ++x)
            {
                farthest = min(farthest, depth.Load(int3(x, y, 0)));
            }
        }
    }
    else
    {
        const uint offset = pyramidOffset(size, level - 1);
        const uint width = size.x >> (level - 1);
        const uint2 above = id.xy * 2;
        for (uint i = 0; i < 4; ++i)
        {
            const uint2 texel = above + uint2(i & 1, i >> 1);
            farthest = min(farthest, asfloat(pyramid.Load((offset + texel.y * width + texel.x) * 4)));
        }
    }
    pyramid.Store((pyramidOffset(size, level) + id.y * levelSize.x + id.x) * 4, asuint(farthest));
}
