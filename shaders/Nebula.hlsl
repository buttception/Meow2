/// Nebulas: clouds with depth, seen from outside and inside (docs/wiki/Nebulas.md).
///
/// csLight works out how much of each sun's light reaches the inside of each nebula, in a small 3D texture, a few
/// slices a frame. csMarch walks along the view through the clouds for a coarse picture and adds up what they send and
/// stop (Hillaire 2016); csAverage mixes it with the last frames', so few steps do; psNebula puts it over the scene.
///
/// g_push.frameBuffer: the frame's FrameConstants; g_push.instanceBuffer: heap index of the NebulaConstants;
/// csLight: g_push.instance: which nebula; g_push.userData: which eighth of the slices.

#include "Fog.hlsli"

#define NEBULA_MAX 8u         ///< Nebulas in a view.
#define NEBULA_SUNS 4u        ///< Suns that light them.
#define NEBULA_LAMPS 16u      ///< Lamps and flashes that do.
#define NEBULA_LIGHT_SIZE 32u ///< Texels along each side of a nebula's part of the light texture.

/// One nebula. 176 bytes; written by NebulaPass.cpp. Positions are relative to the camera.
struct NebulaData
{
    float4 center;  ///< xyz: its middle; w: the share of light lost per metre where it's thickest.
    float4 unitX;   ///< xyz: its axis / half its size, so its outline is at 1; w: coverage.
    float4 unitY;   ///< Ditto; w: softness.
    float4 unitZ;   ///< Ditto; w: detail.
    float4 noiseX;  ///< xyz: its axis in noise cubes per metre; w: where its middle is in the noise.
    float4 noiseY;  ///< Ditto.
    float4 noiseZ;  ///< Ditto.
    float4 color;   ///< rgb: of its thin parts; w: how strongly the suns light it.
    float4 deep;    ///< rgb: of its thick parts; w: anisotropy.
    float4 glow;    ///< rgb: its own light; w: 1 for a box, 0 for an ellipsoid.
    float4 more;    ///< x: its part of the light texture; y: noise texels per metre; z: the size of a billow, metres.
};

/// A sun: 32 bytes.
struct NebulaSun
{
    float4 position; ///< w 0: the direction towards it; 1: where it is.
    float4 color;    ///< rgb: its light. The first is the frame's own sun, whose colour isn't here.
};

/// A lamp or a flash of lightning: 48 bytes.
struct NebulaLamp
{
    float4 position;  ///< w: its range.
    float4 color;     ///< rgb: colour × intensity; w: the share of its light the cloud stops per metre, on average.
    float4 direction; ///< xyz: a spot's axis; w: the cosine of its outer angle, -2 for a lamp that shines all round.
};

/// What is the same for the whole view and frame. In the buffer the suns, the lamps and the nebulas follow it. Written by
/// NebulaPass.cpp.
struct NebulaConstants
{
    float4 forward;     ///< The way to a point of the view one metre ahead, in the middle.
    float4 right;       ///< And what's added to it at the right edge.
    float4 up;          ///< And at the top edge.
    float4 depthToView; ///< (y - d·w) / (d·z - x) is the distance ahead for a depth d.
    float4 previous[4]; ///< Relative to the last frame's camera → its clip space.
    float4 moved;       ///< xyz: how far the camera moved since.
    uint width;         ///< Of the coarse picture.
    uint height;
    uint count;         ///< Nebulas.
    uint sunCount;
    uint lampCount;
    uint frameNumber;   ///< Counts up, to look at other points each frame.
    uint sceneDepth;    ///< Heap indices from here on.
    uint noise;
    uint light;
    uint lightStorage;
    uint raw;
    uint rawStorage;
    uint depths;
    uint depthsStorage;
    uint history;       ///< The last frames' average; 0: none.
    uint averageStorage;
    uint average;
    uint clampSampler;  ///< Sampler heap index: linear, clamped.
    uint2 padding;
};
typedef uint CheckNebulaConstants[sizeof(NebulaConstants) == 224 ? 1 : -1];

/// How far away the empty sky counts as; a half float holds it.
static const float c_sky = 60000.0;

/// The share of a new frame in the running average.
static const float c_newest = 0.12;

/// The most points looked at along a view ray.
static const float c_mostSteps = 64.0;

NebulaConstants nebulaConstants()
{
    return loadElement<NebulaConstants>(g_push.instanceBuffer, 0);
}

// One by one from the buffer: a copy of all of them would be moved around for every point looked at.
NebulaSun nebulaSun(uint index)
{
    return heapBuffer(g_push.instanceBuffer).Load<NebulaSun>(sizeof(NebulaConstants) + index * sizeof(NebulaSun));
}

NebulaLamp nebulaLamp(uint index)
{
    const uint first = sizeof(NebulaConstants) + NEBULA_SUNS * sizeof(NebulaSun);
    return heapBuffer(g_push.instanceBuffer).Load<NebulaLamp>(first + index * sizeof(NebulaLamp));
}

NebulaData nebulaData(uint index)
{
    const uint first = sizeof(NebulaConstants) + NEBULA_SUNS * sizeof(NebulaSun) + NEBULA_LAMPS * sizeof(NebulaLamp);
    return heapBuffer(g_push.instanceBuffer).Load<NebulaData>(first + index * sizeof(NebulaData));
}

/// Where a point is in a nebula: its outline is at distance 1 (or, for a box, where one coordinate is 1).
float3 unitPoint(NebulaData nebula, float3 position)
{
    const float3 away = position - nebula.center.xyz;
    return float3(dot(away, nebula.unitX.xyz), dot(away, nebula.unitY.xyz), dot(away, nebula.unitZ.xyz));
}

/// How thick a nebula is at a point, 0..1. Step for step as Effects::nebulaDensity() (NebulaField.cpp): change both.
/// `level`: the noise's mip level; blurred noise will do for long steps.
float nebulaDensity(NebulaData nebula, Texture3D<float4> noise, float3 position, float level)
{
    const float3 q = unitPoint(nebula, position);
    const float edge = 1.0 - (nebula.glow.w != 0.0 ? max(abs(q.x), max(abs(q.y), abs(q.z))) : length(q));
    if (!(edge > 0.0))
    {
        return 0.0;
    }
    const float inside = min(edge / max(nebula.unitY.w, 1e-3), 1.0);
    const float body = inside * inside * (3.0 - 2.0 * inside);
    const float3 away = position - nebula.center.xyz;
    const float3 at = float3(dot(away, nebula.noiseX.xyz) + nebula.noiseX.w, dot(away, nebula.noiseY.xyz) + nebula.noiseY.w,
                             dot(away, nebula.noiseZ.xyz) + nebula.noiseZ.w);
    const SamplerState repeat = heapSampler(0);
    const float4 wide = noise.SampleLevel(repeat, at * 0.25, max(level - 2.0, 0.0));
    // The wide noise also pushes the billows about, which draws them out into strands like gas instead of round balls.
    const float3 pushed = at + (wide.rgb - 0.5) * (0.3 * nebula.unitZ.w);
    const float billows = noise.SampleLevel(repeat, pushed, level).r * 0.7 + wide.a * 0.3;
    const float filled = nebula.unitX.w * body;
    const float thick = saturate((billows - (1.0 - filled)) / max(filled, 0.05));
    if (!(thick > 0.0))
    {
        return 0.0;
    }
    const float2 fine = noise.SampleLevel(repeat, pushed * 4.0, level + 2.0).gb;
    const float torn = (fine.x * 0.65 + fine.y * 0.35) * nebula.unitZ.w * (1.0 - 0.7 * thick);
    return saturate(thick - torn);
}

/// Where a ray enters and leaves a nebula's outline; x >= y if it misses.
float2 nebulaSpan(NebulaData nebula, float3 along)
{
    const float3 start = unitPoint(nebula, 0.0);
    const float3 way = float3(dot(along, nebula.unitX.xyz), dot(along, nebula.unitY.xyz), dot(along, nebula.unitZ.xyz));
    if (nebula.glow.w != 0.0)
    {
        const float3 safe = float3(abs(way.x) < 1e-8 ? 1e-8 : way.x, abs(way.y) < 1e-8 ? 1e-8 : way.y,
                                   abs(way.z) < 1e-8 ? 1e-8 : way.z);
        const float3 a = (-1.0 - start) / safe;
        const float3 b = (1.0 - start) / safe;
        const float3 low = min(a, b);
        const float3 high = max(a, b);
        return float2(max(max(low.x, max(low.y, low.z)), 0.0), min(high.x, min(high.y, high.z)));
    }
    const float a = dot(way, way);
    const float b = dot(start, way);
    const float inside = b * b - a * (dot(start, start) - 1.0);
    if (inside <= 0.0)
    {
        return float2(1.0, 0.0);
    }
    const float root = sqrt(inside);
    return float2(max((-b - root) / a, 0.0), (-b + root) / a);
}

/// A number in [0, 1) per pixel that differs evenly from its neighbours' (Jimenez 2014), and from frame to frame.
float jitterOf(uint2 pixel, uint frameNumber)
{
    const float2 at = float2(pixel) + 5.588238 * float(frameNumber % 64);
    return frac(52.9829189 * frac(dot(at, float2(0.06711056, 0.00583715))));
}

/// How much of each sun's light reaches each cell of a nebula's part of the light texture.
[numthreads(8, 8, 4)]
void csLight(uint3 id : SV_DispatchThreadID)
{
    const NebulaConstants view = nebulaConstants();
    const NebulaData nebula = nebulaData(g_push.instance);
    const Texture3D<float4> noise = ResourceDescriptorHeap[view.noise];
    const uint3 cell = uint3(id.xy, id.z * 8 + g_push.userData);
    const float3 q = (float3(cell) + 0.5) / float(NEBULA_LIGHT_SIZE) * 2.0 - 1.0;
    // An axis divided by half its size, times that size squared, is the axis times it.
    const float3 middle = nebula.center.xyz + nebula.unitX.xyz * (q.x / dot(nebula.unitX.xyz, nebula.unitX.xyz)) +
                          nebula.unitY.xyz * (q.y / dot(nebula.unitY.xyz, nebula.unitY.xyz)) +
                          nebula.unitZ.xyz * (q.z / dot(nebula.unitZ.xyz, nebula.unitZ.xyz));
    float4 through = 1.0;
    for (uint sun = 0; sun < view.sunCount; ++sun)
    {
        const float4 place = nebulaSun(sun).position;
        const float3 to = place.w != 0.0 ? place.xyz - middle : place.xyz;
        const float3 along = to / max(length(to), 1e-3);
        // Longer and longer steps: what's near shapes the shadows, what's far only darkens them.
        float step = nebula.more.z * 0.15;
        float at = 0.0;
        float lost = 0.0;
        for (uint i = 0; i < 14; ++i)
        {
            const float level = clamp(log2(step * nebula.more.y) - 1.0, 0.0, 4.0);
            lost += nebulaDensity(nebula, noise, middle + along * (at + step * 0.5), level) * step;
            at += step;
            step *= 1.3;
        }
        through[sun] = exp(-lost * nebula.center.w);
    }
    RWTexture3D<float4> output = ResourceDescriptorHeap[view.lightStorage];
    output[uint3(cell.xy, cell.z + uint(nebula.more.x) * NEBULA_LIGHT_SIZE)] = through;
}

/// The light of a lamp that a piece of the way sends to the camera, per metre and before the cloud's own colour. The
/// inverse square law is summed exactly over the piece, so a lamp close to the way doesn't flicker as the points move.
float3 lampLight(NebulaLamp lamp, float3 along, float near, float far, float anisotropy)
{
    const float closest = dot(lamp.position.xyz, along);
    const float at = clamp(closest, near, far);
    const float3 d = along * at - lamp.position.xyz;
    const float distance2 = dot(d, d);
    const float range2 = lamp.position.w * lamp.position.w;
    if (distance2 >= range2)
    {
        return 0.0;
    }
    const float h = sqrt(max(dot(lamp.position.xyz, lamp.position.xyz) - closest * closest, 0.25));
    const float falloff = (atan((far - closest) / h) - atan((near - closest) / h)) / (h * max(far - near, 1e-3));
    const float ratio = distance2 / range2;
    const float window = saturate(1.0 - ratio * ratio);
    const float distance = sqrt(distance2);
    const float3 toLamp = -d / max(distance, 1e-4);
    float lit = falloff * window * window * exp(-distance * lamp.color.w);
    if (lamp.direction.w > -1.5)
    {
        lit *= smoothstep(lamp.direction.w, lerp(lamp.direction.w, 1.0, 0.4), dot(-toLamp, lamp.direction.xyz));
    }
    // Light bounces around in a thick cloud, so a good part comes from all sides whatever the direction.
    return lamp.color.rgb * lit * lerp(fogPhase(anisotropy, dot(along, toLamp)), 1.0 / (4.0 * c_pi), 0.5);
}

/// The light of the clouds along each view ray and what they let through; and the depths they lie at.
[numthreads(8, 8, 1)]
void csMarch(uint3 id : SV_DispatchThreadID)
{
    const NebulaConstants view = nebulaConstants();
    if (id.x >= view.width || id.y >= view.height)
    {
        return;
    }
    const FrameConstants frame = frameConstants();
    const float2 size = float2(view.width, view.height);
    const float2 uv = (float2(id.xy) + 0.5) / size;

    // The nearest and the farthest surface behind this coarse pixel take turns, like a chessboard, so each side of an
    // edge has a neighbour that knows it.
    const Texture2D<float> depthTexture = ResourceDescriptorHeap[view.sceneDepth];
    float2 sceneSize;
    depthTexture.GetDimensions(sceneSize.x, sceneSize.y);
    const float2 spread = 0.25 / size;
    float nearest = 0.0;
    float farthest = 1.0;
    for (uint corner = 0; corner < 4; ++corner)
    {
        const float2 at = uv + spread * float2(corner & 1 ? 1.0 : -1.0, corner & 2 ? 1.0 : -1.0);
        const float stored = depthTexture.Load(int3(min(at * sceneSize, sceneSize - 1.0), 0));
        nearest = max(nearest, stored); // reversed: larger is nearer
        farthest = min(farthest, stored);
    }
    const float stored = ((id.x + id.y) & 1) != 0 ? nearest : farthest;
    const float4 toView = view.depthToView;
    const float surface =
        stored > 0.0 ? min((toView.y - stored * toView.w) / (stored * toView.z - toView.x), c_sky) : c_sky;

    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float3 ray = view.forward.xyz + view.right.xyz * ndc.x + view.up.xyz * ndc.y; // one metre ahead
    const float metres = length(ray);                                                   // and that far away
    const float3 along = ray / metres;
    const float end = surface * metres;

    float2 spans[NEBULA_MAX];
    float from = end;
    float to = 0.0;
    float billow = 1e6;
    uint i;
    for (i = 0; i < view.count; ++i)
    {
        const NebulaData nebula = nebulaData(i);
        spans[i] = nebulaSpan(nebula, along);
        spans[i].y = min(spans[i].y, end);
        if (spans[i].x < spans[i].y)
        {
            from = min(from, spans[i].x);
            to = max(to, spans[i].y);
            billow = min(billow, nebula.more.z);
        }
    }

    RWTexture2D<float4> raw = ResourceDescriptorHeap[view.rawStorage];
    RWTexture2D<float4> depths = ResourceDescriptorHeap[view.depthsStorage];
    float3 light = 0.0;
    float through = 1.0;
    float first = -1.0; // where the cloud begins
    float middle = 0.0; // where it stops the light, on average
    if (from < to)
    {
        const Texture3D<float4> noise = ResourceDescriptorHeap[view.noise];
        const Texture3D<float4> lightTexture = ResourceDescriptorHeap[view.light];
        const SamplerState smooth = heapSampler(view.clampSampler);
        const float3 sky = fogSkylight(frame);
        float3 sunColors[NEBULA_SUNS];
        for (i = 0; i < view.sunCount; ++i)
        {
            sunColors[i] = i == 0 ? sunlight(frame) : nebulaSun(i).color.rgb;
        }
        // Steps grow with the distance, as things look smaller there: short in the billow around the camera.
        const float base = billow * 0.8;
        const float growth = log((to + base) / (from + base));
        const float steps = clamp(ceil(growth / 0.055), 8.0, c_mostSteps);
        const float ratio = exp(growth / steps);
        const float jitter = jitterOf(id.xy, view.frameNumber);
        float near = from;
        for (float step = 0.0; step < steps && through > 0.01; step += 1.0)
        {
            const float far = min((near + base) * ratio - base, to);
            const float length = far - near;
            const float at = near + length * jitter;
            const float3 position = along * at;
            for (i = 0; i < view.count; ++i)
            {
                if (at < spans[i].x || at >= spans[i].y)
                {
                    continue;
                }
                const NebulaData nebula = nebulaData(i);
                // Finer than the step is long: the points differ from frame to frame, so the average takes it all in.
                const float level = clamp(log2(length * nebula.more.y) - 3.0, 0.0, 2.0);
                const float density = nebulaDensity(nebula, noise, position, level);
                if (density <= 0.0)
                {
                    continue;
                }
                const float3 q = unitPoint(nebula, position) * 0.5 + 0.5;
                const float margin = 0.5 / float(NEBULA_LIGHT_SIZE); // stays out of the next nebula's part
                const float3 cell = float3(q.xy, (nebula.more.x + clamp(q.z, margin, 1.0 - margin)) / float(NEBULA_MAX));
                const float4 reach = lightTexture.SampleLevel(smooth, cell, 0.0);
                const float anisotropy = nebula.deep.w;
                float3 arriving = sky * (1.0 - 0.6 * density);
                for (uint sun = 0; sun < view.sunCount; ++sun)
                {
                    const float4 place = nebulaSun(sun).position;
                    const float3 toSun = place.w != 0.0 ? normalize(place.xyz - position) : place.xyz;
                    const float cosine = dot(along, toSun);
                    // Light that bounced more than once: it gets deeper, and comes from more sides (Wrenninge 2013).
                    const float lit = reach[sun] * fogPhase(anisotropy, cosine) +
                                      0.35 * pow(reach[sun], 0.3) * fogPhase(anisotropy * 0.4, cosine);
                    // A surface facing the sun gets its light over π; the factor puts clouds on the same scale.
                    arriving += sunColors[sun] * (lit * nebula.color.w * c_pi);
                }
                for (uint lamp = 0; lamp < view.lampCount; ++lamp)
                {
                    arriving += lampLight(nebulaLamp(lamp), along, near, far, anisotropy) * c_pi;
                }
                // Light takes on the deep colour on its long way through, as well as where the cloud is thick.
                const float deep = max(density, view.sunCount > 0 ? 0.9 - 0.9 * reach.x : 0.0);
                const float3 sent = arriving * lerp(nebula.color.rgb, nebula.deep.rgb, deep) + nebula.glow.rgb;
                const float left = exp(-density * nebula.center.w * length);
                const float stopped = through * (1.0 - left);
                light += sent * stopped;
                middle += at * stopped;
                through *= left;
                if (first < 0.0)
                {
                    first = near;
                }
            }
            near = far;
        }
    }
    const float hidden = 1.0 - through;
    if (through <= 0.01)
    {
        through = 0.0; // the walk stopped here: as if there were nothing behind
    }
    raw[id.xy] = float4(min(light, 60000.0), through);
    const float begin = max(first, 0.0) / metres;
    const float mean = hidden > 0.0 ? middle / hidden / metres : 0.0;
    depths[id.xy] = float4(begin, begin + max(mean - begin, 0.0) * 2.0, -log(max(through, 0.005)), surface);
}

/// Mixes the new picture with the average of the ones before, moved with the camera.
[numthreads(8, 8, 1)]
void csAverage(uint3 id : SV_DispatchThreadID)
{
    const NebulaConstants view = nebulaConstants();
    if (id.x >= view.width || id.y >= view.height)
    {
        return;
    }
    const Texture2D<float4> raw = ResourceDescriptorHeap[view.raw];
    RWTexture2D<float4> output = ResourceDescriptorHeap[view.averageStorage];
    const float4 now = raw.Load(int3(id.xy, 0));
    if (view.history == 0)
    {
        output[id.xy] = now;
        return;
    }
    const Texture2D<float4> depths = ResourceDescriptorHeap[view.depths];
    const float4 seen = depths.Load(int3(id.xy, 0));
    // Only neighbours whose view ends about as far away have a say: next to a ship's edge the others see less cloud.
    float count = 0.0;
    float4 mean = 0.0;
    float4 squares = 0.0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const int2 at = clamp(int2(id.xy) + int2(x, y), 0, int2(view.width, view.height) - 1);
            const float other = depths.Load(int3(at, 0)).w;
            if (min(other, seen.w) < 0.7 * max(other, seen.w))
            {
                continue;
            }
            const float4 value = raw.Load(int3(at, 0));
            mean += value;
            squares += value * value;
            count += 1.0;
        }
    }
    mean /= count;
    const float4 spread = sqrt(max(squares / count - mean * mean, 0.0));

    const float depth = seen.z > 0.001 ? (seen.x + seen.y) * 0.5 : seen.w;
    const float2 size = float2(view.width, view.height);
    const float2 uv = (float2(id.xy) + 0.5) / size;
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float3 position = (view.forward.xyz + view.right.xyz * ndc.x + view.up.xyz * ndc.y) * depth + view.moved.xyz;
    const float4 before =
        mul(float4(position, 1.0), float4x4(view.previous[0], view.previous[1], view.previous[2], view.previous[3]));
    const float2 beforeUv = float2(before.x, -before.y) / max(before.w, 1e-6) * 0.5 + 0.5;
    if (before.w <= 0.0 || any(beforeUv < 0.0) || any(beforeUv > 1.0))
    {
        output[id.xy] = mean; // nothing to average with over time, so over the neighbours
        return;
    }
    const Texture2D<float4> history = ResourceDescriptorHeap[view.history];
    // What the neighbours say is possible: a flash that's over, or a ship that flew by, leaves no trace.
    const float4 old = clamp(history.SampleLevel(heapSampler(view.clampSampler), beforeUv, 0.0), mean - spread * 1.5,
                             mean + spread * 1.5);
    // The points looked at are spread evenly over each 3 x 3 pixels, so their mean has far less noise than one alone.
    output[id.xy] = lerp(old, lerp(now, mean, 0.75), c_newest);
}

struct FullscreenOutput
{
    float4 position : SV_Position;
};

/// A triangle that covers the screen.
FullscreenOutput vsFullscreen(uint vertexId : SV_VertexID)
{
    FullscreenOutput output;
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    output.position = float4(corner * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

/// Puts the clouds over the picture, blended: alpha is what they hide.
#if MULTISAMPLED
float4 psNebula(FullscreenOutput input, uint sampleIndex : SV_SampleIndex) : SV_Target
#else
float4 psNebula(FullscreenOutput input) : SV_Target
#endif
{
    const NebulaConstants view = nebulaConstants();
    float2 sceneSize;
#if MULTISAMPLED
    const Texture2DMS<float> depthTexture = ResourceDescriptorHeap[g_push.userData];
    float samples;
    depthTexture.GetDimensions(sceneSize.x, sceneSize.y, samples);
    const float stored = depthTexture.Load(int2(input.position.xy), sampleIndex);
#else
    const Texture2D<float> depthTexture = ResourceDescriptorHeap[view.sceneDepth];
    depthTexture.GetDimensions(sceneSize.x, sceneSize.y);
    const float stored = depthTexture.Load(int3(input.position.xy, 0));
#endif
    const float4 toView = view.depthToView;
    const float surface =
        stored > 0.0 ? min((toView.y - stored * toView.w) / (stored * toView.z - toView.x), c_sky) : c_sky;

    // Between the four coarse pixels around, those whose surface is about as far away as this pixel's count.
    const Texture2D<float4> average = ResourceDescriptorHeap[view.average];
    const Texture2D<float4> depths = ResourceDescriptorHeap[view.depths];
    const float2 size = float2(view.width, view.height);
    const float2 at = input.position.xy / sceneSize * size - 0.5;
    const int2 base = int2(floor(at));
    const float2 share = at - float2(base);
    float4 sum = 0.0;
    float weights = 0.0;
    for (int corner = 0; corner < 4; ++corner)
    {
        const int2 offset = int2(corner & 1, corner >> 1);
        const int2 texel = clamp(base + offset, 0, int2(size) - 1);
        const float2 near = lerp(1.0 - share, share, float2(offset));
        const float other = depths.Load(int3(texel, 0)).w;
        const float weight = (near.x * near.y + 1e-3) / (0.02 + abs(other - surface) / max(min(other, surface), 1e-3));
        sum += average.Load(int3(texel, 0)) * weight;
        weights += weight;
    }
    sum /= weights;
    const float hidden = 1.0 - sum.a;
    if (hidden < 1e-4)
    {
        discard;
    }
    return float4(sum.rgb * (frameConstants().sunColor.w / hidden), hidden);
}
