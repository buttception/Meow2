/// Canvases in the world (Meow2/Graphics/Renderer/WorldUiPass.h): the same rectangles as Ui.hlsl, on a flat or bent
/// panel in the scene. Drawn into the HDR picture after the scene, hidden by its depth, one draw per panel.
/// g_push.frameBuffer is the heap index of a buffer of panels and their quads; g_push.instance is the byte offset of
/// this draw's panel, g_push.userData that of its first quad, and g_push.instanceBuffer its effect and channel
/// (UiShapes.hlsli).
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
    float2 part;         ///< The part's left and right edge in the picture.
    float2 rows;         ///< Its top and bottom.
};

struct VertexOutput
{
    float4 position : SV_Position;
    float2 at : TEXCOORD0; ///< Place on the page.
    nointerpolation uint quad : TEXCOORD1; ///< Byte offset of the quad.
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
    float2 at = float2(right ? quad.part.y : quad.part.x, low ? quad.rows.y : quad.rows.x);
    const bool distorted = effectOffset(g_push.instanceBuffer) != 0; // its part already has room for everything
    if (!distorted && (quad.kind == 0 || quad.kind == 3))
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
    if (!distorted)
    {
        at.x += (quad.baseline - at.y) * quad.slant; // italic
    }
    output.at = at;
    output.position = toClip(panel, at);
    output.quad = offset;
    return output;
}

float4 psMain(VertexOutput input) : SV_Target
{
    const ByteAddressBuffer data = heapBuffer(g_push.frameBuffer);
    const Panel panel = data.Load<Panel>(g_push.instance);
    const Quad quad = data.Load<Quad>(input.quad);
    // Before anything may leave: derivatives need all four pixels of a block.
    const uint effectAt = effectOffset(g_push.instanceBuffer);
    float2 at = input.at;
    UiEffect effect = (UiEffect)0;
    if (effectAt != 0)
    {
        effect = data.Load<UiEffect>(effectAt);
        at = effectLens(effect, at);
    }
    const float2 atX = ddx(at);
    const float2 atY = ddy(at);
    if (effectAt != 0)
    {
        at = effectSource(effect, input.at, at, effectChannel(g_push.instanceBuffer));
    }
    if (any(at < quad.clip.xy) || any(at >= quad.clip.zw))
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
    const Shape shape = {quad.box,           quad.uv,           quad.color,  quad.outlineColor, quad.image,    quad.kind,
                         quad.distanceScale, quad.outlineWidth, quad.dilate, quad.slant,        quad.baseline};
    float4 color = shapeColor(shape, at, atX, atY, heapSampler(panel.samplerIndex), effectAt != 0);
    color.rgb *= panel.brightness;
    return color;
}
