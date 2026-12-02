/// Sprites (Meow2/Graphics/Renderer/SpritePass.h): textured rectangles, one instance of six vertices each, unlit and
/// alpha-blended in the order given. g_push.userData is the heap index of a buffer holding the view-projection matrix
/// (64 bytes), then a float4 of parameters (x: brightness, multiplied into every colour; y: the pick buffer's heap
/// index and z: the picked pixel, x | y << 16, both as bits, for psPick), then one SpriteGpu (80 bytes) per sprite:
///   float4 origin   xyz: the corner at uv0, w: the texture's heap index (as bits)
///   float4 axisX    xyz: along the width,   w: the sampler's heap index (as bits)
///   float4 axisY    xyz: up the height,     w: the entity (as bits), for psPick
///   float4 uv       xy: uv0 (at origin), zw: uv1 (at the opposite corner)
///   float4 color    linear tint and opacity

#include "Common.hlsli"

/// Below this opacity a sprite's pixel isn't picked: a click on a see-through part passes to what's behind.
static const float c_pickAlpha = 0.1;

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    nointerpolation uint textureIndex : TEXCOORD1;
    nointerpolation uint samplerIndex : TEXCOORD2;
    nointerpolation uint entity : TEXCOORD3;
    nointerpolation uint index : TEXCOORD4; ///< The sprite's place in the draw order.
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
    output.entity = asuint(axisY.w);
    output.index = vertexId / 6;
    return output;
}

float4 sampleSprite(VertexOutput input)
{
    const Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(input.textureIndex)];
    return image.Sample(heapSampler(NonUniformResourceIndex(input.samplerIndex)), input.uv) * input.color;
}

float4 psMain(VertexOutput input) : SV_Target
{
    return sampleSprite(input);
}

/// The editor's selection mask (GpuDriven.hlsl's psSelectionMask for sprites): 1 over a selected sprite's whole
/// rectangle, see-through parts included, so SelectionOutline.hlsl draws the orange edge around the quad (owner
/// decision: the quad shows the sprite's real extent, its pivot and size, which the drawing alone can hide). Only
/// selected sprites are drawn with it.
float4 psMask(VertexOutput input) : SV_Target
{
    return float4(1.0, 1.0, 1.0, 1.0);
}

/// The editor's pick (GpuDriven.hlsl's psPick for sprites): every visible pixel near the picked one appends a record
/// with the sprite's entity and its draw index + 1 (MEOW2_PICK_* in Meow2Shared.hlsli). Writes no colour that stays.
float4 psPick(VertexOutput input) : SV_Target
{
    const ByteAddressBuffer sprites = heapBuffer(g_push.userData);
    const float4 parameters = sprites.Load<float4>(64);
    const uint pickBuffer = asuint(parameters.y);
    const uint pickPixel = asuint(parameters.z);
    const int2 pixel = int2(input.position.xy);
    const int2 target = int2(pickPixel & 0xFFFFu, pickPixel >> 16);
    if (pickBuffer == 0 || any(abs(pixel - target) > MEOW2_PICK_RADIUS) || sampleSprite(input).a < c_pickAlpha)
    {
        discard;
    }
    RWByteAddressBuffer records = ResourceDescriptorHeap[pickBuffer];
    uint slot;
    records.InterlockedAdd(0, 1, slot);
    if (slot < MEOW2_PICK_CAPACITY)
    {
        const int2 offset = pixel - target;
        records.Store4(MEOW2_PICK_HEADER_BYTES + slot * MEOW2_PICK_RECORD_BYTES,
                       uint4(input.entity, asuint(input.position.z), uint(dot(offset, offset)), input.index + 1));
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}
