/// Game UI (Meow2/Graphics/Renderer/UiPass.h): screen-space rectangles, one instance of six vertices each, drawn over
/// the finished image in the order given and alpha-blended. g_push.userData is the heap index of a buffer holding a
/// float4 header (x, y: the target's width and height in pixels; z: the sampler's heap index as bits), then one quad
/// (128 bytes) each, then the canvases' effects. g_push.frameBuffer is the byte offset of the draw's first quad and
/// g_push.instance its effect and channel (UiShapes.hlsli). A quad:
///   float4 box          x, y (top-left), width, height, in pixels (y down)
///   float4 uv           uv0 (top-left), uv1 (bottom-right)
///   float4 color        linear colour and opacity
///   float4 outlineColor text: the outline's colour; arc: inner and outer radius in pixels, its start (radians
///                       clockwise from the top) and its sweep (radians)
///   float4 clip         left, top, right, bottom in pixels: nothing is drawn outside
///   float4 parameters   x: texture heap index (bits), y: kind (0 solid, 1 image, 2 text, 3 arc; bits),
///                       z: text: pixels per unit of the sampled distance, w: text: outline width in pixels
///   float4 style        text: x: how far the edge moves out in pixels (bold), y: slant per pixel of height
///                       (italic), z: the baseline's y in pixels (what the slant leans around)

///   float4 bounds       left, top, right, bottom in pixels: with an effect, where the quad can show

#include "Common.hlsli"
#include "UiShapes.hlsli"

struct VertexOutput
{
    float4 position : SV_Position;
    float2 pixel : TEXCOORD0; ///< Screen pixel, for the clip test.
    float2 uv : TEXCOORD1;
    float4 color : COLOR0;
    nointerpolation float4 outlineColor : COLOR1;
    nointerpolation float4 clip : TEXCOORD2;
    nointerpolation float4 parameters : TEXCOORD3;
    nointerpolation uint samplerIndex : TEXCOORD4;
    nointerpolation float dilate : TEXCOORD5;
    nointerpolation uint quad : TEXCOORD6; ///< Byte offset of the quad.
};

VertexOutput vsMain(uint vertexId : SV_VertexID)
{
    const ByteAddressBuffer quads = heapBuffer(g_push.userData);
    const float4 header = quads.Load<float4>(0);
    const uint quad = g_push.frameBuffer + (vertexId / 6) * 128;
    // Two triangles over the unit square: (0,0) (1,0) (1,1), (0,0) (1,1) (0,1); (0,0) is the top-left corner.
    const uint corner = vertexId % 6;
    const float2 at = float2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : 0.0,
                             corner == 2 || corner == 4 || corner == 5 ? 1.0 : 0.0);
    const float4 box = quads.Load<float4>(quad);
    const float4 uv = quads.Load<float4>(quad + 16);
    VertexOutput output;
    const float4 style = quads.Load<float4>(quad + 96);
    output.pixel = box.xy + at * box.zw;
    // Italic: each corner moves right by its height above the baseline times the slant (y grows downwards).
    output.pixel.x += (style.z - output.pixel.y) * style.y;
    if (effectOffset(g_push.instance) != 0)
    {
        const float4 bounds = quads.Load<float4>(quad + 112);
        output.pixel = lerp(bounds.xy, bounds.zw, at);
    }
    // Pixels (y down) to clip space (y up); the Vulkan viewport flip makes this the same on both backends.
    output.position = float4(output.pixel.x / header.x * 2.0 - 1.0, 1.0 - output.pixel.y / header.y * 2.0, 0.0, 1.0);
    output.uv = lerp(uv.xy, uv.zw, at);
    output.color = quads.Load<float4>(quad + 32);
    output.outlineColor = quads.Load<float4>(quad + 48);
    output.clip = quads.Load<float4>(quad + 64);
    output.parameters = quads.Load<float4>(quad + 80);
    output.samplerIndex = asuint(header.z);
    output.dilate = style.x;
    output.quad = quad;
    return output;
}

/// A pixel of a quad on a canvas with effects: the same shapes, looked up where the effects moved them from.
float4 distorted(VertexOutput input)
{
    const ByteAddressBuffer quads = heapBuffer(g_push.userData);
    const UiEffect effect = quads.Load<UiEffect>(effectOffset(g_push.instance));
    const float2 lensed = effectLens(effect, input.pixel);
    const float2 atX = ddx(lensed);
    const float2 atY = ddy(lensed);
    const float2 at = effectSource(effect, input.pixel, lensed, effectChannel(g_push.instance));
    if (any(at < input.clip.xy) || any(at >= input.clip.zw))
    {
        discard;
    }
    const float4 style = quads.Load<float4>(input.quad + 96);
    const Shape shape = {quads.Load<float4>(input.quad),
                         quads.Load<float4>(input.quad + 16),
                         input.color,
                         input.outlineColor,
                         asuint(input.parameters.x),
                         asuint(input.parameters.y),
                         input.parameters.z,
                         input.parameters.w,
                         style.x,
                         style.y,
                         style.z};
    return shapeColor(shape, at, atX, atY, heapSampler(input.samplerIndex), true);
}

float4 psMain(VertexOutput input) : SV_Target
{
    if (effectOffset(g_push.instance) != 0)
    {
        return distorted(input);
    }
    if (any(input.pixel < input.clip.xy) || any(input.pixel >= input.clip.zw))
    {
        discard;
    }
    const uint kind = asuint(input.parameters.y);
    if (kind == 0)
    {
        return input.color;
    }
    if (kind == 3)
    {
        // Its texture coordinates are the offset from the circle's centre, in pixels.
        return float4(input.color.rgb, input.color.a * arcCoverage(input.uv, input.outlineColor, 1.0));
    }
    const Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(asuint(input.parameters.x))];
    const float4 texel = image.Sample(heapSampler(input.samplerIndex), input.uv);
    if (kind == 1)
    {
        return texel * input.color;
    }
    // Text: the stored distance to the outline, in screen pixels (positive inside). Coverage ramps over one pixel
    // around the edge, so letters are smooth at any size; the outline is the same ramp moved outwards.
    // Bold moves the edge outwards by input.dilate pixels: the same distance field, read further out.
    const float distance = (texel.r - c_glyphEdge) * input.parameters.z + input.dilate;
    const float fill = saturate(distance + 0.5);
    const float outlineWidth = input.parameters.w;
    if (outlineWidth <= 0.0)
    {
        return float4(input.color.rgb, input.color.a * fill);
    }
    const float edge = saturate(distance + outlineWidth + 0.5);
    const float4 color = lerp(input.outlineColor, input.color, fill);
    return float4(color.rgb, color.a * edge);
}
