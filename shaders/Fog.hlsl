/// Fog and light shafts (docs/wiki/Fog.md).
///
/// The space in front of the camera is cut into cells: a coarse picture's worth across, 64 slices deep, thicker the
/// farther they are. csScatter works out how much light the fog in each cell sends towards the camera; csIntegrate adds
/// the cells up from the camera outwards; psFog puts the result over the picture (Wronski 2014, Hillaire 2015). The
/// slices lie side by side in a flat texture, 8 by 8.
///
/// g_push.frameBuffer: the frame's FrameConstants; g_push.userData: heap index of the FogConstants;
/// g_push.instanceBuffer: writable heap index of the output.

#include "Fog.hlsli"

/// How far away the empty sky counts as, in metres.
static const float c_fogSkyDepth = 100000.0;

/// The share of a new frame in the running average: about the last 20 frames count.
static const float c_fogNewest = 0.1;

/// Whether the sun reaches a point in the air: one look at the shadow map; the grid and the average over frames smooth
/// it.
float airSunShadow(FrameConstants frame, float3 position)
{
    if (frame.shadowBuffer == 0)
    {
        return 1.0;
    }
    const ShadowConstants shadows = loadElement<ShadowConstants>(frame.shadowBuffer, 0);
    const uint index = shadowCascadeIndex(frame, shadows, position);
    if (index >= shadows.count)
    {
        return 1.0;
    }
    const ShadowCascadeData cascade = shadows.cascades[index];
    const float4 clip = mul(float4(position, 1.0), MEOW2_ROWS(cascade, viewProjection));
    const float2 uv = float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0))
    {
        return 1.0;
    }
    const Texture2D<float> map = ResourceDescriptorHeap[NonUniformResourceIndex(cascade.depthTexture)];
    const float size = float(shadows.resolution);
    return clip.z + shadows.depthBias >= map.Load(int3(min(uv * size, size - 1.0), 0)) ? 1.0 : 0.0;
}

/// The same for a lamp; `d` is the point relative to it.
float airLightShadow(FrameConstants frame, LightData light, float3 d)
{
    if (light.shadow.x < 0.0)
    {
        return 1.0;
    }
    const LightShadowHeader header = loadElement<LightShadowHeader>(frame.lightShadows, 0);
    const Texture2D<float> atlas = ResourceDescriptorHeap[header.atlas];
    const LightShadowPoint p = lightShadowProject(frame, light, d);
    const float2 texel = clamp(floor(p.texel), p.tile.xy, p.tile.xy + p.tile.z - 1.0);
    return atlas.Load(int3(texel, 0)) * p.depth * (1.0 - p.tile.w) > light.shadow.w ? 0.0 : 1.0;
}

/// The light of the lamps around a point that goes on towards the camera. `size`: how large the cell is.
float3 airLamps(FrameConstants frame, FogConstants fog, float2 uv, float3 position, float3 along, float size)
{
    float3 sum = 0.0;
    if (frame.lightCount == 0)
    {
        return sum;
    }
    const uint2 pixel = uint2(min(uv * frame.viewport.xy, frame.viewport.xy - 1.0));
    const uint range = lightBinRange(frame, position);
    const uint first = range & 0xFFFF;
    const uint last = range >> 16;
    const ByteAddressBuffer lights = heapBuffer(frame.lightBuffer);
    for (uint word = first / 32; first <= last && word <= last / 32; ++word)
    {
        uint mask = lightMask(frame, pixel, word, first, last);
        while (mask != 0)
        {
            const uint index = word * 32 + firstbitlow(mask);
            mask &= mask - 1;
            const float strength = lights.Load<float>(MEOW2_LIGHT_FOG_OFFSET + index * 4);
            if (strength <= 0.0)
            {
                continue;
            }
            const LightData light = lights.Load<LightData>(index * sizeof(LightData));
            const float3 d = position - light.position.xyz;
            const float distance2 = dot(d, d);
            if (distance2 >= light.position.w * light.position.w)
            {
                continue;
            }
            const float3 toLight = -d / sqrt(max(distance2, 1e-8));
            // A cell around the lamp has no single distance to it: no nearer than half its size.
            float lit = lightFalloff(max(distance2, size * size * 0.25), light.position.w);
            if (light.direction.w > -1.5)
            {
                const float cone = saturate((dot(-toLight, light.direction.xyz) - light.direction.w) * light.bounds.w);
                lit *= cone * cone;
            }
            if (lit > 0.0)
            {
                sum += light.color.rgb * (lit * strength * fogPhase(fog.glow.w, dot(along, toLight)) *
                                          airLightShadow(frame, light, d));
            }
        }
    }
    return sum;
}

/// How far away (view depth) what's seen at a place on the screen is; its nearer side, so that shadows still count there.
float fogSurfaceDepth(FogConstants fog, FrameConstants frame, float2 uv)
{
    const Texture2D<float> depthTexture = ResourceDescriptorHeap[fog.sceneDepth];
    float2 size;
    depthTexture.GetDimensions(size.x, size.y);
    const uint2 pixel = uint2(min(uv * size, size - 1.0));
    const float stored = depthTexture.Load(int3(pixel, 0));
    if (stored <= 0.0)
    {
        return c_fogSkyDepth;
    }
    const float3 position = positionFromDepth(pixel, size, stored, MEOW2_ROWS(frame, inverseViewProjection));
    return mul(float4(position, 1.0), MEOW2_ROWS(frame, view)).z * 0.99;
}

/// The light each cell sends towards the camera per metre (rgb) and how much it holds back per metre (a), averaged
/// with the last frames'.
[numthreads(8, 8, 1)]
void csScatter(uint3 id : SV_DispatchThreadID)
{
    const FogConstants fog = loadElement<FogConstants>(g_push.userData, 0);
    const uint2 grid = uint2(fog.gridWidth, fog.gridHeight);
    const uint2 tile = id.xy / grid;
    if (any(tile >= MEOW2_FOG_TILES))
    {
        return;
    }
    const FrameConstants frame = frameConstants();
    const float gridFar = fog.origin.w;
    const uint slice = tile.y * MEOW2_FOG_TILES + tile.x;
    const float2 uv = (float2(id.xy - tile * grid) + 0.5) / float2(grid);
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float near = fogSliceDepth(gridFar, float(slice) / float(MEOW2_FOG_SLICES));
    const float far = fogSliceDepth(gridFar, float(slice + 1) / float(MEOW2_FOG_SLICES));
    // Somewhere else in the cell each frame, so the average knows all of it.
    float depth = lerp(near, far, fog.shape.w);
    // Not behind what's seen there: the sun outside would show as stripes on the inside of a wall. The cells just behind
    // it are read too, by the pixels around; what's farther back may be seen past an edge and keeps its own light.
    const float surface = fogSurfaceDepth(fog, frame, uv);
    if (depth > surface)
    {
        depth = max(surface, depth - 2.0 * (far - near));
    }
    const float3 relative = fogPoint(fog, ndc, depth);
    const float3 position = relative + frame.cameraPosition.xyz;
    const float3 along = normalize(fogPoint(fog, ndc, depth + 1.0) - relative);

    const float density = fogDensityAt(fog, position.y);
    float3 light = sunlight(frame) * (fogPhase(fog.glow.w, dot(along, frame.sunDirection.xyz)) *
                                      airSunShadow(frame, position));
    float3 around = fogSkylight(frame);
    if (frame.probes != 0)
    {
        const ProbeLight probes =
            probeLight(loadElement<ProbeConstants>(frame.probes, 0), position, -along, -along, -along);
        around = around * (1.0 - probes.amount) + probes.diffuse;
    }
    light += around;
    light += airLamps(frame, fog, uv, position, along, far - near);
    float4 result = float4((fog.color.rgb * light + fog.glow.rgb) * density, density);

    if (fog.history != 0)
    {
        const float3 middle = fogPoint(fog, ndc, lerp(near, far, 0.5)) + frame.cameraPosition.xyz - fog.previousCamera.xyz;
        const float4 before = mul(float4(middle, 1.0), MEOW2_ROWS(fog, previous));
        const float beforeDepth = dot(middle, fog.previousForward.xyz);
        const float2 beforeNdc = before.xy / max(before.w, 1e-6);
        if (beforeDepth > 0.0 && beforeDepth < gridFar && all(abs(beforeNdc) <= 1.0))
        {
            const float4 history = fogGrid(fog, fog.history, float2(beforeNdc.x * 0.5 + 0.5, 0.5 - beforeNdc.y * 0.5),
                                           fogSliceShare(gridFar, beforeDepth) * float(MEOW2_FOG_SLICES) - 0.5);
            result = lerp(history, result, c_fogNewest);
        }
    }
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    output[id.xy] = min(result, 60000.0); // what a half float holds
}

/// Sums the cells of a column, from the camera outwards: the light so far, and the share of what's behind that's left.
[numthreads(8, 8, 1)]
void csIntegrate(uint3 id : SV_DispatchThreadID)
{
    const FogConstants fog = loadElement<FogConstants>(g_push.userData, 0);
    const uint2 grid = uint2(fog.gridWidth, fog.gridHeight);
    if (any(id.xy >= grid))
    {
        return;
    }
    const Texture2D<float4> scattering = ResourceDescriptorHeap[fog.scattering];
    RWTexture2D<float4> output = ResourceDescriptorHeap[g_push.instanceBuffer];
    const float2 uv = (float2(id.xy) + 0.5) / float2(grid);
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float perDepth = length(fogPoint(fog, ndc, 1.0) - fogPoint(fog, ndc, 0.0)); // metres per metre of view depth
    float3 light = 0.0;
    float through = 1.0;
    float near = 0.0;
    for (uint slice = 0; slice < MEOW2_FOG_SLICES; ++slice)
    {
        const uint2 at = uint2(slice % MEOW2_FOG_TILES, slice / MEOW2_FOG_TILES) * grid + id.xy;
        const float far = fogSliceDepth(fog.origin.w, float(slice + 1) / float(MEOW2_FOG_SLICES));
        const float4 cell = scattering.Load(int3(at, 0));
        const float left = exp(-cell.a * (far - near) * perDepth);
        // The cell dims its own light too: exact for a cell that's the same throughout (Hillaire 2015).
        light += cell.rgb * ((1.0 - left) / max(cell.a, 1e-6) * through);
        through *= left;
        output[at] = float4(light, through);
        near = far;
    }
}

struct FullscreenOutput
{
    float4 position : SV_Position;
};

/// One triangle that covers the target.
FullscreenOutput vsFullscreen(uint vertexId : SV_VertexID)
{
    FullscreenOutput output;
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    output.position = float4(corner * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

/// Puts the fog in front of the picture; blended over it, so alpha is what the fog hides.
#if MULTISAMPLED
float4 psFog(FullscreenOutput input, uint sampleIndex : SV_SampleIndex) : SV_Target
#else
float4 psFog(FullscreenOutput input) : SV_Target
#endif
{
    const FogConstants fog = loadElement<FogConstants>(g_push.userData, 0);
    const FrameConstants frame = frameConstants();
    float2 size; // not the frame's viewport, which not every caller fills in
#if MULTISAMPLED
    const Texture2DMS<float> depthTexture = ResourceDescriptorHeap[g_push.instanceBuffer];
    float samples;
    depthTexture.GetDimensions(size.x, size.y, samples);
    const float stored = depthTexture.Load(int2(input.position.xy), sampleIndex);
#else
    const Texture2D<float> depthTexture = ResourceDescriptorHeap[g_push.instanceBuffer];
    depthTexture.GetDimensions(size.x, size.y);
    const float stored = depthTexture.Load(int3(input.position.xy, 0));
#endif
    const float2 ndc = float2(input.position.x / size.x * 2.0 - 1.0, 1.0 - input.position.y / size.y * 2.0);
    float share = 1.0;
    float depth = c_fogSkyDepth;
    if (stored > 0.0)
    {
        const float3 position =
            positionFromDepth(uint2(input.position.xy), size, stored, MEOW2_ROWS(frame, inverseViewProjection));
        depth = mul(float4(position, 1.0), MEOW2_ROWS(frame, view)).z;
    }
    else
    {
        share = fog.shape.z;
    }
    const FogSeen seen = fogTowards(fog, frame, ndc, depth);
    const float hidden = 1.0 - seen.through;
    if (hidden * share < 1e-5)
    {
        discard;
    }
    return float4(seen.light * (frame.sunColor.w / hidden), hidden * share);
}
