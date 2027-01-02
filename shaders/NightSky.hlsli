// The night sky, made from numbers: stars, the Milky Way, painted nebulas and the moon (SkyAtmosphere, Sky.hlsl).
//
// Stars are drawn per pixel, so they stay sharp at any resolution. The rest is smooth and costs far more to work out,
// so csNightMap paints it into a map of the whole sphere once, and each pixel looks it up.
#ifndef MEOW2_NIGHTSKY_HLSLI
#define MEOW2_NIGHTSKY_HLSLI

#include "Atmosphere.hlsli" // c_pi, octahedral directions; needs Common.hlsli first

static const uint c_nightMapSize = 1024; // SkyAtmosphere.cpp

/// Three random numbers in 0..1 for a cell (pcg3d, Jarzynski and Olano 2020): the same on every GPU.
float3 nightRandom(uint3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return float3(v >> 8u) * (1.0 / 16777216.0);
}

/// Three random numbers in 0..1 for the whole sky; 0 for seed 0.
/// @param purpose Another number, other random numbers.
float3 seedRandom(SkyConstants sky, uint purpose)
{
    const uint seed = uint(sky.night.w);
    return seed == 0u ? 0.0 : nightRandom(uint3(seed, purpose, 9176u));
}

/// Smooth noise in space, 0..1. In space rather than on a map of the sphere, so it has no seam and no poles.
float nightNoise(float3 p)
{
    const float3 cell = floor(p);
    const float3 f = p - cell;
    const float3 t = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    const uint3 c = asuint(int3(cell));
    float corners[8];
    [unroll] for (uint i = 0; i < 8; ++i)
    {
        corners[i] = nightRandom(c + uint3(i & 1u, (i >> 1u) & 1u, i >> 2u)).x;
    }
    const float4 x = lerp(float4(corners[0], corners[2], corners[4], corners[6]),
                          float4(corners[1], corners[3], corners[5], corners[7]), t.x);
    const float2 y = lerp(x.xz, x.yw, t.y);
    return lerp(y.x, y.y, t.z);
}

/// Noise at several sizes on top of each other, 0..1.
/// @param finest Detail finer than this (noise cells per unit) is left at its average: a coarse mip level that sampled
///               it would sparkle.
float nightClouds(float3 p, uint octaves, float finest)
{
    float sum = 0.0;
    float weight = 0.5;
    float total = 0.0;
    float frequency = 1.0;
    for (uint i = 0; i < octaves; ++i)
    {
        sum += weight * (frequency < finest ? nightNoise(p * frequency + float(i) * 17.3) : 0.5);
        total += weight;
        weight *= 0.5;
        frequency *= 2.03; // not quite 2, or the lattices would line up
    }
    return sum / total;
}

/// The Milky Way's luminance in a direction of the stars' space: a band around a great circle, brighter and warmer
/// towards the galaxy's centre, split by dark dust.
float3 milkyWay(SkyConstants sky, float3 direction, float texel)
{
    const float3 turned = seedRandom(sky, 1u) * 2.0 - 1.0;
    const float3 axis = normalize(sky.night.w > 0.0 ? turned + float3(0.0, 0.0, 1e-3) : float3(0.75, 0.2, -0.63));
    const float3 centre = normalize(cross(axis, abs(axis.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0)));
    const float finest = 0.5 / texel;
    const float wander = (nightClouds(direction * 2.5, 3, finest / 2.5) - 0.5) * 0.18;
    const float across = dot(direction, axis) + wander;
    const float along = saturate(dot(direction, centre) * 0.5 + 0.5);
    const float core = along * along * along;
    const float width = lerp(0.13, 0.24, core);
    const float band = exp(-across * across / (width * width));
    const float clouds = nightClouds(direction * 6.0 + 3.0, 5, finest / 6.0);
    const float dust = smoothstep(0.42, 0.68, nightClouds(direction * 4.5 + 11.0, 5, finest / 4.5)) *
                       exp(-across * across / (0.35 * width * width));
    const float3 color = lerp(float3(0.62, 0.74, 1.0), float3(1.0, 0.82, 0.62), core);
    const float light = band * lerp(0.35, 1.0, core) * (0.25 + 1.9 * clouds * clouds);
    return color * light * lerp(1.0, float3(0.3, 0.2, 0.14), dust) * 0.05;
}

/// The painted nebulas' luminance: noise bent by more noise, which gives it the folds and threads of gas.
float3 nebulas(SkyConstants sky, float3 direction, float texel)
{
    const float3 p = direction * 1.6 + 5.0 + seedRandom(sky, 2u) * 200.0; // another place in the same endless noise
    const float finest = 0.5 / texel / 1.6;
    const float3 bend = float3(nightClouds(p + 1.7, 3, finest), nightClouds(p + 9.2, 3, finest),
                               nightClouds(p + 23.4, 3, finest)) - 0.5;
    const float gas = nightClouds(p + bend * 2.6, 6, finest * 0.6);
    const float cloud = smoothstep(0.45, 0.78, gas);
    const float mixed = smoothstep(0.38, 0.62, nightClouds(p * 1.3 + bend * 1.5 + 40.0, 3, finest));
    const float third = smoothstep(0.52, 0.7, nightClouds(p * 1.1 + bend * 1.2 + 71.0, 3, finest));
    const float3 color = lerp(lerp(sky.nebulaColor.rgb, sky.nebulaColor2.rgb, mixed), sky.nebulaColor3.rgb, third);
    return color * cloud * (0.25 + 1.75 * cloud) * 0.35;
}

/// A world direction in the stars' space, which turns over the night.
float3 toStars(SkyConstants sky, float3 direction)
{
    return float3(dot(sky.starsX.xyz, direction), dot(sky.starsY.xyz, direction), dot(sky.starsZ.xyz, direction));
}

/// A direction's place on a cube around the viewer: which side, and the angles from its middle, -pi/4 to pi/4.
uint cubeSide(float3 direction, out float2 angles)
{
    const float3 size = abs(direction);
    uint side;
    float2 flat;
    if (size.x >= size.y && size.x >= size.z)
    {
        side = direction.x > 0.0 ? 0 : 1;
        flat = direction.yz / size.x;
    }
    else if (size.y >= size.z)
    {
        side = direction.y > 0.0 ? 2 : 3;
        flat = direction.xz / size.y;
    }
    else
    {
        side = direction.z > 0.0 ? 4 : 5;
        flat = direction.xy / size.z;
    }
    angles = atan(flat);
    return side;
}

/// The unit direction of a place on that cube. Angles past a side's edge give a direction on the next side.
float3 cubeDirection(uint side, float2 angles)
{
    const float2 flat = tan(angles);
    const float outward = (side & 1u) == 0u ? 1.0 : -1.0;
    return normalize(side < 2u   ? float3(outward, flat)
                     : side < 4u ? float3(flat.x, outward, flat.y)
                                 : float3(flat, outward));
}

/// How many stars there are around a direction, compared with the average: real skies have rich and empty regions.
float starRichness(SkyConstants sky, float3 direction)
{
    const float3 p = direction + seedRandom(sky, 3u) * 20.0;
    const float wide = sin(3.1 * p.x + 2.0 * sin(2.3 * p.y)) * sin(2.7 * p.y + 1.9 * sin(3.3 * p.z) + 1.0);
    const float narrow = sin(8.3 * p.y + 2.2 * sin(5.9 * p.z)) * sin(7.1 * p.z + 2.4 * sin(6.7 * p.x) + 2.0);
    return 1.0 + 0.55 * wide + 0.35 * narrow;
}

/// The stars of one cell of a layer, as seen in a direction.
/// @param key   The cell, for its random numbers.
/// @param cell  Its place on the side.
/// @param reach How far from a star its light is drawn, radians.
float3 cellStars(SkyConstants sky, float3 direction, float pixel, uint3 key, uint side, float2 cell, float cells,
                 float average, float radius, float2 brightness, float reach, float flicker)
{
    // Empty however rich its region is, as almost half the cells are: done before the costly part.
    const float draw = nightRandom(key).x;
    if (draw <= exp(-average * 2.25)) // the richest region's 1.9 times the largest cell's 1.18
    {
        return 0.0;
    }
    const float2 middle = tan(((cell + 0.5) / cells - 0.5) * (c_pi * 0.5));
    // Cells at a side's edges cover less of the sky than those in its middle; as many stars in each would show the cube.
    const float2 squares = middle * middle;
    const float area = (1.0 + squares.x) * (1.0 + squares.y) / pow(1.0 + squares.x + squares.y, 1.5) / 0.849;
    const float expected =
        average * area * starRichness(sky, cubeDirection(side, ((cell + 0.5) / cells - 0.5) * (c_pi * 0.5)));
    // How many: as if stars were thrown at the sky (a Poisson distribution), so there are empty cells, pairs and groups.
    float chance = exp(-expected);
    float below = chance;
    float3 light = 0.0;
    for (uint i = 1; i <= 6u && draw > below; ++i)
    {
        chance *= expected / float(i);
        below += chance;
        const float3 where = nightRandom(key + uint3(7919u * i, 0u, 0u));
        const float3 star = cubeDirection(side, ((cell + where.xy) / cells - 0.5) * (c_pi * 0.5));
        const float angle = length(direction - star); // exact enough this close, where a dot product has no digits left
        if (angle >= reach)
        {
            continue;
        }
        const float3 what = nightRandom(key + uint3(7919u * i, 104729u, 1299709u));
        // Never narrower than a pixel: a smaller one would blink on and off between pixels as the camera turns. Its
        // light is spread over the larger spot instead.
        const float spread = min(max(radius, 0.6 * pixel), reach * 0.4);
        const float edge = saturate(1.0 - (angle * angle) / (reach * reach));
        float shape = exp(-(angle * angle) / (2.0 * spread * spread)) * min(1.0, (radius * radius) / (spread * spread));
        shape += 0.012 * exp(-angle / (radius * 3.5)); // a trace of glow, for the bright ones
        // As in the real sky, every step down in brightness has several times as many stars.
        const float luminance = min(brightness.x * pow(max(where.z, 1e-4), -2.0 / 3.0), brightness.y);
        // Red giants to blue ones, unless the scene chose other colours; most are close to the middle one.
        const float3 color = what.x < 0.5 ? lerp(sky.starColor.rgb, sky.starColor2.rgb, saturate(what.x * 3.0))
                                          : lerp(sky.starColor2.rgb, sky.starColor3.rgb, saturate(what.x * 2.0 - 1.0));
        const float time = sky.stars.w;
        const float wave =
            sin(time * (3.0 + 5.0 * what.y) + what.z * 40.0) * sin(time * (1.7 + 3.0 * what.z) + what.y * 40.0);
        light += color * luminance * shape * edge * edge * (1.0 + flicker * wave);
    }
    return light;
}

/// One layer of stars. The sphere is a cube's six sides, each split into cells. A cell's stars may be anywhere in it, so
/// nothing shows where cells end; a pixel close to an edge looks at the cells on the other side too.
/// @param direction  Unit direction in the stars' space.
/// @param pixel      The pixel's angular size, radians.
/// @param cells      Cells along a side's edge.
/// @param average    Stars per cell.
/// @param radius     The stars' size, radians.
/// @param brightness Luminance of the faintest (x) and the brightest (y).
float3 starLayer(SkyConstants sky, float3 direction, float pixel, float cells, float average, float radius,
                 float2 brightness, float flicker)
{
    const float reach = 0.3 / cells; // a fifth of a cell
    // Pixels as large as cells would show squares: fade the layer out before.
    const float shown = saturate(2.0 - pixel / reach);
    if (shown <= 0.0)
    {
        return 0.0;
    }
    float2 angles;
    const uint side = cubeSide(direction, angles);
    uint3 seen[4];
    float3 light = 0.0;
    for (uint i = 0; i < 4u; ++i)
    {
        // The corners of a square that holds every star in reach. It's smaller than a cell, so no cell fits between
        // them. Angles on a side shrink by up to a half towards its edges, which the 1.5 makes up for.
        const float2 corner = angles + (float2(i & 1u, i >> 1u) * 2.0 - 1.0) * reach * 1.5;
        uint cornerSide = side;
        float2 cell = floor((corner * (2.0 / c_pi) + 0.5) * cells);
        if (any(cell < 0.0) || any(cell >= cells)) // on the next side
        {
            float2 there;
            cornerSide = cubeSide(cubeDirection(side, corner), there);
            cell = clamp(floor((there * (2.0 / c_pi) + 0.5) * cells), 0.0, cells - 1.0);
        }
        const uint3 key = uint3(uint2(cell), cornerSide * 4096u + uint(cells) + uint(sky.night.w) * 65536u);
        seen[i] = key;
        bool again = false;
        for (uint j = 0; j < i; ++j)
        {
            again = again || all(seen[j] == key);
        }
        if (!again)
        {
            light += cellStars(sky, direction, pixel, key, cornerSide, cell, cells, average, radius, brightness, reach,
                               flicker);
        }
    }
    return light * shown;
}

/// Every star in a world direction.
/// @param pixel The pixel's angular size, radians.
float3 starsIn(SkyConstants sky, float3 worldDirection, float pixel)
{
    const float3 direction = toStars(sky, worldDirection);
    const float average = 0.35 * sky.stars.y;
    // Air makes them flicker, and there's more of it towards the horizon.
    const float flicker = sky.stars.z * lerp(0.9, 0.35, saturate(worldDirection.y * 1.5));
    // Few bright ones, many faint ones: each layer goes on where the one before ends.
    float3 light = starLayer(sky, direction, pixel, 11.0, average, 9e-4, float2(0.8, 9.0), flicker);
    light += starLayer(sky, direction, pixel, 37.0, average, 6e-4, float2(0.22, 1.6), flicker);
    light += starLayer(sky, direction, pixel, 101.0, average, 4.5e-4, float2(0.06, 0.5), flicker);
    return light * sky.stars.x;
}

/// The light of the sky at night without single stars or the moon's face: what reflections and ambient light get too.
/// @param level Mip level of the night map.
float3 nightGlow(SkyConstants sky, float3 direction, float level)
{
    float3 glow = 0.0;
    if (sky.nightMap != 0)
    {
        Texture2D<float4> map = ResourceDescriptorHeap[sky.nightMap];
        glow = map.SampleLevel(heapSampler(sky.linearSampler), octahedralUv(toStars(sky, direction)), level).rgb *
               sky.night.x;
    }
    glow += float3(0.5, 0.65, 1.0) * (0.0015 * min(sky.stars.x, 4.0)); // the stars too faint to see one by one
    return glow;
}

/// The moon's glow in the air: blue all over, as the sun's by day, and brighter around the moon.
float3 moonlitAir(SkyConstants sky, float3 direction)
{
    const float cosAngle = dot(direction, sky.moonDirection.xyz);
    const float rayleigh = 0.75 * (1.0 + cosAngle * cosAngle);
    const float g = 0.85;
    const float mie = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * cosAngle, 1e-3), 1.5);
    const float thickness = lerp(1.8, 1.0, saturate(direction.y * 2.0));
    return sky.moonLight.rgb * thickness * (float3(0.018, 0.042, 0.1) * rayleigh + 0.0035 * mie);
}

/// The moon's face.
/// @return rgb: its luminance; a: how much of the pixel it covers, the dark part included, since it hides stars too.
float4 moonFace(SkyConstants sky, float3 direction, float pixel)
{
    const float3 moon = sky.moonDirection.xyz;
    const float radius = sky.moonDirection.w;
    if (!any(sky.moonDisc.rgb > 0.0) || dot(direction, moon) < cos(min(radius * 1.2 + 2.0 * pixel, 1.5)))
    {
        return 0.0;
    }
    const float3 right = normalize(cross(abs(moon.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(0.0, 0.0, 1.0), moon));
    const float3 up = cross(moon, right);
    const float2 across = float2(dot(direction, right), dot(direction, up)) / sin(radius);
    const float distance = length(across);
    const float cover = saturate((1.0 - distance) * radius / pixel + 0.5);
    // Where the pixel looks at on the ball: x right, y up, z away from us.
    const float3 normal = float3(across, -sqrt(saturate(1.0 - distance * distance)));
    const float phase = sky.moonDisc.w;
    const float facing = dot(normal, float3(sin(phase), 0.0, cos(phase))); // 0: the sun is behind it, a new moon
    const float lit = pow(saturate(facing), 0.45); // its dust throws light back, so the full moon looks flat
    const float finest = 0.5 * radius / max(pixel, 1e-6);
    const float seas = smoothstep(0.42, 0.62, nightClouds(normal * 1.7 + 4.0, 5, finest / 1.7));
    const float rough = nightClouds(normal * 7.0 + 20.0, 4, finest / 7.0);
    const float face = lerp(1.0, 0.42, seas) * (0.7 + 0.6 * rough);
    return float4(sky.moonDisc.rgb * face * (lit + 0.006), cover);
}

#endif
