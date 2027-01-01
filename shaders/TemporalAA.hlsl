/// Temporal anti-aliasing and upscaling (Meow2/Graphics/Renderer/Upscaling.h). Every frame the camera is shifted by a
/// different fraction of a pixel, so over a few frames each pixel sees many points of the scene. Here they are put
/// together: last frame's picture is moved along with the scene, checked against what this frame shows, and averaged
/// with it. With more output pixels than the scene has, each frame fills in some of them.
///
/// g_push.userData is the heap index of one TemporalConstants record.

#include "Common.hlsli"

/// The motion of every pixel, the sky's included: the G-buffer has none where nothing was drawn, but the sky moves over
/// the screen when the camera turns. AMD's FSR reads this one too.
[numthreads(8, 8, 1)]
void csMotion(uint3 id : SV_DispatchThreadID)
{
    const TemporalConstants constants = loadElement<TemporalConstants>(g_push.userData, 0);
    if (any(float2(id.xy) >= constants.renderSize.xy))
    {
        return;
    }
    const Texture2D<float> depthTexture = ResourceDescriptorHeap[constants.depth];
    const Texture2D<float2> drawn = ResourceDescriptorHeap[constants.drawnMotion];
    RWTexture2D<float2> output = ResourceDescriptorHeap[constants.motionStorage];
    // Blended surfaces write no depth, but over the sky their motion isn't zero (psBlendMotion).
    const float2 moved = drawn.Load(int3(id.xy, 0));
    if (depthTexture.Load(int3(id.xy, 0)) > 0.0 || any(moved != 0.0))
    {
        output[id.xy] = moved;
        return;
    }
    // Infinitely far away: only the camera's turning moves it.
    const float2 position = (float2(id.xy) + 0.5 - constants.jitter) * constants.renderSize.zw;
    const float2 now = float2(position.x * 2.0 - 1.0, 1.0 - position.y * 2.0);
    const float4 before = mul(float4(now, 0.0, 1.0), MEOW2_ROWS(constants, reprojection));
    output[id.xy] = before.w > 1e-6 ? now - before.xy / before.w : float2(0.0, 0.0);
}

/// Colours are averaged with their brightness squeezed below 1: otherwise one very bright point in a pixel would
/// outweigh all the others, and edges against it would stay jagged.
float3 squeeze(float3 color)
{
    color = max(color, 0.0); // a NaN becomes 0: in the history it would stay forever
    return color / (1.0 + max(color.r, max(color.g, color.b)));
}

float3 unsqueeze(float3 color)
{
    return color / max(1.0 - max(color.r, max(color.g, color.b)), 1e-4);
}

/// Brightness and two colour differences: neighbouring pixels differ mostly in brightness, so a box around their colours
/// is much tighter in these axes than in red, green and blue.
float3 toYCoCg(float3 color)
{
    return float3(dot(color, float3(0.25, 0.5, 0.25)), dot(color, float3(0.5, 0.0, -0.5)),
                  dot(color, float3(-0.25, 0.5, -0.25)));
}

float3 fromYCoCg(float3 color)
{
    const float middle = color.x - color.z;
    return float3(middle + color.y, color.x + color.z, middle - color.y);
}

/// Last frame's picture between its pixels, with a Catmull-Rom filter: a plain linear one would blur it a little more
/// every frame. Five looks do for its sixteen pixels; the corners, which hardly count, are left out.
float4 sampleHistory(Texture2D<float4> image, SamplerState samplerState, float2 uv, float4 size)
{
    const float2 position = uv * size.xy;
    const float2 center = floor(position - 0.5) + 0.5;
    const float2 f = position - center;
    const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    const float2 w3 = f * f * (-0.5 + 0.5 * f);
    const float2 w12 = w1 + w2;
    const float2 at0 = (center - 1.0) * size.zw;
    const float2 at12 = (center + w2 / w12) * size.zw;
    const float2 at3 = (center + 2.0) * size.zw;
    float4 sum = image.SampleLevel(samplerState, at12, 0.0) * (w12.x * w12.y);
    float weight = w12.x * w12.y;
    sum += image.SampleLevel(samplerState, float2(at12.x, at0.y), 0.0) * (w12.x * w0.y);
    weight += w12.x * w0.y;
    sum += image.SampleLevel(samplerState, float2(at0.x, at12.y), 0.0) * (w0.x * w12.y);
    weight += w0.x * w12.y;
    sum += image.SampleLevel(samplerState, float2(at3.x, at12.y), 0.0) * (w3.x * w12.y);
    weight += w3.x * w12.y;
    sum += image.SampleLevel(samplerState, float2(at12.x, at3.y), 0.0) * (w12.x * w3.y);
    weight += w12.x * w3.y;
    return max(sum / weight, 0.0);
}

/// How many good samples the history can count for: more is smoother, but follows changing light more slowly.
static const float c_mostSamples = 12.0;

[numthreads(8, 8, 1)]
void csResolve(uint3 id : SV_DispatchThreadID)
{
    const TemporalConstants constants = loadElement<TemporalConstants>(g_push.userData, 0);
    if (any(float2(id.xy) >= constants.outputSize.xy))
    {
        return;
    }
    const Texture2D<float4> colorTexture = ResourceDescriptorHeap[constants.color];
    const Texture2D<float> depthTexture = ResourceDescriptorHeap[constants.depth];
    const Texture2D<float2> motionTexture = ResourceDescriptorHeap[constants.motion];

    const float2 uv = (float2(id.xy) + 0.5) * constants.outputSize.zw;
    // Where this output pixel's middle is in this frame's shifted picture.
    const float2 position = uv * constants.renderSize.xy + constants.jitter;
    const int2 last = int2(constants.renderSize.xy) - 1;
    const int2 middle = clamp(int2(floor(position)), 0, last);

    float3 colors[9];
    float2 offsets[9];
    float3 mean = 0.0;
    float3 squares = 0.0;
    float nearestDepth = -1.0;
    float farthestDepth = 2.0;
    int2 nearest = middle;
    float2 longest = 0.0;
    int i = 0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const int2 at = clamp(middle + int2(x, y), 0, last);
            colors[i] = toYCoCg(squeeze(colorTexture.Load(int3(at, 0)).rgb));
            offsets[i] = float2(at) + 0.5 - position;
            mean += colors[i];
            squares += colors[i] * colors[i];
            // The nearest surface's motion (reversed Z), so an object's soft edge moves with it, not with what's behind.
            const float depth = depthTexture.Load(int3(at, 0));
            if (depth > nearestDepth)
            {
                nearestDepth = depth;
                nearest = at;
            }
            farthestDepth = min(farthestDepth, depth);
            const float2 moved = motionTexture.Load(int3(at, 0));
            longest = dot(moved, moved) > dot(longest, longest) ? moved : longest;
            ++i;
        }
    }
    mean /= 9.0;
    const float3 deviation = sqrt(max(squares / 9.0 - mean * mean, 0.0));

    // Without an edge in depth, the longest motion: a thin see-through line, which isn't in the depth, moves more than
    // the ground or the sky behind it, and the pixels next to it show it in the next frame.
    const bool flat = farthestDepth >= nearestDepth * 0.9;
    const float2 motion = flat ? longest : motionTexture.Load(int3(nearest, 0));
    const float2 before = uv - motion * float2(0.5, -0.5);
    float4 history = 0.0; // rgb: squeezed colour; a: how many good samples it's made of
    if (constants.firstFrame == 0 && all(before >= 0.0) && all(before <= 1.0))
    {
        const Texture2D<float4> image = ResourceDescriptorHeap[constants.history];
        history = sampleHistory(image, heapSampler(constants.linearSampler), before, constants.outputSize);
    }

    // This frame's colour here: the nine pixels around, weighted by how near they are, in output pixels. While there's
    // little history the filter is as wide as a scene pixel, so a new surface is soft at first rather than blocky.
    const float ratio = constants.outputSize.x * constants.renderSize.z;
    const float narrow = lerp(1.0, ratio, saturate(history.a / 4.0));
    float3 current = 0.0;
    float total = 0.0;
    float closest = 0.0;
    for (int sample = 0; sample < 9; ++sample)
    {
        const float squared = dot(offsets[sample], offsets[sample]);
        const float weight = exp(-2.29 * squared * narrow * narrow) + 1e-6;
        current += colors[sample] * weight;
        total += weight;
        closest = max(closest, exp(-2.29 * squared * ratio * ratio));
    }
    current /= total;

    // The history may show what's no longer there (something moved away, a light went out): it's pulled into the range
    // of the colours around this pixel now. Tighter in motion; at rest, looser, or fine detail would flicker.
    const float speed = length(motion * constants.outputSize.xy * 0.5);
    const float3 range = deviation * lerp(1.75, 1.0, saturate(speed)) + 1e-4;
    const float3 away = toYCoCg(history.rgb) - mean;
    const float3 steps = abs(away / range);
    const float farthest = max(steps.x, max(steps.y, steps.z));
    const float3 kept = mean + away / max(farthest, 1.0);

    const float samples = max(closest, 0.02);
    const float3 mixed = history.a > 0.0 ? (kept * history.a + current * samples) / (history.a + samples) : current;
    const float3 color = clamp(fromYCoCg(mixed), 0.0, 0.9999);
    RWTexture2D<float4> historyOut = ResourceDescriptorHeap[constants.historyStorage];
    historyOut[id.xy] = float4(color, min(history.a + samples, c_mostSamples));
    RWTexture2D<float4> output = ResourceDescriptorHeap[constants.output];
    output[id.xy] = float4(unsqueeze(color), 1.0);
}
