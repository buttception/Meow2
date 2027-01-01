/// Smooths the edges of a finished picture (Meow2/Graphics/Renderer/AntiAliasing.h), in the spirit of Timothy Lottes'
/// FXAA (2009): edges are found by brightness alone, so it works on whatever was drawn.
///
/// A slanted edge is a staircase on the screen. Following a step to both its ends tells where on it a pixel is, and so
/// how much of the pixel the real, straight edge would have covered: that share of the pixel across the edge is mixed in.
///
/// g_push.userData: heap index of the picture; g_push.instanceBuffer: writable heap index of the output.

#include "Common.hlsli"

/// How many pixels an edge is followed each way: steps longer than twice this are nearly level, and barely show.
static const int c_reach = 24;

/// An edge needs this much of the brightest neighbour's brightness, and at least the second value.
static const float c_contrast = 0.125;
static const float c_leastContrast = 0.04;

/// The picture is HDR: brightness is squeezed below 1, as multi-sampling's average is (Resolve.hlsl).
float3 squeeze(float3 color)
{
    color = max(color, 0.0);
    return color / (1.0 + max(color.r, max(color.g, color.b)));
}

float3 unsqueeze(float3 color)
{
    return color / max(1.0 - max(color.r, max(color.g, color.b)), 1e-4);
}

/// How bright a pixel looks: the root makes equal steps look about equal.
float brightness(Texture2D<float4> image, int2 pixel, int2 last)
{
    const float3 color = squeeze(image.Load(int3(clamp(pixel, 0, last), 0)).rgb);
    return sqrt(dot(color, float3(0.299, 0.587, 0.114)));
}

[numthreads(8, 8, 1)]
void csFxaa(uint3 id : SV_DispatchThreadID)
{
    const Texture2D<float4> image = ResourceDescriptorHeap[g_push.userData];
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    uint2 size;
    image.GetDimensions(size.x, size.y);
    if (any(id.xy >= size))
    {
        return;
    }
    const int2 last = int2(size) - 1;
    const int2 pixel = int2(id.xy);
    const float4 color = image.Load(int3(pixel, 0));

    const float middle = brightness(image, pixel, last);
    const float up = brightness(image, pixel + int2(0, -1), last);
    const float down = brightness(image, pixel + int2(0, 1), last);
    const float left = brightness(image, pixel + int2(-1, 0), last);
    const float right = brightness(image, pixel + int2(1, 0), last);
    const float brightest = max(middle, max(max(up, down), max(left, right)));
    const float darkest = min(middle, min(min(up, down), min(left, right)));
    const float contrast = brightest - darkest;
    if (contrast < max(c_leastContrast, brightest * c_contrast))
    {
        output[pixel] = color;
        return;
    }

    // Which way the edge runs: across it, brightness bends the most.
    const float upLeft = brightness(image, pixel + int2(-1, -1), last);
    const float upRight = brightness(image, pixel + int2(1, -1), last);
    const float downLeft = brightness(image, pixel + int2(-1, 1), last);
    const float downRight = brightness(image, pixel + int2(1, 1), last);
    const float bendsDown = abs(up + down - 2.0 * middle) * 2.0 + abs(upLeft + downLeft - 2.0 * left) +
                            abs(upRight + downRight - 2.0 * right);
    const float bendsAcross = abs(left + right - 2.0 * middle) * 2.0 + abs(upLeft + upRight - 2.0 * up) +
                              abs(downLeft + downRight - 2.0 * down);
    const bool level = bendsDown >= bendsAcross;
    const int2 along = level ? int2(1, 0) : int2(0, 1);

    // The side with the stronger step is where the edge is.
    const float before = level ? up : left;
    const float after = level ? down : right;
    const bool first = abs(before - middle) >= abs(after - middle);
    const int2 across = (level ? int2(0, 1) : int2(1, 0)) * (first ? -1 : 1);
    const float other = first ? before : after;
    const float edge = (middle + other) * 0.5; // the brightness on the edge itself, between the two rows
    const float enough = abs(other - middle) * 0.25;

    // Along the edge both ways, until the two rows no longer average to the same: there the staircase steps.
    int2 distances = int2(c_reach, c_reach);
    float2 ends = 0.0;
    for (int side = 0; side < 2; ++side)
    {
        const int2 direction = side == 0 ? -along : along;
        for (int i = 1; i <= c_reach; ++i)
        {
            const int2 at = pixel + direction * i;
            ends[side] =
                (brightness(image, at, last) + brightness(image, at + across, last)) * 0.5 - edge;
            if (abs(ends[side]) >= enough)
            {
                distances[side] = i;
                break;
            }
        }
    }
    const int nearest = distances.x <= distances.y ? 0 : 1;
    float share = 0.0;
    // Only if the nearer end steps towards this row: at the other end it's the row across that gives way.
    if (abs(ends[nearest]) >= enough && (ends[nearest] < 0.0) != (middle - edge < 0.0))
    {
        share = 0.5 - (float(distances[nearest]) - 0.5) / float(distances.x + distances.y - 1);
    }

    // A speck or a line one pixel wide has no long edge to follow: it's softened by how much it stands out.
    const float around =
        ((up + down + left + right) * 2.0 + upLeft + upRight + downLeft + downRight) / 12.0;
    const float standsOut = smoothstep(0.0, 1.0, saturate(abs(around - middle) / contrast));
    share = max(share, standsOut * standsOut * 0.5);

    const float3 neighbour = squeeze(image.Load(int3(clamp(pixel + across, 0, last), 0)).rgb);
    output[pixel] = float4(unsqueeze(lerp(squeeze(color.rgb), neighbour, saturate(share))), color.a);
}
