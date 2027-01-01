/// What the game UI on the screen (Ui.hlsl) and in the world (WorldUi.hlsl) draw alike.

#ifndef MEOW2_UI_SHAPES_HLSLI
#define MEOW2_UI_SHAPES_HLSLI

/// The atlas's value on a glyph's outline (Meow2/Assets/Font/Font.h: 128 of 255).
static const float c_glyphEdge = 128.0 / 255.0;

/// How much of a pixel a ring, a part of one or a pie covers.
/// offset: from the centre, y down. arc: inner and outer radius, start (radians clockwise from the top), sweep
/// (radians). pixelSize: one screen pixel in the same units.
float arcCoverage(float2 offset, float4 arc, float pixelSize)
{
    const float c_turn = 6.28318530718;
    const float radius = length(offset);
    float inside = arc.y - radius; // how far inside the edge; negative outside
    if (arc.x > 0.0)
    {
        inside = min(inside, radius - arc.x);
    }
    if (arc.w < c_turn - 0.0005)
    {
        // From the middle of the sweep, the nearer way round, both ends are the same edge.
        const float angle = atan2(offset.x, -offset.y) - (arc.z + arc.w * 0.5);
        const float away = abs(angle - c_turn * round(angle / c_turn));
        inside = min(inside, (arc.w * 0.5 - away) * radius);
    }
    return saturate(inside / pixelSize + 0.5);
}

#endif
