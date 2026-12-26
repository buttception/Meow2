// Ambient occlusion and reflections worked out from what's on screen: the G-buffer, its depth, and for reflections the
// last frame's lit picture (docs/wiki/ScreenSpace.md). Deferred lighting reads the results (Lighting.hlsli).
//
// g_push.userData: heap index of the view's ScreenSpaceConstants. g_push.instanceBuffer: writable heap index of the
// texture the pass writes; g_push.frameBuffer: of the level it reads, and g_push.instance: which level it writes, for
// the passes that make mip levels.
//
// Positions are relative to the camera, in the world's axes, so the G-buffer's normals need no turning and a camera far
// from the origin loses no precision.
#include "Common.hlsli"
#include "Atmosphere.hlsli" // c_pi, octahedral directions; needs Common.hlsli first

static const float c_halfPi = 1.57079632679;

static const uint c_slices = 2;         // directions through each pixel, half a turn all together
static const uint c_steps = 4;          // samples to each side
static const float c_widestShare = 0.2; // the farthest a sample is from its pixel, as a share of the picture's height

static const uint c_mostSteps = 96;   // cells a reflected ray visits before it gives up
static const float c_farthest = 500.0; // metres a reflected ray goes
static const float c_widestBlur = 0.06; // the farthest a rough surface blurs a reflection, as a share of the picture's height
static const uint c_blurTaps = 32;      // samples of that blur

ScreenSpaceConstants screenSpace()
{
    return loadElement<ScreenSpaceConstants>(g_push.userData, 0);
}

/// Metres in front of the camera's plane, from a depth above 0, in any projection.
float viewDepth(ScreenSpaceConstants constants, float depth)
{
    return (constants.depthToView.x - depth * constants.depthToView.y) /
           (depth * constants.depthToView.z - constants.depthToView.w);
}

/// Where a point of the picture is. `pixel` counts from the top left, pixel centres at .5.
float3 positionAt(ScreenSpaceConstants constants, float2 pixel, float depth)
{
    const float2 ndc = float2(pixel.x * constants.size.z * 2.0 - 1.0, 1.0 - pixel.y * constants.size.w * 2.0);
    const float4 position = mul(float4(ndc, depth, 1.0), MEOW2_ROWS(constants, inverseViewProjection));
    return position.xyz / position.w;
}

/// The unit direction from a point towards the eye: right for orthographic cameras too, which see along parallel lines.
float3 towardsEye(ScreenSpaceConstants constants, float2 pixel, float3 position)
{
    return normalize(positionAt(constants, pixel, 1.0) - position); // depth 1: the near plane
}

/// Pixels a metre covers at a view depth.
float pixelsPerMetre(ScreenSpaceConstants constants, float z)
{
    return constants.scale.x / (z * constants.scale.y + constants.scale.z);
}

/// The arc from the view direction to a horizon, weighted by the cosine to the normal (Jimenez et al. 2016, equation 7).
float arcVisibility(float horizon, float normalAngle)
{
    return 0.25 * (cos(normalAngle) + 2.0 * horizon * sin(normalAngle) - cos(2.0 * horizon - normalAngle));
}

/// Ground-truth ambient occlusion (Jimenez et al. 2016): how much of the light from all around reaches each pixel of a
/// picture half as wide and high. The hemisphere is cut into slices through the view direction; in each, the nearby
/// depths give the highest horizon to both sides, and what lies between them is open.
[numthreads(8, 8, 1)]
void csOcclusion(uint3 id : SV_DispatchThreadID)
{
    const ScreenSpaceConstants constants = screenSpace();
    const uint2 size = uint2(constants.size.xy);
    if (any(id.xy >= (size + 1) / 2))
    {
        return;
    }
    RWTexture2D<float> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    const Texture2D<float> depths = ResourceDescriptorHeap[constants.depth];
    const Texture2D<float4> normals = ResourceDescriptorHeap[constants.normal];
    const uint2 at = min(id.xy * 2, size - 1);
    const float depth = depths.Load(int3(at, 0));
    if (depth <= 0.0)
    {
        output[id.xy] = 1.0;
        return;
    }
    const float2 pixel = float2(at) + 0.5;
    const float3 position = positionAt(constants, pixel, depth);
    const float3 normal = normalize(normals.Load(int3(at, 0)).xyz);
    const float3 view = towardsEye(constants, pixel, position);

    float radius = constants.occlusion.x;
    float reach = radius * pixelsPerMetre(constants, viewDepth(constants, depth));
    const float widest = constants.size.y * c_widestShare;
    if (reach > widest)
    {
        radius *= widest / reach; // close up: a smaller radius rather than samples spread too thin
        reach = widest;
    }
    if (reach < 1.5)
    {
        output[id.xy] = 1.0; // too far away to see
        return;
    }

    // 16 pixels, 16 turns of the slices, in a pattern csSmoothOcclusion's 4 × 4 average takes out exactly.
    const float turn = frac(float((((id.x + id.y) & 3) << 2) + (id.x & 3)) / 16.0 + constants.occlusion.z);
    const float shift = frac(0.25 * float((id.y - id.x) & 3) + constants.occlusion.w);

    float open = 0.0;
    for (uint slice = 0; slice < c_slices; ++slice)
    {
        const float angle = (float(slice) + turn) * c_pi / float(c_slices);
        const float2 direction = float2(cos(angle), sin(angle));
        // The same direction in the world, and the plane through it and the eye.
        const float3 across = constants.right.xyz * direction.x - constants.up.xyz * direction.y;
        const float3 tangent = normalize(across - view * dot(across, view));
        const float3 axis = cross(tangent, view);
        const float3 projected = normal - axis * dot(normal, axis);
        const float weight = max(length(projected), 1e-4);
        const float cosine = clamp(dot(projected, view) / weight, -1.0, 1.0);
        const float normalAngle = (dot(projected, tangent) < 0.0 ? -1.0 : 1.0) * acos(cosine);
        for (uint side = 0; side < 2; ++side)
        {
            const float way = side == 0 ? 1.0 : -1.0;
            // Nothing lies lower than the surface itself, a right angle from its normal.
            const float lowest = cos(normalAngle + way * c_halfPi);
            float highest = lowest;
            for (uint i = 0; i < c_steps; ++i)
            {
                const float share = (float(i) + shift) / float(c_steps);
                const float2 tap = pixel + direction * way * (1.0 + share * share * (reach - 1.0)); // denser near
                if (any(tap < 0.0) || any(tap >= constants.size.xy))
                {
                    break;
                }
                const float there = depths.Load(int3(tap, 0));
                if (there <= 0.0)
                {
                    continue; // the sky hides nothing
                }
                const float3 offset = positionAt(constants, floor(tap) + 0.5, there) - position;
                const float distance2 = dot(offset, offset);
                const float near = saturate(1.0 - distance2 / (radius * radius)); // fades out towards the radius
                const float horizon = dot(offset, view) / sqrt(max(distance2, 1e-12));
                highest = max(highest, lerp(lowest, horizon, near));
            }
            open += weight * arcVisibility(way * acos(clamp(highest, -1.0, 1.0)), normalAngle);
        }
    }
    output[id.xy] = pow(saturate(open / float(c_slices)), constants.occlusion.y);
}

/// Brings the occlusion to full size: for each pixel the average of the 4 × 4 around it, which holds every turn of the
/// pattern once, from the samples that lie on the pixel's own surface.
[numthreads(8, 8, 1)]
void csSmoothOcclusion(uint3 id : SV_DispatchThreadID)
{
    const ScreenSpaceConstants constants = screenSpace();
    const int2 size = int2(constants.size.xy);
    const int2 at = int2(id.xy);
    if (any(at >= size))
    {
        return;
    }
    RWTexture2D<float> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    const Texture2D<float> depths = ResourceDescriptorHeap[constants.depth];
    const Texture2D<float4> normals = ResourceDescriptorHeap[constants.normal];
    const Texture2D<float> rough = ResourceDescriptorHeap[constants.roughOcclusion];
    const float depth = depths.Load(int3(at, 0));
    if (depth <= 0.0)
    {
        output[at] = 1.0;
        return;
    }
    const float3 position = positionAt(constants, float2(at) + 0.5, depth);
    const float3 normal = normalize(normals.Load(int3(at, 0)).xyz);
    const float tolerance = constants.occlusion.x * 0.05 + viewDepth(constants, depth) * 0.005;
    const int2 halfSize = (size + 1) / 2;
    const int2 first = at / 2 - 2 + (at & 1); // the window of four whose middle is nearest
    float sum = 0.0;
    float weights = 0.0;
    for (int i = 0; i < 16; ++i)
    {
        const int2 texel = clamp(first + int2(i & 3, i >> 2), int2(0, 0), halfSize - 1);
        const int2 from = min(texel * 2, size - 1);
        const float there = depths.Load(int3(from, 0));
        if (there <= 0.0)
        {
            continue;
        }
        const float away = abs(dot(positionAt(constants, float2(from) + 0.5, there) - position, normal));
        const float weight = saturate(1.0 - away / tolerance);
        sum += rough.Load(int3(texel, 0)) * weight;
        weights += weight;
    }
    output[at] = weights > 0.01 ? sum / weights : rough.Load(int3(min(at / 2, halfSize - 1), 0));
}

/// One level of the nearest-depth pyramid: each texel holds the depth nearest to the camera (the largest, with reversed
/// Z) of the 2 × 2 under it. Level 0 is made from the depth itself. A ray that stays in front of a texel's depth can skip
/// everything under it.
[numthreads(8, 8, 1)]
void csNearestDepth(uint3 id : SV_DispatchThreadID)
{
    const ScreenSpaceConstants constants = screenSpace();
    const uint2 size = uint2(constants.pyramidWidth, constants.pyramidHeight) >> g_push.instance;
    if (any(id.xy >= size))
    {
        return;
    }
    RWTexture2D<float> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    float nearest = 0.0;
    if (g_push.instance == 0)
    {
        const Texture2D<float> depths = ResourceDescriptorHeap[constants.depth];
        for (uint i = 0; i < 4; ++i)
        {
            nearest = max(nearest, depths.Load(int3(id.xy * 2 + uint2(i & 1, i >> 1), 0))); // outside: 0, the farthest
        }
    }
    else
    {
        RWTexture2D<float> above = ResourceDescriptorHeap[g_push.frameBuffer];
        for (uint i = 0; i < 4; ++i)
        {
            nearest = max(nearest, above[id.xy * 2 + uint2(i & 1, i >> 1)]);
        }
    }
    output[id.xy] = nearest;
}

/// The depth nearest to the camera in a cell of 2^level × 2^level pixels.
float nearestIn(ScreenSpaceConstants constants, uint2 cell, uint level)
{
    if (level == 0)
    {
        const Texture2D<float> depths = ResourceDescriptorHeap[constants.depth];
        return depths.Load(int3(cell, 0));
    }
    const Texture2D<float> pyramid = ResourceDescriptorHeap[constants.depthPyramid];
    return pyramid.Load(int3(cell, level - 1));
}

/// Follows a ray over the picture until it goes behind something near enough to have been hit.
///
/// In (pixel x, pixel y, depth) a straight line stays straight, so the ray is a segment there. Each step takes it to the
/// edge of its cell; where the cell's nearest depth is behind it, larger cells follow, else smaller ones (hierarchical
/// tracing, Uludag 2014).
/// @param origin    Where it starts, relative to the camera.
/// @param direction Its unit direction.
/// @param pixel     [out] The pixel it hit.
/// @return True if it hit something.
bool traceScreen(ScreenSpaceConstants constants, float3 origin, float3 direction, out uint2 pixel)
{
    pixel = 0;
    const float4 start = mul(float4(origin, 1.0), MEOW2_ROWS(constants, viewProjection));
    const float4 along = mul(float4(direction, 0.0), MEOW2_ROWS(constants, viewProjection));
    // A ray coming back towards the camera ends just before the near plane, where depth (z / w) is 1.
    float reach = c_farthest;
    if (along.z > along.w)
    {
        reach = min(reach, (start.w - start.z) / (along.z - along.w) * 0.99);
    }
    if (reach <= 0.0)
    {
        return false;
    }
    const float4 end = start + along * reach;
    const float2 toPixels = float2(0.5, -0.5) * constants.size.xy;
    const float3 from = float3(start.xy / start.w * toPixels + constants.size.xy * 0.5, start.z / start.w);
    const float3 to = float3(end.xy / end.w * toPixels + constants.size.xy * 0.5, end.z / end.w);
    float3 path = to - from;
    if (max(abs(path.x), abs(path.y)) < 1.0)
    {
        return false; // straight at or away from the eye: nothing on screen shows what's there
    }
    path.xy += float2(abs(path.x) < 1e-3 ? 1e-3 : 0.0, abs(path.y) < 1e-3 ? 1e-3 : 0.0); // no division by zero
    const float2 inverse = 1.0 / path.xy;
    const float2 ahead = float2(path.x > 0.0 ? 1.0 : 0.0, path.y > 0.0 ? 1.0 : 0.0);
    const float nudge = 0.01 / max(abs(path.x), abs(path.y)); // a hundredth of a pixel: over the edge of a cell

    const float2 leave = (floor(from.xy) + ahead - from.xy) * inverse;
    float t = min(leave.x, leave.y) + nudge; // past its own pixel
    uint level = 0;
    for (uint i = 0; i < c_mostSteps && t < 1.0; ++i)
    {
        const float3 now = from + path * t;
        if (any(now.xy < 0.0) || any(now.xy >= constants.size.xy))
        {
            return false;
        }
        const float cellSize = float(1u << level);
        const uint2 cell = uint2(now.xy) >> level;
        const float2 edge = ((float2(cell) + ahead) * cellSize - from.xy) * inverse;
        const float next = min(min(edge.x, edge.y) + nudge, 1.0);
        const float nearest = nearestIn(constants, cell, level);
        const float rayFar = min(now.z, from.z + path.z * next);
        if (rayFar > nearest) // reversed Z: in front of everything in the cell
        {
            t = max(next, t + nudge);
            level = min(level + 1, constants.pyramidLevels);
            continue;
        }
        if (level > 0)
        {
            if (path.z < 0.0) // going away: nothing to meet before it's as deep as the nearest thing
            {
                t = clamp((nearest - from.z) / path.z, t, next);
            }
            --level;
            continue;
        }
        // Behind this pixel's surface. Just behind is a hit; far behind, the ray passes at the back of something.
        const float rayNear = max(now.z, from.z + path.z * next);
        const float surface = viewDepth(constants, nearest);
        if (viewDepth(constants, max(rayNear, 1e-9)) < surface + constants.reflection.y + surface * 0.01)
        {
            pixel = uint2(now.xy);
            return true;
        }
        t = max(next, t + nudge);
    }
    return false;
}

/// What a pixel mirrors with: the topmost layer's normal and roughness, which is a clear coat's where there is one.
/// @return False on the sky, and on surfaces too rough to reflect the picture.
bool polishedAt(ScreenSpaceConstants constants, int2 at, out float depth, out float3 normal, out float roughness)
{
    normal = 0.0;
    roughness = 1.0;
    const Texture2D<float> depths = ResourceDescriptorHeap[constants.depth];
    depth = depths.Load(int3(at, 0));
    if (depth <= 0.0)
    {
        return false;
    }
    const Texture2D<float4> normals = ResourceDescriptorHeap[constants.normal];
    const Texture2D<float4> materials = ResourceDescriptorHeap[constants.material];
    const Texture2D<float4> albedo = ResourceDescriptorHeap[constants.albedo];
    const float4 stored = normals.Load(int3(at, 0));
    const float4 material = materials.Load(int3(at, 0));
    normal = normalize(stored.xyz);
    roughness = material.g;
    if (albedo.Load(int3(at, 0)).a < 0.5) // a clear coat, which mirrors more than what's under it
    {
        const Texture2D<float4> emissive = ResourceDescriptorHeap[constants.emissive];
        normal = octahedralDirection(float2(stored.a, emissive.Load(int3(at, 0)).a));
        roughness = material.a;
    }
    return roughness < constants.reflection.x;
}

/// How much a neighbour's reflection says about a pixel's own: 1 on the same flat surface; 0 on another one, or where
/// the surface has turned by more than the roughness blurs over.
float sameMirror(float3 position, float3 normal, float roughness, float3 otherPosition, float3 otherNormal)
{
    const float3 offset = otherPosition - position;
    const float slope = abs(dot(offset, normal)) / max(length(offset), 1e-6);
    const float turn = 2.0 * roughness * roughness + 0.02; // radians
    return saturate(2.0 - slope * 10.0) * saturate(2.0 - (1.0 - dot(normal, otherNormal)) * 4.0 / (turn * turn));
}

/// What each polished pixel reflects of the picture: rgb the light, before exposure, times a, how sure it is (0 leaves
/// the sky and the bounced light). One mirror ray a pixel. A second texture gets 1 / how far a rough surface blurs that,
/// in pixels, for csBlurReflections (the inverse, so where its levels average near and far, the near, sharp one counts
/// more): on a flat surface the finished reflection is blurred, outlines and all. A bumpy or curved one has no
/// neighbours to blur with, so it reads a blurrier level of the last frame's picture instead.
[numthreads(8, 8, 1)]
void csReflect(uint3 id : SV_DispatchThreadID)
{
    const ScreenSpaceConstants constants = screenSpace();
    if (any(id.xy >= uint2(constants.size.xy)))
    {
        return;
    }
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer & 0xFFFFu];
    RWTexture2D<float2> widths = ResourceDescriptorHeap[g_push.instanceBuffer >> 16];
    output[id.xy] = 0.0;
    widths[id.xy] = 0.0;
    float depth;
    float3 normal;
    float roughness;
    if (!polishedAt(constants, int2(id.xy), depth, normal, roughness))
    {
        return;
    }
    const float2 pixel = float2(id.xy) + 0.5;
    const float3 position = positionAt(constants, pixel, depth);
    const float3 view = towardsEye(constants, pixel, position);
    const float3 direction = reflect(-view, normal);
    const float z = viewDepth(constants, depth);
    uint2 hit;
    // Starts a little off the surface, or a flat one would hit itself through rounding.
    const bool found = traceScreen(constants, position + normal * (0.001 + z * 0.0005), direction, hit);
    const float2 hitPixel = float2(hit) + 0.5;
    const Texture2D<float> depths = ResourceDescriptorHeap[constants.depth];
    const float travelled =
        found ? length(positionAt(constants, hitPixel, depths.Load(int3(hit, 0))) - position) : c_farthest;

    // The cone a rough surface gathers light from is about roughness² wide per metre. A flat mirror shows what it hit as
    // far behind it as the ray went.
    const float width = min(roughness * roughness * travelled * pixelsPerMetre(constants, z + travelled),
                            c_widestBlur * constants.size.y);
    float flatness = 1.0;
    if (width > 1.0)
    {
        float sum = 0.0;
        float count = 0.0;
        for (uint i = 0; i < 4; ++i)
        {
            const float2 way = float2((i & 1) != 0 ? 0.0 : 1.0, (i & 1) != 0 ? 1.0 : 0.0) * (i < 2 ? 1.0 : -1.0);
            const int2 at = int2(pixel + way * max(width * 0.5, 1.0));
            float otherDepth;
            float3 otherNormal;
            float otherRoughness;
            if (any(at < 0) || any(at >= int2(constants.size.xy)) ||
                !polishedAt(constants, at, otherDepth, otherNormal, otherRoughness))
            {
                continue;
            }
            const float3 there = positionAt(constants, float2(at) + 0.5, otherDepth);
            if (abs(dot(there - position, normal)) < 0.3 * length(there - position)) // else something beside it
            {
                sum += sameMirror(position, normal, roughness, there, otherNormal);
                count += 1.0;
            }
        }
        flatness = count > 0.0 ? sum / count : 1.0;
    }
    widths[id.xy] = float2(1.0 / max(width * flatness, 1.0), 1.0);
    if (!found)
    {
        return;
    }

    // Where that surface was in the last frame's picture.
    const Texture2D<float2> motions = ResourceDescriptorHeap[constants.motion];
    const float2 before = hitPixel * constants.size.zw - motions.Load(int3(hit, 0)) * float2(0.5, -0.5);
    // Sure of itself in the middle of the picture, on surfaces that face the ray, and well below the roughness limit.
    const float2 margin = min(min(before, 1.0 - before), min(hitPixel, constants.size.xy - hitPixel) * constants.size.zw);
    const Texture2D<float4> normals = ResourceDescriptorHeap[constants.normal];
    const float limit = constants.reflection.x;
    float sure = saturate(margin.x * 12.0) * saturate(margin.y * 12.0);
    sure *= saturate(-4.0 * dot(normalize(normals.Load(int3(hit, 0)).xyz), direction));
    sure *= 1.0 - smoothstep(limit * 0.6, limit, roughness);
    const float level = clamp(log2(max(width * (1.0 - flatness), 1.0)), 0.0, float(constants.pictureLevels - 1));
    const Texture2D<float4> picture = ResourceDescriptorHeap[constants.picture];
    output[id.xy] = float4(picture.SampleLevel(heapSampler(constants.linearSampler), before, level).rgb, 1.0) * sure;
}

/// One smaller level of the traced reflections and of their widths: the average of the 2 × 2 above.
[numthreads(8, 8, 1)]
void csShrinkReflections(uint3 id : SV_DispatchThreadID)
{
    const ScreenSpaceConstants constants = screenSpace();
    const int2 size = int2(constants.size.xy);
    if (any(int2(id.xy) >= max(size >> g_push.instance, 1)))
    {
        return;
    }
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer & 0xFFFFu];
    RWTexture2D<float2> widths = ResourceDescriptorHeap[g_push.instanceBuffer >> 16];
    RWTexture2D<float4> above = ResourceDescriptorHeap[g_push.frameBuffer & 0xFFFFu];
    RWTexture2D<float2> widthsAbove = ResourceDescriptorHeap[g_push.frameBuffer >> 16];
    const int2 last = max(size >> (g_push.instance - 1), 1) - 1;
    float4 light = 0.0;
    float2 width = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        const int2 texel = min(int2(id.xy) * 2 + int2(i & 1, i >> 1), last);
        light += above[texel];
        width += widthsAbove[texel];
    }
    output[id.xy] = light * 0.25;
    widths[id.xy] = width * 0.25;
}

/// Blurs the traced reflections as far as each surface's roughness spreads them, which grows with the ray's length: what
/// touches a floor stays sharp there, and its far end is soft. rgb: the light; a: how sure it is.
///
/// Every pixel gathers from a disc of its own width. A neighbour counts only within its own width too, so a far, blurry
/// reflection doesn't run over a near, sharp one, nor the other way round.
[numthreads(8, 8, 1)]
void csBlurReflections(uint3 id : SV_DispatchThreadID)
{
    const ScreenSpaceConstants constants = screenSpace();
    if (any(id.xy >= uint2(constants.size.xy)))
    {
        return;
    }
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    const Texture2D<float4> traced = ResourceDescriptorHeap[constants.tracedReflections];
    const Texture2D<float2> widths = ResourceDescriptorHeap[constants.reflectionWidths];
    float4 light = traced.Load(int3(id.xy, 0));
    const float2 own = widths.Load(int3(id.xy, 0));
    const float width = own.x > 0.0 ? 1.0 / own.x : 0.0;
    if (width > 1.0)
    {
        float depth;
        float3 normal;
        float roughness;
        polishedAt(constants, int2(id.xy), depth, normal, roughness);
        const float2 pixel = float2(id.xy) + 0.5;
        const float3 position = positionAt(constants, pixel, depth);
        const SamplerState smooth = heapSampler(constants.linearSampler);
        // Only what sameMirror() needs of the neighbours: polishedAt() for each would read twice as many textures.
        const Texture2D<float> depths = ResourceDescriptorHeap[constants.depth];
        const Texture2D<float4> normals = ResourceDescriptorHeap[constants.normal];
        const Texture2D<float4> albedo = ResourceDescriptorHeap[constants.albedo];
        const Texture2D<float4> emissive = ResourceDescriptorHeap[constants.emissive];
        const bool coated = albedo.Load(int3(id.xy, 0)).a < 0.5;
        light = 0.0;
        float weights = 0.0;
        for (uint i = 0; i < c_blurTaps; ++i)
        {
            // A sunflower's seeds, in no rows that would show, but closer together towards the middle: beside a sharp
            // reflection only the nearest few count. Each stands for the area around it, and reads a level as coarse.
            const float share = (float(i) + 0.5) / float(c_blurTaps);
            const float distance = width * share * sqrt(share);
            const float area = 3.0 * c_pi * width * width * share * share / float(c_blurTaps);
            const float level = 0.5 * log2(max(area, 1.0));
            float2 turn;
            sincos(float(i) * 2.39996323, turn.y, turn.x);
            const float2 tap = pixel + turn * distance;
            if (any(tap < 0.0) || any(tap >= constants.size.xy))
            {
                continue;
            }
            const float2 there = widths.SampleLevel(smooth, tap * constants.size.zw, level);
            if (there.y < 0.01)
            {
                continue;
            }
            // Not below a quarter of the disc, where the samples would be too few to blend smoothly.
            const float reach = clamp(there.y / there.x, max(width * 0.25, 1.0), width);
            // Over the reach's area, so near and far things take their share of the disc whatever their widths are.
            const float falloff = distance * distance / (reach * reach);
            const int3 at = int3(tap, 0);
            const float otherDepth = falloff < 3.0 ? depths.Load(at) : 0.0;
            if (otherDepth <= 0.0) // too far to count, or the sky
            {
                continue;
            }
            const float4 stored = normals.Load(at);
            const float3 otherNormal =
                coated ? octahedralDirection(float2(stored.a, emissive.Load(at).a)) : normalize(stored.xyz);
            const float weight = area * exp(-2.0 * falloff) / (reach * reach) *
                                 sameMirror(position, normal, roughness,
                                            positionAt(constants, float2(at.xy) + 0.5, otherDepth), otherNormal);
            light += traced.SampleLevel(smooth, tap * constants.size.zw, level) * weight;
            weights += there.y * weight;
        }
        light = weights > 1e-9 ? light / weights : traced.Load(int3(id.xy, 0));
    }
    output[id.xy] = light.a > 1e-4 ? float4(light.rgb / light.a, min(light.a, 1.0)) : 0.0;
}

/// Keeps the lit picture for the next frame's reflections, before its exposure, with ever blurrier smaller levels.
[numthreads(8, 8, 1)]
void csKeepPicture(uint3 id : SV_DispatchThreadID)
{
    const ScreenSpaceConstants constants = screenSpace();
    const int2 size = int2(constants.size.xy);
    const int2 levelSize = max(size >> g_push.instance, 1);
    if (any(int2(id.xy) >= levelSize))
    {
        return;
    }
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    if (g_push.instance == 0)
    {
        const Texture2D<float4> picture = ResourceDescriptorHeap[g_push.frameBuffer];
        const float3 light = picture.Load(int3(id.xy, 0)).rgb * constants.reflection.z;
        // No brighter than this, or the sun's disc would spread over every rough surface; min and max drop NaNs too.
        output[id.xy] = float4(min(max(light, 0.0), constants.reflection.w), 1.0);
        return;
    }
    RWTexture2D<float4> above = ResourceDescriptorHeap[g_push.frameBuffer];
    const int2 last = max(size >> (g_push.instance - 1), 1) - 1;
    const float weights[4] = {0.125, 0.375, 0.375, 0.125};
    float3 sum = 0.0;
    for (int i = 0; i < 16; ++i)
    {
        const int2 texel = clamp(int2(id.xy) * 2 - 1 + int2(i & 3, i >> 2), int2(0, 0), last);
        sum += above[texel].rgb * weights[i & 3] * weights[i >> 2];
    }
    output[id.xy] = float4(sum, 1.0);
}

/// Copies the picture drawn so far for glass to show (GpuSceneGlass.cpp), as it is: exposed, and as bright as it gets.
/// Alpha is the depth, so glass can tell what's in front of it. The smaller levels are blurrier, for frosted glass.
/// Heap indices: instanceBuffer: the level written; frameBuffer: the picture, or the level before; userData: the depth.
[numthreads(8, 8, 1)]
void csPictureBehind(uint3 id : SV_DispatchThreadID)
{
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    int2 size;
    output.GetDimensions(size.x, size.y);
    if (any(int2(id.xy) >= size))
    {
        return;
    }
    if (g_push.instance == 0)
    {
        const Texture2D<float4> picture = ResourceDescriptorHeap[g_push.frameBuffer];
        const Texture2D<float> depth = ResourceDescriptorHeap[g_push.userData];
        // Within what the format holds; min and max drop NaNs too.
        output[id.xy] = float4(min(max(picture.Load(int3(id.xy, 0)).rgb, 0.0), 65000.0), depth.Load(int3(id.xy, 0)));
        return;
    }
    RWTexture2D<float4> above = ResourceDescriptorHeap[g_push.frameBuffer];
    int2 last;
    above.GetDimensions(last.x, last.y);
    last -= 1;
    const float weights[4] = {0.125, 0.375, 0.375, 0.125};
    float4 sum = 0.0;
    for (int i = 0; i < 16; ++i)
    {
        const int2 texel = clamp(int2(id.xy) * 2 - 1 + int2(i & 3, i >> 2), int2(0, 0), last);
        sum += above[texel] * weights[i & 3] * weights[i >> 2];
    }
    output[id.xy] = sum;
}
