/// Sprites (Meow2/Graphics/Renderer/SpritePass.h): textured rectangles, one instance of six vertices each,
/// alpha-blended in the order given, drawn as they are or, in 2D scenes, lit (Lights2D.hlsli). g_push.userData is the heap index of a buffer holding the view-projection matrix
/// (64 bytes), then a float4 of parameters (x: brightness, multiplied into every colour; y: the pick buffer's heap
/// index and z: the picked pixel, x | y << 16, both as bits, for psPick; w: the heap index of the 2D lighting, as bits,
/// 0 without), then one SpriteGpu (112 bytes) per sprite:
/// psDebug reads parameters' y as the debug view (MEOW2_DEBUG_VIEW_*, as bits) instead.
///   float4 origin   xyz: the corner at uv0, w: the texture's heap index (as bits)
///   float4 axisX    xyz: along the width,   w: the sampler's heap index (as bits)
///   float4 axisY    xyz: up the height,     w: the entity (as bits), for psPick
///   float4 uv       xy: uv0 (at origin), zw: uv1 (at the opposite corner)
///   float4 color    linear tint and opacity
///   uint4  surface  x: 1 when lit, y: the normal map's heap index, z: the emission map's (0: none), w: the emission
///   int4   sorting  x: the sorting layer

#include "Common.hlsli"
#include "DebugColors.hlsli"
#include "Lights2D.hlsli"

/// Below this opacity a sprite's pixel isn't picked: a click on a see-through part passes to what's behind.
static const float c_pickAlpha = 0.1;

static const uint c_spriteBytes = 112;

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    nointerpolation uint textureIndex : TEXCOORD1;
    nointerpolation uint samplerIndex : TEXCOORD2;
    nointerpolation uint entity : TEXCOORD3;
    nointerpolation uint index : TEXCOORD4; ///< The sprite's place in the draw order.
    float3 world : TEXCOORD5;
};

VertexOutput vsMain(uint vertexId : SV_VertexID)
{
    const ByteAddressBuffer sprites = heapBuffer(g_push.userData);
    const float4x4 viewProjection = float4x4(sprites.Load<float4>(0), sprites.Load<float4>(16),
                                             sprites.Load<float4>(32), sprites.Load<float4>(48));
    const float brightness = sprites.Load<float4>(64).x;
    const uint sprite = 80 + (vertexId / 6) * c_spriteBytes;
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
    output.world = origin.xyz + at.x * axisX.xyz + at.y * axisY.xyz;
    output.position = mul(float4(output.world, 1.0), viewProjection);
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

/// A sprite's normal in the world from its normal map: x along its width and y up its height (turned with it when it's
/// flipped or mirrored), and z out of the picture, towards the camera.
float3 spriteNormal(VertexOutput input, ByteAddressBuffer sprites, uint sprite, uint normalMap)
{
    const Texture2D<float4> map = ResourceDescriptorHeap[NonUniformResourceIndex(normalMap)];
    const float2 slope = map.Sample(heapSampler(NonUniformResourceIndex(input.samplerIndex)), input.uv).xy * 2.0 - 1.0;
    const float4 uv = sprites.Load<float4>(sprite + 48);
    // Along the image's own right and up, which run against the quad's axes when it's flipped.
    const float2 right = normalize(sprites.Load<float2>(sprite + 16)) * (uv.z < uv.x ? -1.0 : 1.0);
    const float2 up = normalize(sprites.Load<float2>(sprite + 32)) * (uv.w > uv.y ? -1.0 : 1.0);
    // Only x and y are stored in a compressed normal map; a unit vector's z follows.
    return float3(slope.x * right + slope.y * up, -sqrt(saturate(1.0 - dot(slope, slope))));
}

float4 psMain(VertexOutput input) : SV_Target
{
    const float4 color = sampleSprite(input);
    const ByteAddressBuffer sprites = heapBuffer(g_push.userData);
    const uint sprite = 80 + input.index * c_spriteBytes;
    const uint4 surface = sprites.Load4(sprite + 80);
    float3 result = color.rgb;
    const uint lighting = asuint(sprites.Load<float>(76));
    if (surface.x != 0 && lighting != 0)
    {
        const int layer = asint(sprites.Load(sprite + 96));
        const float3 normal =
            surface.y != 0 ? spriteNormal(input, sprites, sprite, surface.y) : float3(0.0, 0.0, 0.0);
        result *= lightSprite2D(lighting, input.world, layer, normal, surface.y != 0);
    }
    const float emission = asfloat(surface.w);
    if (emission > 0.0)
    {
        float3 glow = color.rgb;
        if (surface.z != 0)
        {
            const Texture2D<float4> map = ResourceDescriptorHeap[NonUniformResourceIndex(surface.z)];
            const float4 texel = map.Sample(heapSampler(NonUniformResourceIndex(input.samplerIndex)), input.uv);
            glow = texel.rgb * texel.a;
        }
        result += glow * emission;
    }
    return float4(result, color.a);
}

struct SurfaceOutput
{
    float4 reflected : SV_Target0;
    float4 emitted : SV_Target1;
};

/// What sprites give bounced light to work with (Bounce2D.hlsl): how much of each colour they reflect, if light shows on
/// them at all, and what they glow with. Blended as they're drawn, so a sprite in front hides what's behind.
SurfaceOutput psSurface(VertexOutput input)
{
    const float4 color = sampleSprite(input);
    const ByteAddressBuffer sprites = heapBuffer(g_push.userData);
    const uint4 surface = sprites.Load4(80 + input.index * c_spriteBytes + 80);
    const float emission = asfloat(surface.w);
    float3 glow = color.rgb;
    if (surface.z != 0)
    {
        const Texture2D<float4> map = ResourceDescriptorHeap[NonUniformResourceIndex(surface.z)];
        const float4 texel = map.Sample(heapSampler(NonUniformResourceIndex(input.samplerIndex)), input.uv);
        glow = texel.rgb * texel.a;
    }
    SurfaceOutput output;
    output.reflected = float4(surface.x != 0 ? color.rgb : float3(0.0, 0.0, 0.0), color.a);
    output.emitted = float4(emission > 0.0 ? glow * emission : float3(0.0, 0.0, 0.0), color.a);
    return output;
}

/// The debug views (GpuDriven.hlsl's DEBUG_VIEW == 1 for sprites): one property instead of the lit colour, as display
/// values. Parts that can't be seen are left out, so what's behind a sprite shows there, except in Overdraw, where they
/// cost as much as the rest.
float4 psDebug(VertexOutput input) : SV_Target
{
    const ByteAddressBuffer sprites = heapBuffer(g_push.userData);
    const uint view = sprites.Load(68);
    if (view == MEOW2_DEBUG_VIEW_OVERDRAW)
    {
        return float4(0.0625, 0.0625, 0.0625, 1.0); // 1/16 per layer, added up by the additive pipeline
    }
    // Both before the discard: they need the neighbouring pixels.
    const Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(input.textureIndex)];
    const float mipLevel =
        image.CalculateLevelOfDetail(heapSampler(NonUniformResourceIndex(input.samplerIndex)), input.uv);
    const float4 color = sampleSprite(input);
    const uint sprite = 80 + input.index * c_spriteBytes;
    const uint4 surface = sprites.Load4(sprite + 80);
    const uint lighting = asuint(sprites.Load<float>(76));
    const int layer = asint(sprites.Load(sprite + 96));
    const bool lit = surface.x != 0 && lighting != 0;
    const bool mapped = surface.x != 0 && surface.y != 0;
    const float3 normal = mapped ? spriteNormal(input, sprites, sprite, surface.y) : float3(0.0, 0.0, -1.0);
    float3 glow = color.rgb;
    if (surface.z != 0)
    {
        const Texture2D<float4> map = ResourceDescriptorHeap[NonUniformResourceIndex(surface.z)];
        const float4 texel = map.Sample(heapSampler(NonUniformResourceIndex(input.samplerIndex)), input.uv);
        glow = texel.rgb * texel.a;
    }
    if (color.a < 1.0 / 255.0)
    {
        discard;
    }
    switch (view)
    {
        case MEOW2_DEBUG_VIEW_BASE_COLOR:
            return color;
        case MEOW2_DEBUG_VIEW_EMISSIVE:
            return float4(glow * asfloat(surface.w), color.a);
        case MEOW2_DEBUG_VIEW_ALPHA:
            return float4(color.aaa, 1.0);
        case MEOW2_DEBUG_VIEW_LIGHTING:
            // On white. An unlit sprite shows at its own brightness, which is white too.
            return float4(lit ? lightSprite2D(lighting, input.world, layer, normal, mapped) : float3(1.0, 1.0, 1.0),
                          color.a);
        case MEOW2_DEBUG_VIEW_BOUNCED:
            return float4(lit ? bouncedLight2D(heapBuffer(lighting).Load<LightingHeader2D>(0), input.world)
                              : float3(0.0, 0.0, 0.0), color.a);
        default:
            break;
    }
    // The rest are codes, not colours: blending two would give a third, so a sprite's faint edge is left out.
    if (color.a < c_pickAlpha)
    {
        discard;
    }
    switch (view)
    {
        case MEOW2_DEBUG_VIEW_INSTANCES:
            return float4(hashColor(input.entity), 1.0);
        case MEOW2_DEBUG_VIEW_MATERIALS:
            return float4(hashColor(input.textureIndex), 1.0);
        case MEOW2_DEBUG_VIEW_SHADING_NORMAL:
            // As normal maps are painted: x right, y up, and towards the camera (−Z in the world) blue.
            return float4(float3(normal.xy, -normal.z) * 0.5 + 0.5, 1.0);
        case MEOW2_DEBUG_VIEW_UV:
            return float4(frac(input.uv), 0.0, 1.0);
        case MEOW2_DEBUG_VIEW_MIP_LEVEL:
            return float4(mipColor(mipLevel), 1.0);
        case MEOW2_DEBUG_VIEW_LIGHTS:
            return float4(lit ? lightCountColor(lightCount2D(lighting, input.world, layer)) : c_noneColor * 0.6, 1.0);
        default:
            return float4(0.0, 0.0, 0.0, 1.0);
    }
}

/// The wireframe (a line-fill pipeline): the edges of every sprite's and tile's rectangle, see-through parts included.
float4 psWire(VertexOutput input) : SV_Target
{
    return float4(c_wireColor, 1.0);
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
