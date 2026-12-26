// Fog as anything sees it: how much of the light from a point is left at the camera, and what the fog adds on the way.
//
// Near the camera that comes from a grid of cells along the view (froxels) that Fog.hlsl filled with the light of the
// sun, the sky and the lamps, shadows included, and summed up from the camera outwards. Beyond the grid, or without one,
// a formula takes over: fog lit evenly by the sun and the sky, whose thickness along a line can be worked out exactly.
#ifndef MEOW2_FOG_HLSLI
#define MEOW2_FOG_HLSLI

#include "Lighting.hlsli"

/// What fog does to the light from a point.
struct FogSeen
{
    float3 light;  ///< What it adds, before exposure.
    float through; ///< The share of the light behind it that comes through.
};

/// How evenly spread the grid's slices are: 1 evenly, more puts more of them near the camera.
static const float c_fogSliceBase = 32.0;

/// The view depth a share of the way through the grid's slices.
float fogSliceDepth(float gridFar, float share)
{
    return gridFar * (pow(c_fogSliceBase, share) - 1.0) / (c_fogSliceBase - 1.0);
}

/// The other way round.
float fogSliceShare(float gridFar, float depth)
{
    return log2(1.0 + max(depth, 0.0) / gridFar * (c_fogSliceBase - 1.0)) / log2(c_fogSliceBase);
}

/// The point at a place on the screen (clip space, -1 to 1) and a view depth, relative to the camera.
float3 fogPoint(FogConstants fog, float2 ndc, float depth)
{
    return fog.origin.xyz + fog.originX.xyz * ndc.x + fog.originY.xyz * ndc.y +
           (fog.direction.xyz + fog.directionX.xyz * ndc.x + fog.directionY.xyz * ndc.y) * depth;
}

/// Reads the grid between slices; `slice` counts in slices, 0 at the middle of what the first one holds.
float4 fogGrid(FogConstants fog, uint index, float2 uv, float slice)
{
    const Texture2D<float4> atlas = ResourceDescriptorHeap[index];
    const SamplerState smooth = heapSampler(fog.linearSampler);
    const float2 size = float2(fog.gridWidth, fog.gridHeight);
    const float2 inTile = clamp(uv * size, 0.5, size - 0.5); // never into the neighbouring slice's square
    const float2 atlasSize = size * float(MEOW2_FOG_TILES);
    const float first = clamp(floor(slice), 0.0, float(MEOW2_FOG_SLICES - 1));
    const float second = min(first + 1.0, float(MEOW2_FOG_SLICES - 1));
    const float2 tileA = float2(uint(first) % MEOW2_FOG_TILES, uint(first) / MEOW2_FOG_TILES) * size;
    const float2 tileB = float2(uint(second) % MEOW2_FOG_TILES, uint(second) / MEOW2_FOG_TILES) * size;
    return lerp(atlas.SampleLevel(smooth, (tileA + inTile) / atlasSize, 0.0),
                atlas.SampleLevel(smooth, (tileB + inTile) / atlasSize, 0.0), saturate(slice - first));
}

/// How much of a light that shines from one direction fog sends on towards the camera: more when looking into it
/// (Henyey and Greenstein 1941). `cosine`: between the way one looks and the way to the light. It adds up to 1 over
/// all directions.
float fogPhase(float anisotropy, float cosine)
{
    const float g2 = anisotropy * anisotropy;
    return (1.0 - g2) / (4.0 * c_pi * pow(max(1.0 + g2 - 2.0 * anisotropy * cosine, 1e-4), 1.5));
}

/// The sky's light from all around, averaged: what lights fog in the open.
float3 fogSkylight(FrameConstants frame)
{
    if (frame.environmentMap == 0)
    {
        return (frame.skyColor.rgb + frame.groundColor.rgb) * 0.5;
    }
    // The spherical harmonics' first term is the average.
    return max(heapBuffer(frame.irradianceBuffer).Load<float4>(0).rgb, 0.0) * 0.282095 / c_pi;
}

/// How thick the fog is at a height, per metre.
float fogDensityAt(FogConstants fog, float height)
{
    return fog.color.w * exp(-fog.shape.y * max(height - fog.shape.x, 0.0));
}

/// The density summed over height, from the fog's own height up or down.
float fogDensitySum(FogConstants fog, float height)
{
    const float above = height - fog.shape.x;
    return fog.color.w * (above > 0.0 && fog.shape.y > 1e-5 ? (1.0 - exp(-fog.shape.y * above)) / fog.shape.y : above);
}

/// How much fog lies between two heights along a line of some length (its optical depth).
float fogBetween(FogConstants fog, float from, float to, float length)
{
    const float rise = to - from;
    // A nearly level line: the sum's difference would be lost in rounding.
    const float mean = abs(rise) < 0.05 ? fogDensityAt(fog, (from + to) * 0.5)
                                        : (fogDensitySum(fog, to) - fogDensitySum(fog, from)) / rise;
    return max(mean, 0.0) * length;
}

/// The fog between the camera and a point: `ndc` where it's on the screen, `depth` its view depth.
FogSeen fogTowards(FogConstants fog, FrameConstants frame, float2 ndc, float depth)
{
    FogSeen seen;
    seen.light = 0.0;
    seen.through = 1.0;
    const float gridFar = fog.origin.w;
    if (gridFar > 0.0)
    {
        // Each slice holds the sum up to its far side, so the first one's near half starts from nothing.
        const float slice = fogSliceShare(gridFar, depth) * float(MEOW2_FOG_SLICES) - 1.0;
        float4 held = fogGrid(fog, fog.integrated, float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5), slice);
        held = lerp(float4(0.0, 0.0, 0.0, 1.0), held, saturate(slice + 1.0));
        seen.light = held.rgb;
        seen.through = held.a;
    }
    if (depth > gridFar)
    {
        const float3 from = fogPoint(fog, ndc, gridFar);
        const float3 to = fogPoint(fog, ndc, depth);
        const float distance = length(to - from);
        const float3 along = (to - from) / max(distance, 1e-4);
        const float left =
            exp(-fogBetween(fog, from.y + frame.cameraPosition.y, to.y + frame.cameraPosition.y, distance));
        const float3 light =
            fog.color.rgb * (sunlight(frame) * fogPhase(fog.glow.w, dot(along, frame.sunDirection.xyz)) +
                             fogSkylight(frame)) +
            fog.glow.rgb;
        seen.light += light * (1.0 - left) * seen.through;
        seen.through *= left;
    }
    return seen;
}

/// The heap index of the view's FogConstants; 0 without fog.
uint fogIndex(FrameConstants frame)
{
    return uint(frame.cameraPosition.w);
}

/// The fog in front of a surface that's drawn after the fog pass; frame.cameraPosition.w says whether there's any.
FogSeen fogInFrontOf(FrameConstants frame, float3 position)
{
    const FogConstants fog = loadElement<FogConstants>(fogIndex(frame), 0);
    const float4 clip =
        mul(float4(position - frame.cameraPosition.xyz, 1.0), MEOW2_ROWS(frame, viewProjectionRelative));
    const float depth = mul(float4(position, 1.0), MEOW2_ROWS(frame, view)).z;
    return fogTowards(fog, frame, clip.xy / max(clip.w, 1e-6), depth);
}

#endif
