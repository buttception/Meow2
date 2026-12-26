// Reading the light probes (GpuSceneProbes.cpp, Probes.hlsl): the light that reaches a surface after bouncing, and from
// the sky as far as it can be seen from there. After Majercik et al. 2019, "Dynamic Diffuse Global Illumination with
// Ray-Traced Irradiance Fields".
//
// Probes stand on grids around the camera, each twice as coarse as the one before (a cascade). Every probe stores, per
// direction, the light arriving and the distance to what's there. A surface blends the eight probes around it, and the
// distances say which of them have a wall in between.
#ifndef MEOW2_PROBES_HLSLI
#define MEOW2_PROBES_HLSLI

#include "Common.hlsli"
#include "Atmosphere.hlsli" // octahedralUv

/// Probes along each axis.
static const int3 c_probeCounts = int3(MEOW2_PROBES_X, MEOW2_PROBES_Y, MEOW2_PROBES_Z);

/// Where a grid cell's probe is kept: cells wrap around, so a probe stays where it is while the grid moves.
uint3 probeSlot(int3 cell)
{
    // Moved up to be positive first (cells stay within ±4e8, see lowestCell()): what's left of dividing a negative
    // number isn't defined in SPIR-V for Vulkan.
    return uint3(cell + c_probeCounts * (1 << 25)) % uint3(c_probeCounts);
}

/// A probe's place in the state buffer.
uint probeIndex(uint cascade, uint3 slot)
{
    return (cascade * MEOW2_PROBES_Y + slot.y) * (MEOW2_PROBES_X * MEOW2_PROBES_Z) + slot.z * MEOW2_PROBES_X + slot.x;
}

/// A probe's tile in the light and distance textures.
uint2 probeTile(uint cascade, uint3 slot)
{
    return uint2(slot.z * MEOW2_PROBES_X + slot.x, cascade * MEOW2_PROBES_Y + slot.y);
}

/// The lowest cell of a cascade's grid.
int3 probeOrigin(ProbeCascade cascade)
{
    return int3(asint(cascade.cellX), asint(cascade.cellY), asint(cascade.cellZ));
}

/// Whether a probe's record is about this cell.
bool probeIsFor(ProbeState state, int3 cell)
{
    return all(int3(asint(state.cellX), asint(state.cellY), asint(state.cellZ)) == cell);
}

/// Where in a probe texture a direction is: `size` texels of a tile are the sphere, with a border of one around them, so
/// linear filtering stays inside the tile.
float2 probeUv(uint2 tile, float3 direction, float size)
{
    const float2 texel = float2(tile) * (size + 2.0) + 1.0 + octahedralUv(direction) * size;
    return texel / (float2(MEOW2_PROBES_X * MEOW2_PROBES_Z, MEOW2_PROBES_Y * MEOW2_PROBE_CASCADES) * (size + 2.0));
}

/// How surely a point is on the far side of the wall nearest to a probe, 0..1. A probe that stands just outside a
/// thin floor sees along it, where a texel of the distance texture takes in both the floor and what's far behind its
/// edge: too coarse to say which side of the floor a point is on. The floor's plane says it exactly.
float beyondPlane(ProbeState state, float3 away, float spacing)
{
    const float sure = length(state.plane.xyz); // see csUpdate
    if (sure < 0.2 || state.plane.w > 1.5 * spacing)
    {
        return 0.0;
    }
    const float past = dot(away, state.plane.xyz / sure) - state.plane.w;
    return smoothstep(0.2, 0.4, sure) * smoothstep(0.01 * spacing, 0.05 * spacing, past);
}

/// What the probes say about a surface.
struct ProbeLight
{
    float3 diffuse;   ///< The light falling on it, over pi: multiplied by the surface's colour, what it passes on.
    float3 reflected; ///< The same for a surface facing where the viewer's ray is reflected to.
    float amount;     ///< How much the probes know here, 0..1: outside the grids the sky's light takes over.
};

/// One cascade's light on a surface. `amount` is 0 where none of its probes can be used.
ProbeLight lightAround(ProbeConstants probes, uint index, float3 position, float3 from, float3 normal, float3 reflected,
                       out float known)
{
    known = 0.0;
    ProbeLight light = (ProbeLight)0;
    const ProbeCascade cascade = probes.cascades[index];
    const float spacing = cascade.spacing;
    const int3 origin = probeOrigin(cascade);
    const float3 place = from / spacing;
    const int3 base = int3(floor(place));
    if (any(base < origin) || any(base + 1 >= origin + c_probeCounts))
    {
        return light;
    }
    const float3 part = place - float3(base);
    const Texture2D<float4> lightMap = ResourceDescriptorHeap[probes.light];
    const Texture2D<float2> distanceMap = ResourceDescriptorHeap[probes.distance];
    const SamplerState linearSampler = heapSampler(probes.linearSampler);

    float total = 0.0;    // the weights of what's blended
    float possible = 0.0; // the same if no wall were in the way
    for (uint corner = 0; corner < 8; ++corner)
    {
        const int3 side = int3(corner & 1, (corner >> 1) & 1, corner >> 2);
        const int3 cell = base + side;
        const uint3 slot = probeSlot(cell);
        const ProbeState state = loadElement<ProbeState>(probes.states, probeIndex(index, slot));
        if ((state.flags & MEOW2_PROBE_USABLE) == 0 || !probeIsFor(state, cell))
        {
            continue; // inside something solid, or new to the grid and not traced yet
        }
        const float3 probe = float3(cell) * spacing + state.offset.xyz;
        const float3 near = lerp(1.0 - part, part, float3(side));
        // A probe behind the surface's plane has the surface itself in between, always: without this, thin walls leak.
        // Probes far to the side count less; smoothly both, or lines would show.
        const float height = dot(probe - position, normal);
        const float front = smoothstep(0.0, 0.1 * spacing, height);
        if (front <= 0.0)
        {
            continue;
        }
        const float facing = (height / max(length(probe - position), 1e-4) + 1.0) * 0.5;
        const float weight = (near.x * near.y * near.z + 1e-4) * front * (facing * facing + 0.05);
        possible += weight;

        // Chebyshev's inequality, as in variance shadow maps: how likely the probe sees this far in this direction,
        // from the mean distance and its spread.
        const uint2 tile = probeTile(index, slot);
        const float3 away = from - probe;
        const float reach = length(away);
        const float2 seen =
            distanceMap.SampleLevel(linearSampler, probeUv(tile, away / max(reach, 1e-4), MEOW2_PROBE_DISTANCE_SIZE), 0.0);
        float visible = 1.0;
        if (reach > seen.x)
        {
            const float variance = abs(seen.y - seen.x * seen.x);
            const float past = reach - seen.x;
            visible = variance / (variance + past * past);
            // Small chances count as none: near a corner the probes beyond the wall can be nearly the only ones, and
            // blending would scale any chance up to full strength.
            visible = saturate((visible * visible * visible - 0.1) / 0.9);
        }
        // Only where the distances can't tell, though: beside a wall's edge a texel takes in both the edge and what's far
        // behind it, and its spread is large. Where they agree they are right, and the plane would be wrong: seen from
        // above a step, the plane through its edge hides the step's side and the floor before it, which are in full view.
        const float spread = sqrt(abs(seen.y - seen.x * seen.x)) / max(seen.x, 1e-4);
        visible *= 1.0 - beyondPlane(state, away, spacing) * smoothstep(0.15, 0.3, spread);
        const float share = weight * visible;
        if (share <= 0.0)
        {
            continue;
        }
        total += share;
        // Square roots are blended, as the eye would: of a probe out in the sun, a hundred times brighter than a room, one
        // percent would otherwise be as bright as all the rest.
        light.diffuse +=
            share * sqrt(lightMap.SampleLevel(linearSampler, probeUv(tile, normal, MEOW2_PROBE_LIGHT_SIZE), 0.0).rgb);
        light.reflected +=
            share * sqrt(lightMap.SampleLevel(linearSampler, probeUv(tile, reflected, MEOW2_PROBE_LIGHT_SIZE), 0.0).rgb);
    }
    // Hardly any probe in front of the surface: the next grid knows better. After the last one nothing does, and the sky's
    // light would be wrong indoors.
    light.amount = index + 1 < MEOW2_PROBE_CASCADES ? smoothstep(0.0, 0.02, possible) : 1.0;
    if (possible > 0.0)
    {
        // Where walls hide nearly every probe, what's left is a guess from the other side of one.
        known = smoothstep(0.0, 0.01, total / possible);
        light.diffuse /= max(total, 1e-9);
        light.reflected /= max(total, 1e-9);
        light.diffuse *= light.diffuse;
        light.reflected *= light.reflected;
    }
    return light;
}

/// What the probes of one grid say about the light at a surface; `amount` is how much they cover it.
ProbeLight cascadeLight(ProbeConstants probes, uint index, float3 position, float3 normal, float3 view, float3 reflected)
{
    const float spacing = probes.cascades[index].spacing;
    // Looked up a little off the surface, or the surface would count as a wall in front of itself.
    const float3 from = position + (normal * 0.2 + view * 0.8) * min(spacing * 0.225, 0.3);
    float known = 0.0;
    ProbeLight light = lightAround(probes, index, position, from, normal, reflected, known);
    if (known < 1.0)
    {
        // Walls hide the probes around: beside a crack between two blocks, or where a low block's edge is in the way. The
        // probes farther out are still on this side of every wall, and may see the place. The next grid's needn't be:
        // they are far apart, and would let light through walls. If they see nothing either, dark is the best guess.
        float seen = 0.0;
        const float3 farther = from + normal * 0.6 * spacing;
        const ProbeLight beyond = lightAround(probes, index, position, farther, normal, reflected, seen);
        light.diffuse = lerp(beyond.diffuse * seen, light.diffuse, known);
        light.reflected = lerp(beyond.reflected * seen, light.reflected, known);
    }
    return light;
}

/// The light on a surface from the finest grid around it, blended into the next one towards its edge. `diffuse` and
/// `reflected` are already multiplied by `amount`.
ProbeLight probeLight(ProbeConstants probes, float3 position, float3 normal, float3 view, float3 reflected)
{
    ProbeLight light = (ProbeLight)0;
    for (uint i = 0; i < MEOW2_PROBE_CASCADES && light.amount < 0.999; ++i)
    {
        const float3 place = position / probes.cascades[i].spacing - float3(probeOrigin(probes.cascades[i]));
        const float3 toEdge = min(place, float3(c_probeCounts - 1) - place);
        const float inside = saturate((min(toEdge.x, min(toEdge.y, toEdge.z)) - 0.5) / 2.0);
        if (inside <= 0.0)
        {
            continue;
        }
        const ProbeLight found = cascadeLight(probes, i, position, normal, view, reflected);
        const float share = found.amount * inside * (1.0 - light.amount);
        light.diffuse += found.diffuse * share;
        light.reflected += found.reflected * share;
        light.amount += share;
    }
    return light;
}

#endif
