/// Multi-sampling's last step (GpuScene::setSamples()): each pixel's samples become one colour and one depth.
///
/// g_push.userData is the heap index of the multi-sampled texture.

#include "Common.hlsli"

struct FullscreenOutput
{
    float4 position : SV_Position;
};

/// One triangle that covers the target.
FullscreenOutput vsFullscreen(uint vertexId : SV_VertexID)
{
    FullscreenOutput output;
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    output.position = float4(corner * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

/// The average, with each sample's brightness squeezed below 1 first. The picture is HDR: in a plain average one sample
/// of a neon line ten times brighter than white would fill its whole pixel, and the line's edge would stay a staircase.
float4 psResolveColor(FullscreenOutput input) : SV_Target
{
    const Texture2DMS<float4> image = ResourceDescriptorHeap[g_push.userData];
    uint width;
    uint height;
    uint samples;
    image.GetDimensions(width, height, samples);
    const int2 pixel = int2(input.position.xy);
    float4 sum = 0.0;
    float weights = 0.0;
    for (uint i = 0; i < samples; ++i)
    {
        const float4 color = image.Load(pixel, i);
        const float weight = 1.0 / (1.0 + max(max(color.r, color.g), max(color.b, 0.0)));
        sum += color * weight;
        weights += weight;
    }
    return sum / weights;
}

/// The farthest depth (the smallest: reversed Z). What's drawn or culled against it later is never hidden by a surface
/// that covers only part of a pixel, and the same surface drawn again (picking, outlines) still passes the test.
float psResolveDepth(FullscreenOutput input) : SV_Depth
{
    const Texture2DMS<float> image = ResourceDescriptorHeap[g_push.userData];
    uint width;
    uint height;
    uint samples;
    image.GetDimensions(width, height, samples);
    const int2 pixel = int2(input.position.xy);
    float farthest = 1.0;
    for (uint i = 0; i < samples; ++i)
    {
        farthest = min(farthest, image.Load(pixel, i));
    }
    return farthest;
}
