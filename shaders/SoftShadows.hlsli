// Shadow map lookups with edges that soften with distance, for the local lights' atlas and the sun's cascades.
//
// A light with a size casts a sharp shadow where an object touches the ground and a blurred one farther away, because
// from a point near the edge only part of the lamp is hidden. Percentage-closer soft shadows (PCSS, Fernando 2005)
// work out how much: first the map is searched around the point for what's in the way (the blockers), then similar
// triangles give the width of the half-shadow (penumbra) from the blockers' average distance, and the shadow is
// averaged over that width.
//
// The samples lie on the receiving surface rather than across the light's direction, so a flat surface compares each
// sample with its own depth there and doesn't shadow itself however wide the blur is.
#ifndef MEOW2_SOFT_SHADOWS_HLSLI
#define MEOW2_SOFT_SHADOWS_HLSLI

#include "Common.hlsli"

static const uint c_blockerSamples = 16; ///< Samples that look for what's in the way.
static const uint c_fewestSamples = 8;   ///< Samples of the sharpest edge.
static const uint c_mostSamples = 32;    ///< Samples of the softest one.

/// An angle for a pixel, spread evenly among its neighbours (Jimenez 2014, interleaved gradient noise): each pixel turns
/// its samples by it, so too few samples show as fine grain and not as bands.
float shadowRotation(uint2 pixel)
{
    return frac(52.9829189 * frac(dot(float2(pixel), float2(0.06711056, 0.00583715)))) * 6.2831853;
}

/// One of `count` points spread evenly over a disc of radius 1 (a sunflower's seeds, Vogel 1979).
float2 discSample(uint index, uint count, float rotation)
{
    const float angle = float(index) * 2.39996323 + rotation;
    return sqrt((float(index) + 0.5) / float(count)) * float2(cos(angle), sin(angle));
}

/// Moves an offset made across the light's direction along it, until it lies on the surface with that normal. At most
/// twice its length, so a surface almost edge on to the light doesn't send its samples far away.
float3 ontoSurface(float3 offset, float3 normal, float3 toLight)
{
    const float most = 2.0 * length(offset);
    return offset - toLight * clamp(dot(offset, normal) / max(dot(normal, toLight), 0.05), -most, most);
}

/// Two axes across a direction.
void axesAcross(float3 direction, out float3 across, out float3 up)
{
    across = normalize(abs(direction.y) < 0.9 ? cross(float3(0, 1, 0), direction) : cross(float3(1, 0, 0), direction));
    up = cross(direction, across);
}

/// How much of a point in a depth map is lit, blended between the four texels around it. `low` and `high` are the
/// first and last texel it may read (the light's own square of an atlas).
float litBetweenTexels(Texture2D<float> map, SamplerState nearest, float2 texel, float depth, float2 low, float2 high,
                       float texelSize)
{
    const float2 base = clamp(floor(texel - 0.5), low, high - 1.0);
    const float2 f = saturate(texel - 0.5 - base);
    // The four texels that meet at this corner: w z above, x y below.
    const float4 lit = select(depth >= map.GatherRed(nearest, (base + 1.0) * texelSize), 1.0, 0.0);
    return lerp(lerp(lit.w, lit.z, f.x), lerp(lit.x, lit.y, f.x), f.y);
}

/// Where a local light's shadow map sees a point.
struct LightShadowPoint
{
    float4 tile;  ///< LightShadowFace::tile of the map it's in.
    float2 texel; ///< Where in the atlas, in texels.
    float depth;  ///< Its distance along the map's axis.
};

/// Finds it, for a point relative to the light. A cube's face is the axis with the largest coordinate; each sample
/// finds its own, so a blur runs on from one face to the next without a seam.
LightShadowPoint lightShadowProject(FrameConstants frame, LightData light, float3 d)
{
    const ByteAddressBuffer buffer = heapBuffer(frame.lightShadows);
    uint face = uint(light.shadow.x);
    float2 ndc;
    LightShadowPoint found;
    if ((uint(light.shadow.z) & 1u) != 0)
    {
        const float3 a = abs(d);
        if (a.x >= a.y && a.x >= a.z)
        {
            face += d.x > 0.0 ? 0 : 1;
            ndc = float2(d.x > 0.0 ? -d.z : d.z, d.y);
            found.depth = a.x;
        }
        else if (a.y >= a.z)
        {
            face += d.y > 0.0 ? 2 : 3;
            ndc = float2(d.x, d.y > 0.0 ? -d.z : d.z);
            found.depth = a.y;
        }
        else
        {
            face += d.z > 0.0 ? 4 : 5;
            ndc = float2(d.z > 0.0 ? d.x : -d.x, d.y);
            found.depth = a.z;
        }
        found.tile = buffer.Load<float4>(sizeof(LightShadowHeader) + face * sizeof(LightShadowFace));
    }
    else
    {
        const LightShadowFace cone =
            buffer.Load<LightShadowFace>(sizeof(LightShadowHeader) + face * sizeof(LightShadowFace));
        ndc = float2(dot(d, cone.right.xyz), dot(d, cone.up.xyz));
        found.depth = dot(d, light.direction.xyz);
        found.tile = cone.tile;
    }
    found.depth = max(found.depth, 1e-4);
    ndc /= found.depth;
    found.texel = found.tile.xy + float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * found.tile.z;
    return found;
}

/// Heap index of the view's RayShadowConstants while a pass may read its ray-traced shadows: only deferred lighting sets
/// it, because they belong to the opaque surface in each pixel. 0: shadow maps only.
static uint g_rayShadows = 0;

/// A light's ray-traced shadow at a pixel, if it has one this frame: 1 lit, 0 in shadow.
bool tracedShadow(uint slot, uint2 pixel, out float lit)
{
    lit = 1.0;
    if (g_rayShadows == 0)
    {
        return false;
    }
    const uint result = heapBuffer(g_rayShadows).Load(slot * 4);
    if (result == 0)
    {
        return false;
    }
    const Texture2D<float> image = ResourceDescriptorHeap[NonUniformResourceIndex(result)];
    lit = image.Load(int3(pixel, 0));
    return true;
}

/// How much of a local light reaches a point: 1 lit, 0 in shadow.
float localLightShadow(FrameConstants frame, LightData light, float3 position, float3 normal, uint2 pixel)
{
    float traced;
    const uint slot = uint(light.shadow.z) >> 1; // 0 is the sun's: a lamp with it isn't ray traced
    if (slot != 0 && tracedShadow(slot, pixel, traced))
    {
        return traced;
    }
    if (light.shadow.x < 0.0)
    {
        return 1.0;
    }
    const LightShadowHeader header = loadElement<LightShadowHeader>(frame.lightShadows, 0);
    const Texture2D<float> atlas = ResourceDescriptorHeap[header.atlas];
    const SamplerState nearest = SamplerDescriptorHeap[header.samplerIndex];
    const float near = light.shadow.w;

    // Pushed off the surface by about a texel, or it would shadow itself in stripes (as for the sun).
    float3 d = position - light.position.xyz;
    const LightShadowPoint middle = lightShadowProject(frame, light, d);
    const float texelWorld = middle.tile.w * middle.depth;
    d += normal * texelWorld * 1.5;
    const float reach = length(d);
    const float3 toLight = -d / max(reach, 1e-4);
    float3 across;
    float3 up;
    axesAcross(toLight, across, up);
    const float rotation = shadowRotation(pixel);

    float radius = texelWorld;
    const float lamp = light.shadow.y;
    if (lamp > 0.0)
    {
        // Twice the lamp's radius finds blockers down to a third of the way from the lamp; nearer ones blur no wider.
        const float search = max(min(lamp * 2.0, reach * 0.25), texelWorld);
        float sum = 0.0;
        float blockers = 0.0;
        for (uint i = 0; i < c_blockerSamples; ++i)
        {
            const float2 at = discSample(i, c_blockerSamples, rotation) * search;
            const LightShadowPoint p =
                lightShadowProject(frame, light, d + ontoSurface(across * at.x + up * at.y, normal, toLight));
            const float2 texel = clamp(floor(p.texel), p.tile.xy, p.tile.xy + p.tile.z - 1.0);
            const float stored = atlas.Load(int3(texel, 0));
            if (stored * (p.depth - texelWorld) > near)
            {
                sum += p.depth * stored / near - 1.0; // (its distance - the blocker's) / the blocker's
                blockers += 1.0;
            }
        }
        if (blockers == 0.0)
        {
            return 1.0;
        }
        radius = clamp(lamp * sum / blockers, texelWorld, search);
    }

    const uint count = uint(clamp(radius / texelWorld * 8.0, float(c_fewestSamples), float(c_mostSamples)));
    float lit = 0.0;
    for (uint i = 0; i < count; ++i)
    {
        const float2 at = discSample(i, count, rotation) * radius;
        const LightShadowPoint p =
            lightShadowProject(frame, light, d + ontoSurface(across * at.x + up * at.y, normal, toLight));
        lit += litBetweenTexels(atlas, nearest, p.texel, near / max(p.depth - texelWorld * 0.5, near), p.tile.xy,
                                p.tile.xy + p.tile.z - 1.0, header.texelSize);
    }
    return lit / float(count);
}

/// How much of the sun reaches a point of a cascade, with edges as soft as the sun's disc makes them. The same two
/// steps; the sun's rays are parallel, so the blur grows with the blocker's distance alone.
float softShadowCascade(ShadowConstants shadows, uint index, float3 position, float3 normal, float3 toSun, uint2 pixel)
{
    const ShadowCascadeData cascade = shadows.cascades[index];
    const float4x4 toClip = MEOW2_ROWS(cascade, viewProjection);
    const float4 clip = mul(float4(position + normal * cascade.texelSize * 1.5, 1.0), toClip);
    const float2 uv = float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0))
    {
        return 1.0; // outside the cascade's box: nothing known, lit
    }
    const Texture2D<float> map = ResourceDescriptorHeap[NonUniformResourceIndex(cascade.depthTexture)];
    const SamplerState nearest = SamplerDescriptorHeap[shadows.samplerIndex];
    const float size = float(shadows.resolution);
    const float depthPerMetre = length(float3(toClip[0].z, toClip[1].z, toClip[2].z));
    const float3 across = normalize(float3(toClip[0].x, toClip[1].x, toClip[2].x)); // the map's own axes
    const float3 up = normalize(float3(toClip[0].y, toClip[1].y, toClip[2].y));
    const float texelsPerMetre = 1.0 / cascade.texelSize;
    // A sample's depth: the surface rises or falls towards the sun from the middle by this much per metre across and up.
    const float facing = max(dot(normal, toSun), 0.05);
    const float2 slope = clamp(-float2(dot(across, normal), dot(up, normal)) / facing, -2.0, 2.0) * depthPerMetre;
    const float depth = clip.z + shadows.depthBias;
    const float rotation = shadowRotation(pixel);

    // No blocker is farther than the cascade's box is deep; past 24 texels there would be too few samples.
    const float search = clamp(shadows.sunTangent / depthPerMetre, cascade.texelSize, cascade.texelSize * 24.0);
    float sum = 0.0;
    float blockers = 0.0;
    for (uint i = 0; i < c_blockerSamples; ++i)
    {
        const float2 at = discSample(i, c_blockerSamples, rotation) * search;
        const float2 texel = uv * size + float2(at.x, -at.y) * texelsPerMetre;
        const float stored = map.Load(int3(clamp(floor(texel), 0.0, size - 1.0), 0));
        const float above = stored - (depth + dot(at, slope));
        if (above > depthPerMetre * cascade.texelSize * 0.5)
        {
            sum += above;
            blockers += 1.0;
        }
    }
    float radius = cascade.texelSize;
    if (blockers > 0.0)
    {
        radius = clamp(sum / blockers / depthPerMetre * shadows.sunTangent, cascade.texelSize, search);
    }
    const uint count =
        uint(clamp(radius * texelsPerMetre * 8.0, float(c_fewestSamples), float(c_mostSamples)));
    float lit = 0.0;
    for (uint i = 0; i < count; ++i)
    {
        const float2 at = discSample(i, count, rotation) * radius;
        lit += litBetweenTexels(map, nearest, uv * size + float2(at.x, -at.y) * texelsPerMetre, depth + dot(at, slope),
                                0.0, size - 1.0, 1.0 / size);
    }
    return lit / float(count);
}

#endif
