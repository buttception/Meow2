/// Bounced light for 2D scenes (Meow2/Graphics/Renderer/Bounce2D.h) by radiance cascades (Alexander Sannikov, "Radiance
/// Cascades: A Novel Approach to Calculating Global Illumination", 2023).
///
/// Everything happens on a map of the world around the view, seen from the front: what glows and what walls reflect
/// (Sprites.hlsl psSurface), and what's solid (psSolid). A grid of probes then gathers the light arriving from every
/// direction. Close by, light changes quickly from place to place but a few directions tell it all; far away it's the
/// other way round. So cascade 0 has many probes that look in 4 directions a few texels far, and each next one has a
/// quarter of the probes, looking in 4 times the directions over a range 4 times longer, starting where the previous one
/// stops. They all cost the same, and a handful covers the whole map. From the coarsest to the finest, each takes what
/// the next one saw wherever its own rays hit nothing.
///
/// Push constants of every entry:
///   frameBuffer    the heap index of the constants (BounceConstants), with psSolid's vertices after them
///   instanceBuffer the output's writable heap index
///   instance       the input's heap index: csSpread the nearest surfaces so far, csCascade the next cascade,
///                  csResolve cascade 0
///   userData       csSpread: how far to look, csCascade: which cascade

#include "Lights2D.hlsli"

/// Constants in Bounce2D.cpp. 64 bytes.
struct BounceConstants
{
    float2 origin;   ///< The map's corner with the smallest X and Y, world units.
    float texelSize; ///< A texel's width and height, world units.
    float intensity; ///< How strong the result is.
    uint2 size;      ///< The map in texels.
    uint reflected;  ///< Heap index: what walls reflect of the light on them, 0 to 1.
    uint emitted;    ///< Heap index: what glows.
    uint solid;      ///< Heap index: how many solids cover each texel; 0: open.
    uint nearest;    ///< Heap index: the nearest surface (xy) and the nearest open texel (zw); negative: none near.
    uint light;      ///< Heap index: the lamps' light on open texels beside surfaces, w: 1 where that is.
    uint lighting;   ///< Heap index of the 2D lighting.
    uint cascades;   ///< How many there are.
    uint3 padding;
};

static const uint c_constantBytes = 64;
static const float c_firstRange = 4.0;      ///< How far cascade 0 looks, texels.
static const float c_hit = 0.8;             ///< A ray this near a surface texel's middle hits it, texels: just over half
                                            ///< a texel's diagonal, so none slips between two that touch at a corner.
static const float c_searchRange = 100.0;   ///< Without a surface in `nearest` there's none within this many texels.
static const uint c_maxSteps = 48;          ///< Per ray and cascade.
static const float c_leastGlow = 0.1;       ///< Sprites glowing less than this are left out: they'd block light.
static const float c_brightest = 1000.0;
static const float c_reachIntoSolids = 0.25; ///< World units into a solid after which the light is down to a third:
                                             ///< a wall shows a lit rim, and doesn't look lit from inside.

BounceConstants bounceConstants()
{
    return heapBuffer(g_push.frameBuffer).Load<BounceConstants>(0);
}

// ---- What's solid: the occluders' outlines. Each edge's area down to the map's bottom edge counts +1 or -1 by which
// way the edge runs (Bounce2D.cpp solidTriangles()); added up, that's 1 inside an outline and 0 outside and in holes.

struct SolidOutput
{
    float4 position : SV_Position;
    nointerpolation float winding : TEXCOORD0;
};

SolidOutput vsSolid(uint vertexId : SV_VertexID)
{
    const BounceConstants constants = bounceConstants();
    const float3 vertex = heapBuffer(g_push.frameBuffer).Load<float3>(c_constantBytes + vertexId * 12);
    const float2 part = (vertex.xy - constants.origin) / (constants.texelSize * float2(constants.size));
    SolidOutput output;
    output.position = float4(part.x * 2.0 - 1.0, 1.0 - part.y * 2.0, 0.5, 1.0); // the map's first row is its lowest Y
    output.winding = vertex.z;
    return output;
}

float4 psSolid(SolidOutput input) : SV_Target
{
    return float4(input.winding, 0.0, 0.0, 0.0);
}

// ---- The map.

bool isSolid(BounceConstants constants, int2 texel)
{
    const Texture2D<float4> solid = ResourceDescriptorHeap[constants.solid];
    return solid.Load(int3(texel, 0)).x > 0.5;
}

/// What a texel gives off by itself; nothing where that's too faint to count.
float3 glowAt(BounceConstants constants, int2 texel)
{
    const Texture2D<float4> emitted = ResourceDescriptorHeap[constants.emitted];
    const float3 glow = clamp(emitted.Load(int3(texel, 0)).rgb, 0.0, c_brightest);
    return max(glow.r, max(glow.g, glow.b)) >= c_leastGlow ? glow : float3(0.0, 0.0, 0.0);
}

/// Each texel starts knowing only itself.
[numthreads(8, 8, 1)]
void csSeed(uint3 id : SV_DispatchThreadID)
{
    const BounceConstants constants = bounceConstants();
    if (any(id.xy >= constants.size))
    {
        return;
    }
    const bool solid = isSolid(constants, id.xy);
    const bool surface = solid || any(glowAt(constants, id.xy) > 0.0);
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    output[id.xy] = float4(surface ? float2(id.xy) : -1.0, solid ? -1.0 : float2(id.xy));
}

/// Jump flooding (Guodong Rong and Tiow-Seng Tan, 2006): every texel asks eight others at a distance for the nearest
/// they know, and halving that distance each time spreads the answer everywhere in a few passes.
[numthreads(8, 8, 1)]
void csSpread(uint3 id : SV_DispatchThreadID)
{
    const BounceConstants constants = bounceConstants();
    if (any(id.xy >= constants.size))
    {
        return;
    }
    const Texture2D<float4> known = ResourceDescriptorHeap[g_push.instance];
    const float2 here = float2(id.xy);
    float4 best = -1.0;
    float2 bestDistance = 1e9;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const int2 at = int2(id.xy) + int2(x, y) * int(g_push.userData);
            if (any(at < 0) || any(at >= int2(constants.size)))
            {
                continue;
            }
            const float4 theirs = known.Load(int3(at, 0));
            const float toSurface = theirs.x < 0.0 ? 1e9 : length(theirs.xy - here);
            const float toOpen = theirs.z < 0.0 ? 1e9 : length(theirs.zw - here);
            if (toSurface < bestDistance.x)
            {
                bestDistance.x = toSurface;
                best.xy = theirs.xy;
            }
            if (toOpen < bestDistance.y)
            {
                bestDistance.y = toOpen;
                best.zw = theirs.zw;
            }
        }
    }
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    output[id.xy] = best;
}

/// The lamps' light just in front of surfaces, where rays that hit them look it up. Taken from in front rather than from
/// the wall itself, whose far side would otherwise pass the light on into the next room.
[numthreads(8, 8, 1)]
void csLight(uint3 id : SV_DispatchThreadID)
{
    const BounceConstants constants = bounceConstants();
    if (any(id.xy >= constants.size))
    {
        return;
    }
    const Texture2D<float4> nearestMap = ResourceDescriptorHeap[constants.nearest];
    const float2 surface = nearestMap.Load(int3(id.xy, 0)).xy;
    const float apart = surface.x < 0.0 ? 1e9 : length(surface - float2(id.xy));
    float4 light = 0.0;
    if (constants.lighting != 0 && apart < 5.0 && !isSolid(constants, id.xy))
    {
        const float2 world = constants.origin + (float2(id.xy) + 0.5) * constants.texelSize;
        light = float4(min(lampLight2D(constants.lighting, world), c_brightest), 1.0);
    }
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    output[id.xy] = light;
}

// ---- The cascades.

/// Where cascade `index` starts looking, texels from its probes: 0, 4, 20, 84, 340, 1364.
float rangeStart(uint index)
{
    return c_firstRange * (float(1u << (2 * index)) - 1.0) / 3.0;
}

/// Texels between a cascade's probes.
uint probeSpacing(uint index)
{
    return 2u << index;
}

/// What a ray that has come to a surface sees there: its own glow, and what it reflects of the lamps' light in front.
float3 surfaceLight(BounceConstants constants, int2 surface, float2 at, float2 direction)
{
    float3 result = glowAt(constants, surface);
    if (isSolid(constants, surface))
    {
        const Texture2D<float4> light = ResourceDescriptorHeap[constants.light];
        const Texture2D<float4> reflected = ResourceDescriptorHeap[constants.reflected];
        const float2 front = clamp(at - direction * 1.5, 0.5, float2(constants.size) - 0.5) / float2(constants.size);
        const float4 lamps = light.SampleLevel(heapSampler(0), front, 0.0);
        if (lamps.a > 0.01)
        {
            result += saturate(reflected.Load(int3(surface, 0)).rgb) * (lamps.rgb / lamps.a);
        }
    }
    return result;
}

/// Follows a ray from one place on the map to another: each step is as long as the way to the nearest surface, so empty
/// space costs little.
/// @return rgb: the light from what it hits, a: 1 when it hits something (leaving the map counts: nothing is there).
float4 trace(BounceConstants constants, float2 from, float2 to)
{
    const Texture2D<float4> nearestMap = ResourceDescriptorHeap[constants.nearest];
    const float2 way = to - from;
    const float distance = max(length(way), 1e-3);
    const float2 direction = way / distance;
    float gone = 0.0;
    for (uint i = 0; i < c_maxSteps && gone < distance; ++i)
    {
        const float2 at = from + direction * gone;
        if (any(at < 0.0) || any(at >= float2(constants.size)))
        {
            return float4(0.0, 0.0, 0.0, 1.0);
        }
        const float2 surface = nearestMap.Load(int3(at, 0)).xy;
        const float apart = surface.x < 0.0 ? c_searchRange : length(surface + 0.5 - at);
        if (apart < c_hit)
        {
            return float4(surfaceLight(constants, int2(surface), at, direction), 1.0);
        }
        gone += max(apart - c_hit, 0.5);
    }
    return 0.0;
}

/// Whether light can be at a probe: it sits between four texels, none of them solid.
bool isOpen(BounceConstants constants, uint2 probe)
{
    const int2 corner = int2(probe * 2);
    return !isSolid(constants, corner) && !isSolid(constants, corner + int2(1, 0)) &&
           !isSolid(constants, corner + int2(0, 1)) && !isSolid(constants, corner + int2(1, 1));
}

/// One output texel is the mean of 4 neighbouring directions of a probe, which is what the cascade
/// before asks for. A probe's directions lie together in a square. For cascade 0 the 4 directions are all there are, so
/// its output is the light itself, w: 1 where the probe isn't in a solid.
[numthreads(8, 8, 1)]
void csCascade(uint3 id : SV_DispatchThreadID)
{
    const BounceConstants constants = bounceConstants();
    const uint2 size = constants.size / 2;
    if (any(id.xy >= size))
    {
        return;
    }
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    const uint index = g_push.userData;
    const uint2 probe = id.xy >> index;
    if (index == 0 && !isOpen(constants, probe))
    {
        output[id.xy] = 0.0;
        return;
    }
    const uint2 part = id.xy & ((1u << index) - 1);
    const uint first = ((part.y << index) | part.x) * 4;
    const float turn = 6.2831853 / float(4u << (2 * index));
    const float2 at = (float2(probe) + 0.5) * float(probeSpacing(index));
    const float start = rangeStart(index);
    const float end = rangeStart(index + 1);

    const bool last = index + 1 >= constants.cascades;
    const Texture2D<float4> next = ResourceDescriptorHeap[g_push.instance];
    const float nextSpacing = float(probeSpacing(index + 1));
    const int2 nextProbes = int2(size >> (index + 1));
    const float2 between = at / nextSpacing - 0.5;
    const int2 corner = int2(floor(between));
    const float2 share = between - float2(corner);

    float3 total = 0.0;
    for (uint ray = first; ray < first + 4; ++ray)
    {
        const float angle = (float(ray) + 0.5) * turn;
        const float2 direction = float2(cos(angle), sin(angle));
        const float2 from = at + direction * start;
        if (last)
        {
            total += trace(constants, from, at + direction * end).rgb;
            continue;
        }
        // To where each of the four probes around takes over, not straight on: their rays start beside this one's end,
        // and light would slip past thin walls in the gap.
        const uint2 nextPart = uint2(ray & ((2u << index) - 1), ray >> (index + 1));
        for (uint i = 0; i < 4; ++i)
        {
            const int2 side = int2(i & 1, i >> 1);
            const int2 nextProbe = clamp(corner + side, int2(0, 0), nextProbes - 1);
            const float2 nextAt = (float2(nextProbe) + 0.5) * nextSpacing;
            const float4 seen = trace(constants, from, nextAt + direction * end);
            const float3 beyond = next.Load(int3((uint2(nextProbe) << (index + 1)) + nextPart, 0)).rgb;
            const float weight = (side.x == 1 ? share.x : 1.0 - share.x) * (side.y == 1 ? share.y : 1.0 - share.y);
            total += (seen.a > 0.5 ? seen.rgb : beyond) * weight;
        }
    }
    output[id.xy] = float4(min(total * 0.25, c_brightest), 1.0);
}

/// The light for sprites to look up: smoothed a little in the open, and carried into solids from their nearest open
/// place, fainter the deeper, so walls show it too.
[numthreads(8, 8, 1)]
void csResolve(uint3 id : SV_DispatchThreadID)
{
    const BounceConstants constants = bounceConstants();
    const int2 size = int2(constants.size / 2);
    if (any(int2(id.xy) >= size))
    {
        return;
    }
    const Texture2D<float4> gathered = ResourceDescriptorHeap[g_push.instance];
    float2 middle = float2(id.xy) + 0.5;
    float apart = 1.0; // between the looks, probes
    float strength = constants.intensity;
    if (gathered.Load(int3(id.xy, 0)).a < 0.5)
    {
        const Texture2D<float4> nearestMap = ResourceDescriptorHeap[constants.nearest];
        const float2 open = nearestMap.Load(int3(id.xy * 2, 0)).zw;
        if (open.x < 0.0)
        {
            strength = 0.0; // too deep
        }
        const float depth = length(open - float2(id.xy * 2));
        strength *= exp(-depth * constants.texelSize / c_reachIntoSolids);
        middle = (open + 0.5) * 0.5;
        apart = 1.0 + depth * 0.25; // wider the deeper, or the light would run in straight stripes from the edge
    }
    float4 sum = 0.0;
    for (int y = -2; y <= 2; ++y)
    {
        for (int x = -2; x <= 2; ++x)
        {
            const int2 at = int2(floor(middle + float2(x, y) * apart));
            if (any(at < 0) || any(at >= size))
            {
                continue;
            }
            const int2 halfway = int2(floor(middle + float2(x, y) * apart * 0.5));
            if (gathered.Load(int3(clamp(halfway, int2(0, 0), size - 1), 0)).a < 0.5)
            {
                continue; // across a thin wall
            }
            const float4 light = gathered.Load(int3(at, 0)); // 0 in solids, which then don't count
            sum += light * ((3.0 - abs(float(x))) * (3.0 - abs(float(y))));
        }
    }
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    output[id.xy] = float4(sum.a > 0.0 ? sum.rgb / sum.a * strength : float3(0.0, 0.0, 0.0), 1.0);
}

typedef uint Meow2CheckBounceConstants[sizeof(BounceConstants) == 64 ? 1 : -1];
