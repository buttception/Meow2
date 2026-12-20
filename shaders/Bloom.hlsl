/// Bloom (Meow2/Graphics/Renderer/Bloom.h): bright parts of the picture glow over their surroundings, as light scattered
/// in a camera's lens or an eye does. The method is Call of Duty: Advanced Warfare's (Jorge Jimenez, "Next Generation
/// Post Processing in Call of Duty: Advanced Warfare", SIGGRAPH 2014): the picture is halved again and again with a wide
/// 13-tap filter, then put back together from the smallest up with a soft 3 x 3 one. Each step is cheap, and together
/// they blur across half the screen without the flicker and blocks of a plain chain of halvings.
///
/// Push constants of every entry:
///   frameBuffer    the output's size, width | height << 16
///   instanceBuffer the output's writable heap index
///   instance       the input's heap index; csUp: the smaller level's | the level of the output's size << 16
///   userData       csBright: the threshold, csUp: the spread, both as bits

#include "Common.hlsli"

/// Where an output pixel's middle is in any input, 0 to 1.
float2 middleOf(uint2 pixel)
{
    const float2 size = float2(g_push.frameBuffer & 0xFFFF, g_push.frameBuffer >> 16);
    return (float2(pixel) + 0.5) / size;
}

bool outsideOutput(uint2 pixel)
{
    return pixel.x >= (g_push.frameBuffer & 0xFFFF) || pixel.y >= (g_push.frameBuffer >> 16);
}

/// A filtered look at the input, in whole pixels of it from `uv`; kept half a pixel inside, so the sampler's repeating
/// never brings in the other side of the picture.
float3 look(Texture2D<float4> image, float2 uv, float2 pixelSize, float2 offset)
{
    const float2 at = clamp(uv + offset * pixelSize, 0.5 * pixelSize, 1.0 - 0.5 * pixelSize);
    const float3 color = image.SampleLevel(heapSampler(0), at, 0.0).rgb;
    return max(color, 0.0); // a NaN becomes 0: blurred, one would spread over half the screen
}

float2 pixelSizeOf(Texture2D<float4> image)
{
    uint width = 0;
    uint height = 0;
    image.GetDimensions(width, height);
    return 1.0 / float2(width, height);
}

/// The five overlapping 2 x 2 boxes of the 13-tap filter: the middle one counts half, the corner ones an eighth each.
struct Boxes
{
    float3 middle;
    float3 corner[4];
};

Boxes boxesAt(Texture2D<float4> image, float2 uv)
{
    const float2 size = pixelSizeOf(image);
    // Nine looks two pixels apart, and four one pixel from the centre:  a . b . c
    //                                                                   . j . k .
    //                                                                   d . e . f
    //                                                                   . l . m .
    //                                                                   g . h . i
    const float3 a = look(image, uv, size, float2(-2.0, -2.0));
    const float3 b = look(image, uv, size, float2(0.0, -2.0));
    const float3 c = look(image, uv, size, float2(2.0, -2.0));
    const float3 d = look(image, uv, size, float2(-2.0, 0.0));
    const float3 e = look(image, uv, size, float2(0.0, 0.0));
    const float3 f = look(image, uv, size, float2(2.0, 0.0));
    const float3 g = look(image, uv, size, float2(-2.0, 2.0));
    const float3 h = look(image, uv, size, float2(0.0, 2.0));
    const float3 i = look(image, uv, size, float2(2.0, 2.0));
    const float3 j = look(image, uv, size, float2(-1.0, -1.0));
    const float3 k = look(image, uv, size, float2(1.0, -1.0));
    const float3 l = look(image, uv, size, float2(-1.0, 1.0));
    const float3 m = look(image, uv, size, float2(1.0, 1.0));
    Boxes boxes;
    boxes.middle = (j + k + l + m) * 0.25;
    boxes.corner[0] = (a + b + d + e) * 0.25;
    boxes.corner[1] = (b + c + e + f) * 0.25;
    boxes.corner[2] = (d + e + g + h) * 0.25;
    boxes.corner[3] = (e + f + h + i) * 0.25;
    return boxes;
}

/// What of a colour glows: what its brightest channel has above the threshold, fading in from half of it so nothing
/// starts to glow suddenly.
float3 bright(float3 color, float threshold)
{
    const float brightest = max(color.r, max(color.g, color.b));
    const float knee = threshold * 0.5;
    const float soft = clamp(brightest - threshold + knee, 0.0, 2.0 * knee);
    const float above = max(brightest - threshold, soft * soft / (4.0 * knee + 1e-4));
    return color * (above / max(brightest, 1e-4));
}

/// Keeps one very bright pixel from outweighing its neighbours: without it, a glint smaller than a pixel flickers on and
/// off as a large flash (a "firefly").
float calm(float3 color)
{
    return 1.0 / (1.0 + max(color.r, max(color.g, color.b)));
}

[numthreads(8, 8, 1)]
void csBright(uint3 id : SV_DispatchThreadID)
{
    if (outsideOutput(id.xy))
    {
        return;
    }
    const Texture2D<float4> image = ResourceDescriptorHeap[g_push.instance];
    const float threshold = asfloat(g_push.userData);
    const Boxes boxes = boxesAt(image, middleOf(id.xy));
    const float3 middle = bright(boxes.middle, threshold);
    float weight = 0.5 * calm(middle);
    float3 sum = middle * weight;
    for (uint box = 0; box < 4; ++box)
    {
        const float3 color = bright(boxes.corner[box], threshold);
        const float share = 0.125 * calm(color);
        sum += color * share;
        weight += share;
    }
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    output[id.xy] = float4(min(sum / weight, 60000.0), 1.0); // 16-bit floats end at 65504
}

[numthreads(8, 8, 1)]
void csDown(uint3 id : SV_DispatchThreadID)
{
    if (outsideOutput(id.xy))
    {
        return;
    }
    const Texture2D<float4> image = ResourceDescriptorHeap[g_push.instance];
    const Boxes boxes = boxesAt(image, middleOf(id.xy));
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    output[id.xy] =
        float4(boxes.middle * 0.5 + (boxes.corner[0] + boxes.corner[1] + boxes.corner[2] + boxes.corner[3]) * 0.125, 1.0);
}

[numthreads(8, 8, 1)]
void csUp(uint3 id : SV_DispatchThreadID)
{
    if (outsideOutput(id.xy))
    {
        return;
    }
    const Texture2D<float4> smaller = ResourceDescriptorHeap[g_push.instance & 0xFFFF];
    const Texture2D<float4> same = ResourceDescriptorHeap[g_push.instance >> 16];
    const float2 uv = middleOf(id.xy);
    const float2 size = pixelSizeOf(smaller);
    // 1 2 1, 2 4 2, 1 2 1, over 16: a soft tent, which hides the smaller level's pixels.
    float3 blurred = look(smaller, uv, size, float2(0.0, 0.0)) * 4.0;
    blurred += (look(smaller, uv, size, float2(-1.0, 0.0)) + look(smaller, uv, size, float2(1.0, 0.0)) +
                look(smaller, uv, size, float2(0.0, -1.0)) + look(smaller, uv, size, float2(0.0, 1.0))) * 2.0;
    blurred += look(smaller, uv, size, float2(-1.0, -1.0)) + look(smaller, uv, size, float2(1.0, -1.0)) +
               look(smaller, uv, size, float2(-1.0, 1.0)) + look(smaller, uv, size, float2(1.0, 1.0));
    const float3 sharp = same.Load(int3(id.xy, 0)).rgb;
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    output[id.xy] = float4(lerp(sharp, blurred / 16.0, asfloat(g_push.userData)), 1.0);
}
