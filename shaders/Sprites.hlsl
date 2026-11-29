/// Sprites (Meow2/Graphics/Renderer/SpritePass.h): textured rectangles, one instance of six vertices each, unlit and
/// alpha-blended in the order given. g_push.userData is the heap index of a buffer holding the view-projection matrix
/// (64 bytes), then a float4 of parameters (x: brightness, multiplied into every colour), then one SpriteGpu
/// (80 bytes) per sprite:
///   float4 origin   xyz: the corner at uv0, w: the texture's heap index (as bits)
///   float4 axisX    xyz: along the width,   w: the sampler's heap index (as bits)
///   float4 axisY    xyz: up the height
///   float4 uv       xy: uv0 (at origin), zw: uv1 (at the opposite corner)
///   float4 color    linear tint and opacity

#include "Common.hlsli"

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    nointerpolation uint textureIndex : TEXCOORD1;
    nointerpolation uint samplerIndex : TEXCOORD2;
};

VertexOutput vsMain(uint vertexId : SV_VertexID)
{
    const ByteAddressBuffer sprites = heapBuffer(g_push.userData);
    const float4x4 viewProjection = float4x4(sprites.Load<float4>(0), sprites.Load<float4>(16),
                                             sprites.Load<float4>(32), sprites.Load<float4>(48));
    const float brightness = sprites.Load<float4>(64).x;
    const uint sprite = 80 + (vertexId / 6) * 80;
    // Two triangles over the unit square: (0,0) (1,0) (1,1), (0,0) (1,1) (0,1).
    const uint corner = vertexId % 6;
    const float2 at = float2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : 0.0,
                             corner == 2 || corner == 4 || corner == 5 ? 1.0 : 0.0);
    const float4 origin = sprites.Load<float4>(sprite);
    const float4 axisX = sprites.Load<float4>(sprite + 16);
    const float4 axisY = sprites.Load<float4>(sprite + 32);
    const float4 uv = sprites.Load<float4>(sprite + 48);
    const float4 color = sprites.Load<float4>(sprite + 64);
    VertexOutput output;
    output.position = mul(float4(origin.xyz + at.x * axisX.xyz + at.y * axisY.xyz, 1.0), viewProjection);
    output.uv = lerp(uv.xy, uv.zw, at);
    output.color = float4(color.rgb * brightness, color.a);
    output.textureIndex = asuint(origin.w);
    output.samplerIndex = asuint(axisX.w);
    return output;
}

float4 psMain(VertexOutput input) : SV_Target
{
    const Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(input.textureIndex)];
    const float4 texel = image.Sample(heapSampler(NonUniformResourceIndex(input.samplerIndex)), input.uv);
    return texel * input.color;
}
