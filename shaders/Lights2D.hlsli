// 2D lighting: the light on a point of the world's XY plane from a 2D scene's lights, with soft shadows.
//
// The lighting buffer is written by SpritePass.cpp from a LightGrid2D (Meow2/Graphics/Renderer/Lights2D.h): a header, the
// lights, a grid over the area in view with a bit per light in every cell it reaches, and the shadow maps.
#ifndef MEOW2_LIGHTS_2D_HLSLI
#define MEOW2_LIGHTS_2D_HLSLI

#include "Common.hlsli"

/// The start of the lighting buffer (LightingHeader in SpritePass.cpp). 48 bytes.
struct LightingHeader2D
{
    float4 ambient;     ///< rgb: the light everywhere.
    float2 origin;      ///< The grid's corner with the smallest X and Y.
    float cellsPerUnit; ///< Cells per world unit.
    uint wide;          ///< Cells across.
    uint high;          ///< Cells up.
    uint words;         ///< 32-bit words per cell.
    uint cellsOffset;   ///< Where the cells start, bytes.
    uint shadowsOffset; ///< Where the shadow maps start, bytes.
};

/// One light (Light2DGpu in Lights2D.h). 64 bytes.
struct Light2D
{
    float4 position; ///< xyz: where it is; w: 1 / range (0: global).
    float4 color;    ///< rgb: linear colour × intensity; w: the lamp's radius.
    float4 cone;     ///< xy: where a spot points; z: cosine of its outer angle (-2: not a spot); w: 1 / (inner cosine - z).
    int firstLayer;  ///< The lowest sorting layer it lights.
    int lastLayer;   ///< The highest sorting layer it lights.
    int shadowMap;   ///< Its shadow map; -1: none.
    uint padding;
};

static const uint c_shadowDirections = 1024; ///< c_shadowDirections2D.
static const uint c_shadowMapBytes = 8192;   ///< c_shadowMapSize2D floats.
static const uint c_shadowTaps = 16;         ///< Looks into the map per step of the soft shadow.
/// The widest a shadow's soft edge is searched for, in turns of the circle, to each side (16 degrees).
static const float c_widestSearch = 0.045;

/// 1 / the distance to the nearest blocker in a direction (in turns, any whole number added), interpolated between the
/// map's directions; `level` halves their number that many times, keeping the nearest.
float blocker2D(ByteAddressBuffer buffer, uint map, float turn, uint level)
{
    const uint count = c_shadowDirections >> level;
    const uint start = map + (2 * c_shadowDirections - 2 * count) * 4;
    const float at = frac(turn) * count - 0.5;
    const float whole = floor(at);
    const uint first = uint(int(whole) + int(count)) % count;
    const uint second = (first + 1) % count;
    return lerp(buffer.Load<float>(start + first * 4), buffer.Load<float>(start + second * 4), at - whole);
}

/// How much of a lamp a point sees, 0 to 1 (percentage-closer soft shadows in one dimension): first how far away what
/// blocks it is, which gives the width of the soft edge there, then how much of that width is blocked.
/// @param map      Where the light's shadow map starts in the buffer, bytes.
/// @param away     From the light to the point.
/// @param distance Its length, > 0.
/// @param radius   The lamp's radius.
float shadow2D(ByteAddressBuffer buffer, uint map, float2 away, float distance, float radius)
{
    const float turn = atan2(away.y, away.x) * 0.15915494;
    const float inverse = 1.0 / distance;
    // The nearest blocker anywhere near that direction, from the map's version with 32 directions (11 degrees each):
    // none nearer than the point, and it's fully lit.
    const uint coarseStart = map + (2 * c_shadowDirections - 2 * 32) * 4;
    const uint coarse = uint(frac(turn) * 32.0) % 32;
    const float nearest =
        max(buffer.Load<float>(coarseStart + coarse * 4),
            max(buffer.Load<float>(coarseStart + ((coarse + 31) % 32) * 4),
                buffer.Load<float>(coarseStart + ((coarse + 1) % 32) * 4)));
    if (nearest <= inverse)
    {
        return 1.0;
    }
    // Seen from the light, a blocker at distance b makes an edge radius × (1 / b - 1 / distance) wide to each side.
    const float toTurns = 0.15915494;
    const float sharpest = 1.0 / float(c_shadowDirections);
    const float search = clamp(radius * (nearest - inverse) * toTurns, sharpest, c_widestSearch);
    const uint searchLevel = uint(max(log2(2.0 * search * c_shadowDirections / c_shadowTaps), 0.0));
    float blockers = 0.0;
    float count = 0.0;
    for (uint i = 0; i < c_shadowTaps; ++i)
    {
        const float offset = (float(i) + 0.5) / float(c_shadowTaps) * 2.0 - 1.0;
        const float found = blocker2D(buffer, map, turn + offset * search, searchLevel);
        if (found > inverse)
        {
            blockers += found;
            count += 1.0;
        }
    }
    if (count == 0.0)
    {
        return 1.0;
    }
    const float width = clamp(radius * (blockers / count - inverse) * toTurns, sharpest, c_widestSearch);
    const uint level = uint(max(log2(2.0 * width * c_shadowDirections / c_shadowTaps), 0.0));
    float lit = 0.0;
    for (uint j = 0; j < c_shadowTaps; ++j)
    {
        const float offset = (float(j) + 0.5) / float(c_shadowTaps) * 2.0 - 1.0;
        const float found = blocker2D(buffer, map, turn + offset * width, level);
        // Dark from 2 % behind the blocker, so its far edge isn't jagged.
        lit += 1.0 - saturate((found * distance - 1.0) * 50.0);
    }
    return lit / float(c_shadowTaps);
}

/// The light on a sprite's point, to multiply its colour with.
/// @param lighting  Heap index of the lighting buffer.
/// @param world     The point.
/// @param layer     The sprite's sorting layer.
/// @param normal    The way it faces, a unit vector, with a normal map.
/// @param hasNormal Whether it has one.
float3 lightSprite2D(uint lighting, float3 world, int layer, float3 normal, bool hasNormal)
{
    const ByteAddressBuffer buffer = heapBuffer(lighting);
    const LightingHeader2D header = buffer.Load<LightingHeader2D>(0);
    float3 total = header.ambient.rgb;
    const int2 cell = clamp(int2(floor((world.xy - header.origin) * header.cellsPerUnit)), int2(0, 0),
                            int2(header.wide, header.high) - 1);
    const uint cellStart = header.cellsOffset + (cell.y * header.wide + cell.x) * header.words * 4;
    for (uint word = 0; word < header.words; ++word)
    {
        uint mask = buffer.Load(cellStart + word * 4);
        while (mask != 0)
        {
            const uint bit = firstbitlow(mask);
            mask &= mask - 1;
            const Light2D light = buffer.Load<Light2D>(48 + (word * 32 + bit) * 64);
            if (layer < light.firstLayer || layer > light.lastLayer)
            {
                continue;
            }
            if (light.position.w == 0.0)
            {
                total += light.color.rgb; // global
                continue;
            }
            const float2 away = world.xy - light.position.xy;
            const float distance = max(length(away), 1e-4);
            const float part = distance * light.position.w; // of its range
            if (part >= 1.0)
            {
                continue;
            }
            const float fade = 1.0 - part * part;
            float brightness = fade * fade;
            if (light.cone.z > -1.5)
            {
                const float cone = saturate((dot(away / distance, light.cone.xy) - light.cone.z) * light.cone.w);
                brightness *= cone * cone * (3.0 - 2.0 * cone);
            }
            if (hasNormal)
            {
                // The lamp hangs in front of the picture: as far as it's placed, at least a quarter of its range.
                const float height = max(world.z - light.position.z, 0.25 / light.position.w);
                const float3 toLight = normalize(float3(-away, -height));
                // Relative to a flat surface, so a flat normal map changes nothing; up to twice as bright facing it.
                brightness *= min(saturate(dot(normal, toLight)) / -toLight.z, 2.0);
            }
            if (brightness <= 0.0)
            {
                continue;
            }
            if (light.shadowMap >= 0)
            {
                brightness *= shadow2D(buffer, header.shadowsOffset + light.shadowMap * c_shadowMapBytes, away, distance,
                                       light.color.w);
            }
            total += light.color.rgb * brightness;
        }
    }
    return total;
}

/// How many lights reach a sprite's point on its layer (not global ones, which are everywhere): the debug view. Shadows
/// count, since they're worked out too.
uint lightCount2D(uint lighting, float3 world, int layer)
{
    const ByteAddressBuffer buffer = heapBuffer(lighting);
    const LightingHeader2D header = buffer.Load<LightingHeader2D>(0);
    const int2 cell = clamp(int2(floor((world.xy - header.origin) * header.cellsPerUnit)), int2(0, 0),
                            int2(header.wide, header.high) - 1);
    const uint cellStart = header.cellsOffset + (cell.y * header.wide + cell.x) * header.words * 4;
    uint count = 0;
    for (uint word = 0; word < header.words; ++word)
    {
        uint mask = buffer.Load(cellStart + word * 4);
        while (mask != 0)
        {
            const uint bit = firstbitlow(mask);
            mask &= mask - 1;
            const Light2D light = buffer.Load<Light2D>(48 + (word * 32 + bit) * 64);
            const bool reaches = light.position.w > 0.0 && length(world.xy - light.position.xy) * light.position.w < 1.0;
            count += reaches && layer >= light.firstLayer && layer <= light.lastLayer ? 1 : 0;
        }
    }
    return count;
}

typedef uint Meow2CheckLightingHeader2D[sizeof(LightingHeader2D) == 48 ? 1 : -1];
typedef uint Meow2CheckLight2D[sizeof(Light2D) == 64 ? 1 : -1];

#endif
