// Tests of storage textures (RhiDrawTests.cpp): fills one mip level, through that level's own storage slot
// (g_push.userData), with the colour packed into g_push.instance (RGBA8, red in the low byte).
#include "Common.hlsli"

[numthreads(8, 8, 1)]
void csFill(uint3 id : SV_DispatchThreadID)
{
    RWTexture2D<float4> target = ResourceDescriptorHeap[g_push.userData];
    uint width = 0;
    uint height = 0;
    target.GetDimensions(width, height);
    if (id.x >= width || id.y >= height)
    {
        return;
    }
    const uint packed = g_push.instance;
    target[id.xy] = float4(packed & 255, (packed >> 8) & 255, (packed >> 16) & 255, packed >> 24) / 255.0;
}

/// Fills a 3D texture (g_push.userData): each texel holds its own place, 0..255 a texel, and 1 in alpha.
[numthreads(4, 4, 4)]
void csFill3D(uint3 id : SV_DispatchThreadID)
{
    RWTexture3D<float4> target = ResourceDescriptorHeap[g_push.userData];
    uint3 size;
    target.GetDimensions(size.x, size.y, size.z);
    if (any(id >= size))
    {
        return;
    }
    target[id] = float4(float3(id) / 255.0, 1.0);
}

/// Reads a 3D texture (g_push.userData) in its middle, between slices, with the sampler g_push.instance, into the
/// buffer g_push.instanceBuffer: first mip level 0, then level 1.
[numthreads(1, 1, 1)]
void csSample3D()
{
    const Texture3D<float4> source = ResourceDescriptorHeap[g_push.userData];
    RWByteAddressBuffer output = ResourceDescriptorHeap[g_push.instanceBuffer];
    output.Store<float4>(0, source.SampleLevel(heapSampler(g_push.instance), 0.5, 0.0));
    output.Store<float4>(16, source.SampleLevel(heapSampler(g_push.instance), 0.5, 1.0));
}
