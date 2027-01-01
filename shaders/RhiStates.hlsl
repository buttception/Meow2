/// Tests of pipeline and draw state (RhiDrawTests.cpp): a triangle covering the whole target, in the colour packed into
/// g_push.userData (RGBA8, red in the low byte).

#include "Common.hlsli"

struct VertexOutput
{
    float4 position : SV_Position;
    float4 color : COLOR0;
};

VertexOutput vsMain(uint vertexId : SV_VertexID)
{
    // One triangle twice the size of the screen covers all of it.
    const float2 positions[3] = {float2(-1.0, -1.0), float2(-1.0, 3.0), float2(3.0, -1.0)};
    VertexOutput output;
    output.position = float4(positions[vertexId], 0.5, 1.0);
    const uint packed = g_push.userData;
    output.color = float4(packed & 255, (packed >> 8) & 255, (packed >> 16) & 255, packed >> 24) / 255.0;
    return output;
}

float4 psMain(VertexOutput input) : SV_Target
{
    return input.color;
}

/// A horizontal line through row 31 of a 64-pixel target (y = 1/64 in clip space, the row's centre), from x = -0.8 to
/// 0.8: for line-list pipelines (PrimitiveTopology::Lines).
VertexOutput vsLine(uint vertexId : SV_VertexID)
{
    VertexOutput output;
    output.position = float4(vertexId == 0 ? -0.8 : 0.8, 1.0 / 64.0, 0.5, 1.0);
    const uint packed = g_push.userData;
    output.color = float4(packed & 255, (packed >> 8) & 255, (packed >> 16) & 255, packed >> 24) / 255.0;
    return output;
}

/// Four colour targets at once (a G-buffer's shape): red, green, blue and white, one to each.
struct FourTargets
{
    float4 target0 : SV_Target0;
    float4 target1 : SV_Target1;
    float4 target2 : SV_Target2;
    float4 target3 : SV_Target3;
};

FourTargets psFourTargets(VertexOutput input)
{
    FourTargets output;
    output.target0 = float4(1.0, 0.0, 0.0, 1.0);
    output.target1 = float4(0.0, 1.0, 0.0, 1.0);
    output.target2 = float4(0.0, 0.0, 1.0, 1.0);
    output.target3 = float4(1.0, 1.0, 1.0, 1.0);
    return output;
}

/// A pixel shader with no outputs: for depth-only pipelines (no colour target), which only write depth.
void psDepthOnly(VertexOutput input)
{
}

/// A triangle whose edge runs almost straight up through the middle of the target: for multi-sampling.
VertexOutput vsSlope(uint vertexId : SV_VertexID)
{
    const float2 positions[3] = {float2(-3.0, -1.0), float2(-0.1, 3.0), float2(0.1, -1.0)};
    VertexOutput output;
    output.position = float4(positions[vertexId], 0.5, 1.0);
    output.color = 1.0;
    return output;
}

/// The average of a multi-sampled texture's samples, over the whole target (with vsMain). g_push.userData is the
/// texture's heap index.
float4 psAverage(VertexOutput input) : SV_Target
{
    const Texture2DMS<float4> image = ResourceDescriptorHeap[g_push.userData];
    uint width;
    uint height;
    uint samples;
    image.GetDimensions(width, height, samples);
    float4 sum = 0.0;
    for (uint i = 0; i < samples; ++i)
    {
        sum += image.Load(int2(input.position.xy), i);
    }
    return sum / float(samples);
}
