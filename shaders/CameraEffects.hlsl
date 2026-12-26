/// What a camera and a film lab do to a picture (Meow2/Graphics/Renderer/CameraEffects.h): depth of field, motion blur,
/// and the look: colour grading, vignette, film grain and colour fringing. Everything works on linear HDR colours with
/// the exposure applied, before the tone curve, and in the output picture's pixels.
///
/// Push constants of every entry:
///   frameBuffer    the output's size, width | height << 16
///   instanceBuffer the outputs' writable heap indices, first | second << 16
///   instance       the inputs' heap indices, first | second << 16
///   userData       the heap index of a CameraBlurConstants, or csLook's LookConstants

#include "Common.hlsli"

static const float c_pi = 3.14159265;

uint2 outputSize()
{
    return uint2(g_push.frameBuffer & 0xFFFF, g_push.frameBuffer >> 16);
}

bool outsideOutput(uint2 pixel)
{
    return any(pixel >= outputSize());
}

/// Where an output pixel's middle is, 0 to 1.
float2 middleOf(uint2 pixel)
{
    return (float2(pixel) + 0.5) / float2(outputSize());
}

/// A texture of the scene may be smaller than the picture (upscaling): the texel at a place, unfiltered.
int3 texelAt(float2 uv, uint width, uint height)
{
    return int3(clamp(int2(uv * float2(width, height)), int2(0, 0), int2(width, height) - 1), 0);
}

float sceneDepth(CameraBlurConstants constants, float2 uv)
{
    const Texture2D<float> depth = ResourceDescriptorHeap[constants.depth];
    uint width = 0;
    uint height = 0;
    depth.GetDimensions(width, height);
    return depth.Load(texelAt(uv, width, height));
}

/// Metres in front of a perspective camera, from reversed infinite depth; the empty sky is very far away.
float metresAway(CameraBlurConstants constants, float depth)
{
    return constants.motionBlur.w / max(depth, 1e-7);
}

// Depth of field --------------------------------------------------------------------------------------------------------
// A lens brings one distance into focus. A point at any other one becomes a disc, its circle of confusion, whose size
// follows from the thin lens equation. Here its radius is in pixels, below 0 for what's nearer than the focus.

float discOf(CameraBlurConstants constants, float2 uv)
{
    const float distance = metresAway(constants, sceneDepth(constants, uv));
    const float off = distance - constants.focus.x;
    const float beyond = sign(off) * max(abs(off) - constants.focus.y, 0.0);
    return clamp(constants.focus.z * beyond / distance, -constants.focus.w, constants.focus.w);
}

/// The picture at half size, with each texel's disc (in half-size pixels) in alpha. Sharp pixels hardly count next to
/// blurred ones, so a sharp object's colour doesn't get into the blur of what's behind it.
[numthreads(8, 8, 1)]
void csFocusHalf(uint3 id : SV_DispatchThreadID)
{
    if (outsideOutput(id.xy))
    {
        return;
    }
    const CameraBlurConstants constants = loadElement<CameraBlurConstants>(g_push.userData, 0);
    const Texture2D<float4> picture = ResourceDescriptorHeap[g_push.instance & 0xFFFF];
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer & 0xFFFF];
    const int2 last = int2(constants.size.xy) - 1;
    float3 sum = 0.0;
    float total = 0.0;
    float nearest = 0.0;
    float farthest = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        const int2 pixel = min(int2(id.xy) * 2 + int2(i & 1, i >> 1), last);
        const float disc = discOf(constants, (float2(pixel) + 0.5) * constants.size.zw);
        const float3 color = max(picture.Load(int3(pixel, 0)).rgb, 0.0); // a NaN becomes 0 and doesn't spread
        // Very bright pixels count less, or a glint would blink as it moves between texels.
        const float weight = (saturate(abs(disc)) + 0.001) / (1.0 + max(color.r, max(color.g, color.b)));
        sum += color * weight;
        total += weight;
        nearest = min(nearest, disc);
        farthest = max(farthest, disc);
    }
    output[id.xy] = float4(sum / total, 0.5 * (-nearest > farthest ? nearest : farthest));
}

static const uint c_focusSamples = 64;

/// Gathers the discs that cover each texel, in two layers: what's behind the focus, and what's in front of it, which
/// also covers sharp things around it. A sample at a distance counts if its own disc reaches this far.
[numthreads(8, 8, 1)]
void csFocusBlur(uint3 id : SV_DispatchThreadID)
{
    if (outsideOutput(id.xy))
    {
        return;
    }
    const CameraBlurConstants constants = loadElement<CameraBlurConstants>(g_push.userData, 0);
    const Texture2D<float4> image = ResourceDescriptorHeap[g_push.instance & 0xFFFF];
    RWTexture2D<float4> behindOutput = ResourceDescriptorHeap[g_push.instanceBuffer & 0xFFFF];
    RWTexture2D<float4> frontOutput = ResourceDescriptorHeap[g_push.instanceBuffer >> 16];
    const SamplerState linearClamp = heapSampler(constants.linearSampler);
    const float2 pixelSize = 1.0 / float2(outputSize());
    const float2 uv = middleOf(id.xy);
    const float4 center = image.Load(int3(id.xy, 0));
    const float reach = 0.5 * constants.focus.w;
    // The samples lie on a sunflower's spiral, evenly over the largest disc: each stands for this much area / pi.
    const float share = reach * reach / float(c_focusSamples);
    const float smallest = max(sqrt(c_pi * share), 1.0); // a smaller disc could fall between the samples

    // The layer behind needs only the samples within this texel's own disc, so all of them go there: spread over the
    // largest one, thin bright things would fall between them. A texel in front looks everywhere for what it hides.
    const float own = center.a < 0.0 ? reach : center.a;
    float3 behind = center.rgb;
    float behindTotal = 1.0;
    float4 front = 0.0;
    for (uint i = 0; i < c_focusSamples; ++i)
    {
        const float part = sqrt((float(i) + 0.5) / float(c_focusSamples));
        const float angle = float(i) * 2.39996323;
        const float2 direction = float2(cos(angle), sin(angle)) * part;
        const float away = part * reach;
        const float4 texel = image.SampleLevel(linearClamp, uv + direction * reach * pixelSize, 0.0);
        if (texel.a < 0.0)
        {
            // The share of the disc's light that falls on one place is 1 / its area.
            const float size = max(-texel.a, smallest);
            const float weight = smoothstep(away - 0.75, away + 0.75, size) * saturate(-texel.a) * share / (size * size);
            front += float4(texel.rgb, 1.0) * weight;
        }
        if (own > 0.25)
        {
            const float4 far = image.SampleLevel(linearClamp, uv + direction * own * pixelSize, 0.0);
            if (far.a >= 0.0)
            {
                // Where this texel is in front, anything behind will do to fill in what it hides.
                const float weight = center.a < 0.0 ? 1.0 : smoothstep(part * own - 0.75, part * own + 0.75, far.a);
                behind += lerp(behind / behindTotal, far.rgb, weight);
                behindTotal += 1.0;
            }
        }
    }
    behindOutput[id.xy] = float4(behind / behindTotal, center.a);
    frontOutput[id.xy] = front.a > 1.0 ? front / front.a : front;
}

/// Closes the gaps between the samples: large discs would show the spiral around bright points.
[numthreads(8, 8, 1)]
void csFocusFill(uint3 id : SV_DispatchThreadID)
{
    if (outsideOutput(id.xy))
    {
        return;
    }
    const CameraBlurConstants constants = loadElement<CameraBlurConstants>(g_push.userData, 0);
    const Texture2D<float4> behindInput = ResourceDescriptorHeap[g_push.instance & 0xFFFF];
    const Texture2D<float4> frontInput = ResourceDescriptorHeap[g_push.instance >> 16];
    RWTexture2D<float4> behindOutput = ResourceDescriptorHeap[g_push.instanceBuffer & 0xFFFF];
    RWTexture2D<float4> frontOutput = ResourceDescriptorHeap[g_push.instanceBuffer >> 16];
    const SamplerState linearClamp = heapSampler(constants.linearSampler);
    const float2 pixelSize = 1.0 / float2(outputSize());
    const float2 uv = middleOf(id.xy);
    // About as far as the samples are apart: a disc's radius * sqrt(pi / samples), and half of it for the ring inside.
    const float frontAway = max(0.11 * constants.focus.w, 0.5);
    float4 behind = behindInput.Load(int3(id.xy, 0));
    float4 front = frontInput.Load(int3(id.xy, 0));
    float3 behindSum = behind.rgb;
    float behindTotal = 1.0;
    const float behindAway = max(0.22 * abs(behind.a), 0.5);
    for (int i = 0; i < 18; ++i)
    {
        const float angle = i < 6 ? float(i) * c_pi / 3.0 : (float(i) + 0.5) * c_pi / 6.0;
        const float2 direction = float2(cos(angle), sin(angle)) * (i < 6 ? 0.5 : 1.0) * pixelSize;
        const float4 texel = behindInput.SampleLevel(linearClamp, uv + direction * behindAway, 0.0);
        const float weight = saturate(texel.a - behindAway); // sharp things stay out of the blur around them
        behindSum += texel.rgb * weight;
        behindTotal += weight;
        front += frontInput.SampleLevel(linearClamp, uv + direction * frontAway, 0.0);
    }
    behindOutput[id.xy] = float4(behindSum / behindTotal, behind.a);
    frontOutput[id.xy] = front / 19.0;
}

/// The sharp picture, the blur behind it where a pixel is out of focus, and what's in front over both.
[numthreads(8, 8, 1)]
void csFocusCombine(uint3 id : SV_DispatchThreadID)
{
    if (outsideOutput(id.xy))
    {
        return;
    }
    const CameraBlurConstants constants = loadElement<CameraBlurConstants>(g_push.userData, 0);
    const Texture2D<float4> picture = ResourceDescriptorHeap[g_push.instance & 0xFFFF];
    const Texture2D<float4> behindInput = ResourceDescriptorHeap[g_push.instance >> 16];
    const Texture2D<float4> frontInput = ResourceDescriptorHeap[constants.front];
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer & 0xFFFF];
    const SamplerState linearClamp = heapSampler(constants.linearSampler);
    const float2 uv = middleOf(id.xy);
    const float4 sharp = picture.Load(int3(id.xy, 0));
    const float disc = discOf(constants, uv);
    // Something slightly in front keeps its own colour underneath until its blur is wide enough to cover it (a disc of
    // three half-size pixels), or the background would shine through.
    const float blurred = disc < 0.0 ? smoothstep(3.0, 8.0, -disc) : smoothstep(0.5, 2.0, disc);
    const float3 behind = behindInput.SampleLevel(linearClamp, uv, 0.0).rgb;
    const float4 front = frontInput.SampleLevel(linearClamp, uv, 0.0);
    const float3 color = blurred > 0.0 ? lerp(sharp.rgb, behind, blurred) : sharp.rgb;
    output[id.xy] = float4(color * (1.0 - front.a) + front.rgb, sharp.a);
}

// Motion blur -----------------------------------------------------------------------------------------------------------
// While a camera's shutter is open, what moves is spread along its path. Each pixel gathers colours along the fastest
// movement near it, and counts those that passed over it. Movements here are half the path's length, in pixels.

float2 movementAt(CameraBlurConstants constants, float2 uv)
{
    const float2 now = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float depth = sceneDepth(constants, uv);
    float2 moved = 0.0;
    if (constants.motion != 0 && depth > 0.0)
    {
        const Texture2D<float2> motion = ResourceDescriptorHeap[constants.motion];
        uint width = 0;
        uint height = 0;
        motion.GetDimensions(width, height);
        moved = motion.Load(texelAt(uv, width, height));
    }
    else
    {
        // The sky, or no motion vectors (forward shading): only the camera's own movement.
        const float4 before = mul(float4(now, depth, 1.0), MEOW2_ROWS(constants, reprojection));
        moved = before.w > 1e-6 ? now - before.xy / before.w : float2(0.0, 0.0);
    }
    const float2 pixels = moved * float2(0.5, -0.5) * constants.size.xy * constants.motionBlur.x;
    const float speed = length(pixels);
    return speed > constants.motionBlur.y ? pixels * (constants.motionBlur.y / speed) : pixels;
}

/// The fastest movement in each tile of the picture.
[numthreads(8, 8, 1)]
void csMotionTiles(uint3 id : SV_DispatchThreadID)
{
    if (outsideOutput(id.xy))
    {
        return;
    }
    const CameraBlurConstants constants = loadElement<CameraBlurConstants>(g_push.userData, 0);
    RWTexture2D<float2> output = ResourceDescriptorHeap[g_push.instanceBuffer & 0xFFFF];
    const uint tile = uint(constants.motionBlur.z);
    const uint2 first = id.xy * tile;
    const uint2 end = min(first + tile, uint2(constants.size.xy));
    float2 fastest = 0.0;
    for (uint y = first.y; y < end.y; ++y)
    {
        for (uint x = first.x; x < end.x; ++x)
        {
            const float2 movement = movementAt(constants, (float2(x, y) + 0.5) * constants.size.zw);
            if (dot(movement, movement) > dot(fastest, fastest))
            {
                fastest = movement;
            }
        }
    }
    output[id.xy] = fastest;
}

/// The fastest movement that can reach into each tile: a path is at most two tiles long to either side.
[numthreads(8, 8, 1)]
void csMotionSpread(uint3 id : SV_DispatchThreadID)
{
    if (outsideOutput(id.xy))
    {
        return;
    }
    const Texture2D<float2> tiles = ResourceDescriptorHeap[g_push.instance & 0xFFFF];
    RWTexture2D<float2> output = ResourceDescriptorHeap[g_push.instanceBuffer & 0xFFFF];
    const int2 last = int2(outputSize()) - 1;
    float2 fastest = 0.0;
    for (int y = -2; y <= 2; ++y)
    {
        for (int x = -2; x <= 2; ++x)
        {
            const float2 movement = tiles.Load(int3(clamp(int2(id.xy) + int2(x, y), int2(0, 0), last), 0));
            if (dot(movement, movement) > dot(fastest, fastest))
            {
                fastest = movement;
            }
        }
    }
    output[id.xy] = fastest;
}

/// 1 when `a` isn't behind `b`, fading over a twentieth of the distance.
float notBehind(float a, float b)
{
    return saturate(1.0 - (a - b) / (0.05 * min(a, b)));
}

[numthreads(8, 8, 1)]
void csMotionBlur(uint3 id : SV_DispatchThreadID)
{
    if (outsideOutput(id.xy))
    {
        return;
    }
    const CameraBlurConstants constants = loadElement<CameraBlurConstants>(g_push.userData, 0);
    const Texture2D<float4> picture = ResourceDescriptorHeap[g_push.instance & 0xFFFF];
    const Texture2D<float2> tiles = ResourceDescriptorHeap[g_push.instance >> 16];
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer & 0xFFFF];
    const float4 center = picture.Load(int3(id.xy, 0));
    const float2 path = tiles.Load(int3(id.xy / uint(constants.motionBlur.z), 0));
    const float longest = length(path);
    if (longest < 0.5)
    {
        output[id.xy] = center;
        return;
    }
    const SamplerState linearClamp = heapSampler(constants.linearSampler);
    const float2 uv = middleOf(id.xy);
    const float centerSpeed = length(movementAt(constants, uv));
    const float centerAway = metresAway(constants, sceneDepth(constants, uv));
    // Another start for each pixel (interleaved gradient noise): fine noise instead of repeated edges.
    const float start = frac(52.9829189 * frac(dot(float2(id.xy), float2(0.06711056, 0.00583715))));
    static const uint c_samples = 16;
    float3 sum = 0.0;
    float total = 0.0;
    for (uint i = 0; i < c_samples; ++i)
    {
        const float along = (float(i) + start) / float(c_samples) * 2.0 - 1.0;
        const float2 at = saturate(uv + path * along * constants.size.zw);
        const float away = abs(along) * longest;
        const float speed = length(movementAt(constants, at));
        const float distance = metresAway(constants, sceneDepth(constants, at));
        // It passed over this pixel, or this pixel's surface moved off and it shows from behind.
        const float over = notBehind(distance, centerAway) * saturate(1.0 + speed - away);
        const float uncovered = notBehind(centerAway, distance) * saturate(1.0 + centerSpeed - away);
        const float weight = saturate(over + uncovered);
        sum += max(picture.SampleLevel(linearClamp, at, 0.0).rgb, 0.0) * weight;
        total += weight;
    }
    // What the path doesn't account for is the pixel's own colour.
    output[id.xy] = float4((sum + center.rgb * (float(c_samples) - total)) / float(c_samples), center.a);
}

// The look --------------------------------------------------------------------------------------------------------------

float brightness(float3 color)
{
    return dot(color, float3(0.2126, 0.7152, 0.0722));
}

/// A number from 0 to 1 that looks random for each pixel and seed.
float random(uint2 pixel, uint seed)
{
    uint state = pixel.x * 1664525u + pixel.y * 22695477u + seed * 2654435761u; // PCG's output step on a mixed input
    state = state * 747796405u + 2891336453u;
    state = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return float((state >> 22u) ^ state) / 4294967295.0;
}

float3 withGlow(Texture2D<float4> picture, LookConstants constants, float2 uv)
{
    const SamplerState linearClamp = heapSampler(constants.linearSampler);
    float3 color = picture.SampleLevel(linearClamp, uv, 0.0).rgb;
    if (constants.glow != 0)
    {
        const Texture2D<float4> glow = ResourceDescriptorHeap[constants.glow];
        color += glow.SampleLevel(linearClamp, uv, 0.0).rgb * constants.lens.y;
    }
    return color;
}

/// Everything that changes colours, in the order light meets it: the lens (fringing, vignette), the film (grading,
/// grain).
[numthreads(8, 8, 1)]
void csLook(uint3 id : SV_DispatchThreadID)
{
    if (outsideOutput(id.xy))
    {
        return;
    }
    const LookConstants constants = loadElement<LookConstants>(g_push.userData, 0);
    const Texture2D<float4> picture = ResourceDescriptorHeap[g_push.instance & 0xFFFF];
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer & 0xFFFF];
    const float2 uv = middleOf(id.xy);
    const float2 fromMiddle = uv - 0.5;
    const float corner = dot(fromMiddle, fromMiddle) * 2.0; // 0 in the middle, 1 in the corners

    float3 color = withGlow(picture, constants, uv);
    if (constants.lens.x > 0.0)
    {
        // A lens bends red less than blue, more so towards the edges.
        const float2 shift = fromMiddle * corner * constants.lens.x;
        color.r = withGlow(picture, constants, uv - shift).r;
        color.b = withGlow(picture, constants, uv + shift).b;
    }
    color = max(color, 0.0);
    color *= 1.0 - constants.midtones.w * smoothstep(0.3, 1.0, sqrt(corner));

    color *= constants.balance.rgb;
    if (constants.balance.w != 1.0)
    {
        // Around middle grey, which stays as bright as it was.
        color = 0.18 * pow(max(color, 1e-6) / 0.18, constants.balance.w);
    }
    // The tints, by how bright the eye sees a colour rather than by its light.
    const float seen = sqrt(brightness(color));
    const float shadow = 1.0 - smoothstep(0.0, 0.45, seen);
    const float highlight = smoothstep(0.45, 1.0, seen);
    color *= constants.shadows.rgb * shadow + constants.highlights.rgb * highlight +
             constants.midtones.rgb * (1.0 - shadow - highlight);
    color = max(lerp(brightness(color).xxx, color, constants.shadows.w), 0.0);

    if (constants.highlights.w > 0.0)
    {
        // Two random numbers make a triangle around 0. Added to what the eye sees, and less in white, as on film.
        const uint2 grain = id.xy / uint(constants.lens.z);
        const float noise = random(grain, constants.seed) + random(grain, constants.seed + 0x9E3779B9u) - 1.0;
        const float3 root = sqrt(color);
        const float3 grained = max(root + noise * constants.highlights.w * saturate(1.25 - brightness(root)), 0.0);
        color = grained * grained;
    }
    output[id.xy] = float4(color, 1.0);
}
