/// Canvases in the world (Meow2/Graphics/Renderer/WorldUiPass.h): the same rectangles as Ui.hlsl, on a flat or bent
/// panel in the scene. Drawn into the HDR picture after the scene, hidden by its depth, one draw per panel.
/// g_push.frameBuffer is the heap index of a buffer of panels and their quads; g_push.instance is the byte offset of
/// this draw's panel, g_push.userData that of its first quad.
///
/// Positions on a panel are in page units: x right, y down from its top-left corner.

#include "Common.hlsli"
#include "UiShapes.hlsli"

/// One panel (PanelGpu in WorldUiPass.cpp).
struct Panel
{
    float4 toClip[4];    ///< Rows of the matrix from the panel's own metres to clip space.
    float4 page;         ///< x, y: the panel's width and height in metres, z: page units per metre, w: bend, radians.
    float4 depthToView;  ///< (y - d·w) / (d·z - x) is the distance ahead for a depth d.
    float2 depthScale;   ///< The scene's depth texture's size / the picture's size.
    float unitsPerPixel; ///< Page units a screen pixel covers, for each unit of the clip position's w.
    float brightness;    ///< Multiplies every colour.
    uint depth;          ///< Heap index of the scene's depth; 0: nothing hides the panel.
    uint samplerIndex;   ///< Heap index of the sampler.
    uint2 padding;       ///< Unused.
};

/// One rectangle, or the part of one between two facets of a bent panel (QuadGpu in WorldUiPass.cpp).
struct Quad
{
    float4 box;          ///< x, y (top-left), width, height of the whole rectangle.
    float4 uv;           ///< Its top-left and bottom-right corners' texture coordinates.
    float4 color;        ///< Linear colour and opacity.
    float4 outlineColor; ///< Text: the outline's colour; arc: radii, start and sweep (UiShapes.hlsli).
    float4 clip;         ///< left, top, right, bottom: nothing is drawn outside.
    uint image;          ///< Heap index of its texture.
    uint kind;           ///< 0 solid, 1 image, 2 text, 3 arc.
    float distanceScale; ///< Text: page units per unit of the sampled distance.
    float outlineWidth;  ///< Text: the outline's width.
    float dilate;        ///< Text: how far the edge moves out (bold).
    float slant;         ///< Text: shift right per unit above the baseline (italic).
    float baseline;      ///< Text: the baseline's y.
    float padding;       ///< Unused.
    float2 part;         ///< The part's left and right edge.
    float2 padding2;     ///< Unused.
};

struct VertexOutput
{
    float4 position : SV_Position;
    float2 at : TEXCOORD0; ///< Place on the page.
    float2 uv : TEXCOORD1;
    nointerpolation uint quad : TEXCOORD2; ///< Byte offset of the quad.
};

/// A place on the page in the panel's own metres, laid around its bend.
float3 panelPoint(Panel panel, float2 at)
{
    const float along = at.x / panel.page.z - panel.page.x * 0.5;
    const float up = panel.page.y * 0.5 - at.y / panel.page.z;
    if (panel.page.w == 0.0)
    {
        return float3(along, up, 0.0);
    }
    const float radius = panel.page.x / panel.page.w;
    const float angle = along / radius;
    return float3(radius * sin(angle), up, -radius * (1.0 - cos(angle)));
}

float4 toClip(Panel panel, float2 at)
{
    const float4x4 m = float4x4(panel.toClip[0], panel.toClip[1], panel.toClip[2], panel.toClip[3]);
    return mul(float4(panelPoint(panel, at), 1.0), m);
}

VertexOutput vsMain(uint vertexId : SV_VertexID)
{
    const ByteAddressBuffer data = heapBuffer(g_push.frameBuffer);
    const Panel panel = data.Load<Panel>(g_push.instance);
    const uint offset = g_push.userData + (vertexId / 6) * sizeof(Quad);
    const Quad quad = data.Load<Quad>(offset);
    // Two triangles: (0,0) (1,0) (1,1), (0,0) (1,1) (0,1); (0,0) is the top-left corner.
    const uint corner = vertexId % 6;
    const bool right = corner == 1 || corner == 2 || corner == 4;
    const bool low = corner == 2 || corner == 4 || corner == 5;
    float2 at = float2(right ? quad.part.y : quad.part.x, low ? quad.box.y + quad.box.w : quad.box.y);
    if (quad.kind == 0 || quad.kind == 3)
    {
        // Room for the smooth edge: a pixel more on the rectangle's own sides, not where a bent panel cuts it. So a
        // line thinner than a pixel is drawn faintly all along instead of in pieces.
        const float pixel = max(toClip(panel, at).w, 0.0) * panel.unitsPerPixel;
        if (right ? quad.part.y >= quad.box.x + quad.box.z : quad.part.x <= quad.box.x)
        {
            at.x += right ? pixel : -pixel;
        }
        at.y += low ? pixel : -pixel;
    }
    VertexOutput output;
    output.uv = quad.uv.xy + (quad.uv.zw - quad.uv.xy) * (at - quad.box.xy) / max(quad.box.zw, 1e-6);
    at.x += (quad.baseline - at.y) * quad.slant; // italic
    output.at = at;
    output.position = toClip(panel, at);
    output.quad = offset;
    return output;
}

/// How much of a pixel `size` wide around x lies between two edges.
float between(float x, float size, float low, float high)
{
    return saturate((min(high, x + size * 0.5) - max(low, x - size * 0.5)) / size);
}

/// The colour of a glyph at a place on its atlas. pixel: a screen pixel's size in page units.
float4 glyph(Quad quad, float stored, float pixel)
{
    const float distance = (stored - c_glyphEdge) * quad.distanceScale + quad.dilate;
    const float fill = saturate(distance / pixel + 0.5);
    if (quad.outlineWidth <= 0.0)
    {
        return float4(quad.color.rgb, quad.color.a * fill);
    }
    const float edge = saturate((distance + quad.outlineWidth) / pixel + 0.5);
    const float4 color = lerp(quad.outlineColor, quad.color, fill);
    return float4(color.rgb, color.a * edge);
}

float4 psMain(VertexOutput input) : SV_Target
{
    const ByteAddressBuffer data = heapBuffer(g_push.frameBuffer);
    const Panel panel = data.Load<Panel>(g_push.instance);
    const Quad quad = data.Load<Quad>(input.quad);
    // Before anything may leave: derivatives need all four pixels of a block.
    const float2 footprint = max(fwidth(input.at), 1e-6);
    const float pixel = 0.5 * (footprint.x + footprint.y);
    const float2 uvX = ddx(input.uv);
    const float2 uvY = ddy(input.uv);
    if (any(input.at < quad.clip.xy) || any(input.at >= quad.clip.zw))
    {
        discard;
    }
    if (panel.depth != 0)
    {
        const Texture2D<float> depths = ResourceDescriptorHeap[panel.depth];
        const float2 scene = depths.Load(int3(int2(input.position.xy * panel.depthScale), 0)).xx;
        const float2 depth = float2(scene.x, input.position.z);
        const float2 ahead = (panel.depthToView.yy - depth * panel.depthToView.w) /
                             max(depth * panel.depthToView.z - panel.depthToView.x, 1e-9);
        // A little slack, for a panel lying on a wall.
        if (ahead.y > ahead.x * 1.001 + 0.002)
        {
            discard;
        }
    }
    float4 color = quad.color;
    if (quad.kind == 0)
    {
        color.a *= between(input.at.x, footprint.x, quad.box.x, quad.box.x + quad.box.z) *
                   between(input.at.y, footprint.y, quad.box.y, quad.box.y + quad.box.w);
    }
    else if (quad.kind == 3)
    {
        color.a *= arcCoverage(input.uv, quad.outlineColor, pixel);
    }
    else
    {
        const Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(quad.image)];
        const SamplerState linearClamp = heapSampler(panel.samplerIndex);
        if (quad.kind == 1)
        {
            color *= image.SampleGrad(linearClamp, input.uv, uvX, uvY);
        }
        else
        {
            // Far away a pixel covers more than a letter's stroke, and one sample would flicker between on and off:
            // several within the pixel are averaged, weighted by how much they cover.
            const uint side = pixel <= 1.0 ? 1 : (pixel <= 3.0 ? 2 : 4);
            float4 sum = 0.0;
            for (uint i = 0; i < side * side; ++i)
            {
                const float2 offset = (float2(i % side, i / side) + 0.5) / float(side) - 0.5;
                const float stored = image.SampleLevel(linearClamp, input.uv + uvX * offset.x + uvY * offset.y, 0).r;
                const float4 one = glyph(quad, stored, pixel / float(side));
                sum += float4(one.rgb * one.a, one.a);
            }
            color = float4(sum.rgb / max(sum.a, 1e-6), sum.a / float(side * side));
        }
    }
    color.rgb *= panel.brightness;
    return color;
}
