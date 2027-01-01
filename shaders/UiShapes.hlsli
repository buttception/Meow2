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

/// How much of a pixel `size` wide around x lies between two edges.
float between(float x, float size, float low, float high)
{
    return saturate((min(high, x + size * 0.5) - max(low, x - size * 0.5)) / size);
}

/// One rectangle of the UI, in page units, y down.
struct Shape
{
    float4 box;          ///< x, y (top-left), width, height of the whole rectangle.
    float4 uv;           ///< Its top-left and bottom-right corners' texture coordinates.
    float4 color;        ///< Linear colour and opacity.
    float4 outlineColor; ///< Text: the outline's colour; arc: radii, start and sweep (arcCoverage()).
    uint image;          ///< Heap index of its texture.
    uint kind;           ///< 0 solid, 1 image, 2 text, 3 arc.
    float distanceScale; ///< Text: page units per unit of the sampled distance.
    float outlineWidth;  ///< Text: the outline's width.
    float dilate;        ///< Text: how far the edge moves out (bold).
    float slant;         ///< Text: shift right per unit above the baseline (italic).
    float baseline;      ///< Text: the baseline's y.
};

/// The colour of a glyph at a place on its atlas. pixel: a screen pixel's size in page units.
float4 glyph(Shape shape, float stored, float pixel)
{
    const float distance = (stored - c_glyphEdge) * shape.distanceScale + shape.dilate;
    const float fill = saturate(distance / pixel + 0.5);
    if (shape.outlineWidth <= 0.0)
    {
        return float4(shape.color.rgb, shape.color.a * fill);
    }
    const float edge = saturate((distance + shape.outlineWidth) / pixel + 0.5);
    const float4 color = lerp(shape.outlineColor, shape.color, fill);
    return float4(color.rgb, color.a * edge);
}

/// A shape's colour at a place of its page, for pictures in which a screen pixel isn't a page unit.
/// atX, atY: how far the place moves from one screen pixel to the next, across and down.
/// bounded: nothing outside the box; false when the triangles already end there.
float4 shapeColor(Shape shape, float2 at, float2 atX, float2 atY, SamplerState linearClamp, bool bounded)
{
    const float2 footprint = max(abs(atX) + abs(atY), 1e-6);
    const float pixel = 0.5 * (footprint.x + footprint.y);
    const float2 inBox = float2(at.x - (shape.baseline - at.y) * shape.slant, at.y) - shape.box.xy; // upright again
    const float2 perUnit = (shape.uv.zw - shape.uv.xy) / max(shape.box.zw, 1e-6);
    const float2 uv = shape.uv.xy + inBox * perUnit;
    float4 color = shape.color;
    if (shape.kind == 0)
    {
        color.a *= between(at.x, footprint.x, shape.box.x, shape.box.x + shape.box.z) *
                   between(at.y, footprint.y, shape.box.y, shape.box.y + shape.box.w);
        return color;
    }
    if (shape.kind == 3)
    {
        color.a *= arcCoverage(uv, shape.outlineColor, pixel);
        return color;
    }
    if (bounded && (any(inBox < 0.0) || any(inBox >= shape.box.zw)))
    {
        return 0.0;
    }
    const float2 uvX = float2(atX.x + atX.y * shape.slant, atX.y) * perUnit;
    const float2 uvY = float2(atY.x + atY.y * shape.slant, atY.y) * perUnit;
    const Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(shape.image)];
    if (shape.kind == 1)
    {
        return color * image.SampleGrad(linearClamp, uv, uvX, uvY);
    }
    // Far away a pixel covers more than a letter's stroke, and one sample would flicker between on and off: several
    // within the pixel are averaged, weighted by how much they cover.
    const uint side = pixel <= 1.0 ? 1 : (pixel <= 3.0 ? 2 : 4);
    float4 sum = 0.0;
    for (uint i = 0; i < side * side; ++i)
    {
        const float2 offset = (float2(i % side, i / side) + 0.5) / float(side) - 0.5;
        const float stored = image.SampleLevel(linearClamp, uv + uvX * offset.x + uvY * offset.y, 0).r;
        const float4 one = glyph(shape, stored, pixel / float(side));
        sum += float4(one.rgb * one.a, one.a);
    }
    return float4(sum.rgb / max(sum.a, 1e-6), sum.a / float(side * side));
}

/// A canvas's UiEffects at one moment (Meow2/GameUi/UiDraw.h UiQuadEffect, which says what the fields are).
struct UiEffect
{
    float2 page;
    float fringe;
    float split;
    float lens;
    float wave;
    float waveNumber;
    float wavePhase;
    float glitch;
    float glitchSeed;
    float glitchSlice;
    float padding;
};

/// A draw's effect and channel are one number: the effect's byte offset (0: none), a multiple of 16, and in the low two
/// bits 0 for all colours at once, or 1, 2, 3 for red, green, blue.
uint effectOffset(uint packed)
{
    return packed & ~3u;
}

/// −1 for red, 0 for green and for all at once, 1 for blue: which way a colour is moved.
float effectChannel(uint packed)
{
    const uint channel = packed & 3u;
    return channel == 0 ? 0.0 : float(channel) - 2.0;
}

/// The place of the page that shows at a place of the picture, for the bulge or pinch alone: lensSource() in
/// UiEffects.cpp. Smooth, so its derivatives say how big a pixel is.
float2 effectLens(UiEffect effect, float2 at)
{
    const float2 offset = at - effect.page * 0.5;
    const float scale = 1.0 + effect.lens * dot(offset, offset) / max(0.25 * dot(effect.page, effect.page), 1e-6);
    return effect.page * 0.5 + offset * (effect.lens < 0.0 ? scale / (1.0 + effect.lens) : scale);
}

/// The rest of the effects, for one colour. at: the place in the picture; source: effectLens() of it.
float2 effectSource(UiEffect effect, float2 at, float2 source, float channel)
{
    const float2 outwards = (at - effect.page * 0.5) / max(0.5 * length(effect.page), 1e-6); // 1 at the corners
    source += outwards * effect.fringe * channel;
    source.x += effect.split * channel;
    if (effect.wave > 0.0)
    {
        source.x += effect.wave * sin(source.y * effect.waveNumber + effect.wavePhase);
    }
    if (effect.glitch > 0.0)
    {
        // Two random numbers for each strip and jump (PCG's output step).
        uint state = (uint(int(floor(at.y / effect.glitchSlice)) + 4096) * 1973u + uint(effect.glitchSeed) * 9277u) *
                         747796405u + 2891336453u;
        state = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
        state = (state >> 22u) ^ state;
        // About a third of the strips jump; the others stay.
        if ((state & 0xFFu) < 88u)
        {
            const float jump = float((state >> 8u) & 0xFFFFu) / 32767.5 - 1.0;
            source.x += effect.glitch * (jump + 0.25 * channel);
        }
    }
    return source;
}

#endif
