// Colours of the debug views, shared by the scene's (GpuDriven.hlsl) and the sprites' (Sprites.hlsl), so they read the
// same in both.
#ifndef MEOW2_DEBUG_COLORS_HLSLI
#define MEOW2_DEBUG_COLORS_HLSLI

/// The wireframe's edges: the theme's bright accent.
static const float3 c_wireColor = float3(1.0, 0.353, 0.4);
/// Where a view has nothing to show (no texture, no lights).
static const float3 c_noneColor = float3(0.25, 0.25, 0.25);

/// A colour from a number, so neighbouring numbers differ (triangles, instances, materials).
float3 hashColor(uint value)
{
    const uint hash = (value + 1u) * 2654435761u;
    return float3(hash & 255, (hash >> 8) & 255, (hash >> 16) & 255) / 255.0;
}

/// A mip level: 0 red, 1 yellow, 2 green, 3 cyan, 4 blue, 5+ magenta.
float3 mipColor(float level)
{
    const float3 colors[6] = {float3(1, 0, 0), float3(1, 1, 0), float3(0, 1, 0), float3(0, 1, 1), float3(0, 0, 1),
                              float3(1, 0, 1)};
    const uint below = min(uint(max(level, 0.0)), 4u);
    return lerp(colors[below], colors[below + 1], saturate(level - float(below)));
}

/// How many lights: grey for none, then blue (1) through green (8) and yellow (16) to red (24 or more).
float3 lightCountColor(uint count)
{
    const float3 steps[4] = {float3(0.1, 0.3, 1.0), float3(0.1, 0.8, 0.3), float3(1.0, 0.9, 0.2), float3(1.0, 0.15, 0.1)};
    const float heat = saturate((float(count) - 1.0) / 23.0) * 3.0;
    const uint step = min(uint(heat), 2u);
    return count == 0 ? float3(0.15, 0.15, 0.15) : lerp(steps[step], steps[step + 1], heat - float(step));
}

#endif
