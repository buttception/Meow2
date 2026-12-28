// The light probes (GpuSceneProbes.cpp): bounced light for 3D scenes. Probes.hlsli has how surfaces read them.
//
// 1. csTrace sends ProbeConstants::rayCount rays from every probe and works out the light that comes back along each: what the
//    sun and the lamps shine on the surface it hits, what that surface glows with, and what it got from the probes at
//    their last update. So light goes one bounce further with every update.
// 2. csBlendLight and csBlendDistance mix the rays into the probe's textures, a direction per texel.
// 3. csUpdate moves probes out of walls and notes which can't be used.
//
// SOFTWARE_TRACE 1 traces through the scene as voxels (Voxels.hlsli), for GPUs without ray tracing; 0 with ray queries.
// csVoxelClear, csVoxelize and csVoxelDistance build a voxel level (GpuSceneVoxels.cpp).
//
// Each pass handles one cascade per dispatch. g_push.frameBuffer: the view's FrameConstants; g_push.userData: its
// ProbeConstants; g_push.instance: the cascade; g_push.instanceBuffer: which part of the ray buffer is the cascade's.
#include "Lighting.hlsli"
#include "Vertices.hlsli"
#include "Voxels.hlsli"

#ifndef SOFTWARE_TRACE
#define SOFTWARE_TRACE 0
#endif

/// What the ray buffer holds for each ray: the light as three half floats, the distance as the fourth (negative when it
/// hit a surface from behind).
static const uint c_rayBytes = 8;
/// The distance kept for a ray that hits nothing.
static const float c_farAway = 1000.0;
/// An idle probe takes part in one update out of this many.
static const uint c_idleEvery = 8;

ProbeConstants loadProbes()
{
    return loadElement<ProbeConstants>(g_push.userData, 0);
}

/// The slot of the `index`th probe of a cascade.
uint3 slotOf(uint index)
{
    return uint3(index % MEOW2_PROBES_X, index / (MEOW2_PROBES_X * MEOW2_PROBES_Z),
                 (index / MEOW2_PROBES_X) % MEOW2_PROBES_Z);
}

/// The cell whose probe a slot holds, for a grid with this lowest cell.
int3 cellOf(uint3 slot, int3 origin)
{
    return origin + int3(probeSlot(int3(slot) - origin));
}

/// A probe as it was left, or a fresh one when its slot last held another cell's.
ProbeState keptOrFresh(ProbeState state, int3 cell)
{
    if ((state.flags & MEOW2_PROBE_TRACED) == 0 || !probeIsFor(state, cell))
    {
        state = (ProbeState)0;
        state.cellX = asuint(cell.x);
        state.cellY = asuint(cell.y);
        state.cellZ = asuint(cell.z);
    }
    return state;
}

ProbeState loadProbe(ProbeConstants probes, uint cascade, uint3 slot, int3 cell)
{
    return keptOrFresh(loadElement<ProbeState>(probes.states, probeIndex(cascade, slot)), cell);
}

/// Whether a probe sits this update out: one that no surface is near enough to read is traced only now and then, to
/// notice when something comes near. Every pass of an update asks, so they agree.
bool resting(ProbeState state, uint probe, uint update)
{
    return (state.flags & MEOW2_PROBE_IDLE) != 0 && (probe + update) % c_idleEvery != 0;
}

/// PCG: the next random number of a sequence.
uint nextRandom(inout uint seed)
{
    seed = seed * 747796405u + 2891336453u;
    const uint word = ((seed >> ((seed >> 28) + 4)) ^ seed) * 277803737u;
    return (word >> 22) ^ word;
}

/// The next one in 0..1.
float nextUnit(inout uint seed)
{
    return float(nextRandom(seed) >> 8) / 16777216.0;
}

/// A ray's direction: points spread evenly over the sphere (a Fibonacci spiral), moved a little every update, so the
/// rays cover everything between them in time.
float3 rayDirection(uint ray, uint probe, uint update, uint count)
{
    const ProbeConstants probes = loadProbes();
    // Each update shifts the spiral along itself and turns it about its axis by steps of two irrational numbers (the R2
    // sequence), so successive updates fill the gaps between each other's rays: the average over many updates is much
    // less noisy than with a random turn each time, at no cost.
    const float shift = frac(float(update) * 0.7548776662);
    const float spin = frac(float(update) * 0.5698402910) * 2.0 * c_pi;
    const float y = 1.0 - (float(ray) + shift) * 2.0 / float(count);
    const float around = float(ray) * 2.39996323 + spin;
    const float across = sqrt(saturate(1.0 - y * y));
    const float3 direction = float3(cos(around) * across, y, sin(around) * across);
    // Each probe's own random rotation as a quaternion (Shoemake 1992), the same every update, so neighbours don't send
    // rays the same ways.
    uint seed = probe * 3u + 1u;
    const float a = nextUnit(seed);
    const float b = nextUnit(seed) * 2.0 * c_pi;
    const float c = nextUnit(seed) * 2.0 * c_pi;
    const float4 turn = float4(sqrt(1.0 - a) * sin(b), sqrt(1.0 - a) * cos(b), sqrt(a) * sin(c), sqrt(a) * cos(c));
    return direction + 2.0 * cross(turn.xyz, cross(turn.xyz, direction) + turn.w * direction);
}

/// Where a ray's result goes: the buffer holds the rays of the frame's grids, `count` per probe.
uint rayOffset(uint probe, uint ray, uint count)
{
    return ((g_push.instanceBuffer * MEOW2_PROBES_PER_CASCADE + probe) * count + ray) * c_rayBytes;
}

/// What a ray found, however it was traced.
struct SceneHit
{
    bool found;      ///< A surface.
    float distance;  ///< How far along the ray.
    bool behind;     ///< Hit from behind: the ray started inside something solid (never for double-sided surfaces).
    bool exact;      ///< The distance and normal are the surface's own, not a voxel's guess.
    float3 normal;   ///< Facing where the ray came from.
    float3 color;    ///< Its base colour: what it passes on of the light that falls on it.
    float3 emissive; ///< What it glows with.
};

#if SOFTWARE_TRACE

/// The first surface along a ray, through the voxels.
SceneHit castRay(FrameConstants frame, ProbeConstants probes, float3 origin, float3 direction, float reach)
{
    const VoxelHit voxel = marchVoxels(probes, origin, direction, reach, false);
    SceneHit hit;
    hit.found = voxel.found;
    hit.distance = voxel.distance;
    hit.behind = voxel.behind;
    hit.exact = voxel.exact;
    hit.normal = voxel.normal;
    hit.color = min(voxel.color, 0.95); // some light is always lost, or it would add up without end
    hit.emissive = voxel.glow;
    return hit;
}

/// Whether nothing is in the way.
bool clearPath(FrameConstants frame, ProbeConstants probes, float3 origin, float3 direction, float reach)
{
    return !marchVoxels(probes, origin, direction, reach, true).found;
}

/// How far off a surface a shadow ray starts: more than the rounding of a face's plane (a 64th of a voxel).
float shadowOffset(FrameConstants frame, ProbeConstants probes, float3 position)
{
    const uint level = voxelLevelAt(probes, position, 0);
    return level < MEOW2_PROBE_CASCADES ? probes.voxelLevels[level].size * 0.1 : 0.01;
}

#else

/// What a ray reached.
struct RayHit
{
    bool found;          ///< Anything at all.
    float distance;      ///< How far away.
    uint instance;       ///< The instance's slot.
    uint primitive;      ///< Its triangle.
    float2 barycentrics; ///< Where on it.
};

/// The nearest surface along a ray; with RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, whichever is found first.
RayHit traceRay(FrameConstants frame, ProbeConstants probes, float3 origin, float3 direction, float reach, uint flags)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = reach;
    const RaytracingAccelerationStructure scene = ResourceDescriptorHeap[probes.scene];
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(scene, flags, 0xFF, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            alphaSolid(frame, probes.meshBuffer, query.CandidateInstanceID(), query.CandidatePrimitiveIndex(),
                       query.CandidateTriangleBarycentrics()))
        {
            query.CommitNonOpaqueTriangleHit();
        }
    }
    RayHit hit = (RayHit)0;
    hit.found = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    if (hit.found)
    {
        hit.distance = query.CommittedRayT();
        hit.instance = query.CommittedInstanceID();
        hit.primitive = query.CommittedPrimitiveIndex();
        hit.barycentrics = query.CommittedTriangleBarycentrics();
    }
    return hit;
}

/// Whether nothing is in the way.
bool clearPath(FrameConstants frame, ProbeConstants probes, float3 origin, float3 direction, float reach)
{
    return !traceRay(frame, probes, origin, direction, reach, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH).found;
}

/// How far off a surface a shadow ray starts.
float shadowOffset(FrameConstants frame, ProbeConstants probes, float3 position)
{
    return 0.002 + 0.0005 * length(position - frame.cameraPosition.xyz);
}

/// A surface where a ray hit it.
struct HitSurface
{
    float3 normal;   ///< Facing where the ray came from.
    float3 color;    ///< Its base colour: what it passes on of the light that falls on it.
    float3 emissive; ///< What it glows with.
    bool behind;     ///< Hit from behind: the ray started inside something solid (never for double-sided surfaces).
};

HitSurface hitSurface(FrameConstants frame, ProbeConstants probes, RayHit hit, float3 direction)
{
    const InstanceInfo info = loadElement<InstanceInfo>(frame.instanceInfoBuffer, hit.instance);
    const InstanceTransform transform = loadElement<InstanceTransform>(probes.transformBuffer, hit.instance);
    const MeshDraw mesh = loadElement<MeshDraw>(probes.meshBuffer, info.mesh);
    const float3 weights = float3(1.0 - hit.barycentrics.x - hit.barycentrics.y, hit.barycentrics);
    float3 local = 0.0;
    float2 uv = 0.0;
    float4 color = 0.0;
    for (uint corner = 0; corner < 3; ++corner)
    {
        const PackedVertex vertex = hitVertex(mesh, hit.primitive, corner);
        local += weights[corner] * unpackOctahedral(vertex.normal);
        uv += weights[corner] * unpackUv(vertex);
        color += weights[corner] * unpackColor(vertex);
    }
    // Through the inverse transpose, as worldNormal() in GpuDriven.hlsl: the local axes in world space are the columns
    // of the three rows kept.
    const float3 a = float3(transform.world0.x, transform.world1.x, transform.world2.x);
    const float3 b = float3(transform.world0.y, transform.world1.y, transform.world2.y);
    const float3 c = float3(transform.world0.z, transform.world1.z, transform.world2.z);
    const float side = (info.flags & MEOW2_INSTANCE_MIRRORED) != 0 ? -1.0 : 1.0;

    HitSurface surface;
    surface.normal = normalize(side * (local.x * cross(b, c) + local.y * cross(c, a) + local.z * cross(a, b)));
    surface.emissive = 0.0;
    bool doubleSided = false;
    if (info.material < frame.materialCount)
    {
        const MaterialData material = loadElement<MaterialData>(frame.materialBuffer, info.material);
        doubleSided = (material.flags & MEOW2_MATERIAL_DOUBLE_SIDED) != 0;
        // A ray stands for a wide cone: a blurry level of the texture is both quicker and less noisy.
        float lod = 0.0;
        if (material.baseColorTexture != 0)
        {
            const Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(material.baseColorTexture)];
            uint width;
            uint height;
            uint levels;
            image.GetDimensions(0, width, height, levels);
            lod = max(float(levels) - 5.0, 0.0); // 16 texels across
        }
        float3 missing = 0.0; // what a missing texture glows with
        color *= material.baseColorFactor *
                 sampleHit(material.baseColorTexture, material.baseColorSampler,
                           transformUv(material.baseColorUv0, material.baseColorUv1, uv), lod);
        if ((material.flags & MEOW2_MATERIAL_MISSING_TEXTURE) != 0)
        {
            float3 position = 0.0;
            for (uint i = 0; i < 3; ++i)
            {
                position += weights[i] * unpackPosition(hitVertex(mesh, hit.primitive, i), mesh);
            }
            const float4 at = float4(position, 1.0);
            color.rgb = missingTexture(
                transform, mesh, float3(dot(transform.world0, at), dot(transform.world1, at), dot(transform.world2, at)),
                0.0, 0.0);
            missing = color.rgb;
        }
        if (material.glow != 0)
        {
            // The lines' average: rays are too few to hit thin ones evenly. The outline depends on who looks, so it lights
            // nothing.
            const MaterialGlow lines = heapBuffer(frame.materialBuffer).Load<MaterialGlow>(material.glow);
            missing += lines.grid.rgb * lines.gridShare;
        }
        surface.emissive = material.emissiveFactor.rgb *
                           sampleHit(material.emissiveTexture, material.emissiveSampler,
                                     transformUv(material.emissiveUv0, material.emissiveUv1, uv), 2.0).rgb +
                           missing;
    }
    else
    {
        const uint hash = info.material * 2654435761u; // the colour psMain makes up
        color.rgb = float3(hash & 255, (hash >> 8) & 255, (hash >> 16) & 255) / 255.0;
    }
    surface.color = min(color.rgb, 0.95); // some light is always lost, or it would add up without end
    const bool away = dot(surface.normal, direction) > 0.0;
    surface.behind = away && !doubleSided;
    surface.normal = away ? -surface.normal : surface.normal;
    return surface;
}

/// The first surface along a ray, through the ray-tracing structure.
SceneHit castRay(FrameConstants frame, ProbeConstants probes, float3 origin, float3 direction, float reach)
{
    const RayHit ray = traceRay(frame, probes, origin, direction, reach, RAY_FLAG_NONE);
    SceneHit hit = (SceneHit)0;
    hit.found = ray.found;
    if (ray.found)
    {
        const HitSurface surface = hitSurface(frame, probes, ray, direction);
        hit.distance = ray.distance;
        hit.behind = surface.behind;
        hit.exact = true;
        hit.normal = surface.normal;
        hit.color = surface.color;
        hit.emissive = surface.emissive;
    }
    return hit;
}

#endif

/// The light of one lamp on a surface, without shadows.
float3 lampLight(LightData light, float3 position, float3 normal, out float3 toLamp)
{
    toLamp = light.position.xyz - position;
    const float distance2 = dot(toLamp, toLamp);
    const float3 direction = toLamp / sqrt(max(distance2, 1e-8));
    float brightness = lightFalloff(distance2, light.position.w) * saturate(dot(normal, direction));
    if (light.direction.w > -1.5)
    {
        const float cone = saturate((dot(-direction, light.direction.xyz) - light.direction.w) * light.bounds.w);
        brightness *= cone * cone;
    }
    return light.color.rgb * brightness;
}

/// The light on a surface from the sun and the lamps. Of the lamps one is picked at random, the brighter ones more often,
/// and stands for them all (weighted to come out right on average), so many lamps cost one shadow ray.
float3 directLight(FrameConstants frame, ProbeConstants probes, float3 position, float3 normal, inout uint seed)
{
    const float3 origin = position + normal * shadowOffset(frame, probes, position);
    float3 light = 0.0;
    const float3 toSun = frame.sunDirection.xyz;
    const float facing = dot(normal, toSun);
    if (facing > 0.0 && frame.sunDirection.w > 0.0 && clearPath(frame, probes, origin, toSun, 1e5))
    {
        light += sunlight(frame) * facing;
    }
    float sum = 0.0;
    float3 picked = 0.0;
    float pickedWeight = 0.0;
    float3 pickedPath = 0.0;
    float nearPlane = 0.0;
    bool shadows = false;
    for (uint i = 0; i < probes.lampCount; ++i)
    {
        const LightData lamp = heapBuffer(g_push.userData).Load<LightData>(sizeof(ProbeConstants) + i * sizeof(LightData));
        float3 path;
        const float3 arriving = lampLight(lamp, position, normal, path);
        const float weight = arriving.r + arriving.g + arriving.b;
        if (weight <= 0.0)
        {
            continue;
        }
        sum += weight;
        if (nextUnit(seed) * sum <= weight)
        {
            picked = arriving;
            pickedWeight = weight;
            pickedPath = path;
            nearPlane = lamp.shadow.w;
            shadows = lamp.shadow.x >= 0.0;
        }
    }
    if (pickedWeight > 0.0)
    {
        const float reach = length(pickedPath);
        if (!shadows || clearPath(frame, probes, origin, pickedPath / max(reach, 1e-4), max(reach - nearPlane, 0.0)))
        {
            light += picked * (sum / pickedWeight);
        }
    }
    return light;
}

/// The sky's light from a direction, blurred: a ray stands for a 64th of the sphere.
float3 skyLight(FrameConstants frame, float3 direction)
{
    if (frame.environmentMap == 0)
    {
        return lerp(frame.groundColor.rgb, frame.skyColor.rgb, direction.y * 0.5 + 0.5);
    }
    const Texture2D<float4> environment = ResourceDescriptorHeap[frame.environmentMap];
    return environment.SampleLevel(heapSampler(frame.environmentSampler), octahedralUv(direction),
                                   0.4 * float(frame.environmentLevels - 1)).rgb;
}

/// One thread per ray: the groups of a probe are side by side along y.
[numthreads(MEOW2_PROBE_RAY_GROUP, 1, 1)]
void csTrace(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    const uint ray = group.y * MEOW2_PROBE_RAY_GROUP + thread;
    const FrameConstants frame = frameConstants();
    const ProbeConstants probes = loadProbes();
    const ProbeCascade cascade = probes.cascades[g_push.instance];
    const uint3 slot = slotOf(group.x);
    const int3 cell = cellOf(slot, probeOrigin(cascade));
    const ProbeState state = loadProbe(probes, g_push.instance, slot, cell);
    if (resting(state, group.x, probes.update))
    {
        return;
    }
    const float3 origin = float3(cell) * cascade.spacing + state.offset.xyz;
    const float3 direction = rayDirection(ray, group.x, probes.update, probes.rayCount);
    uint seed = (group.x * MEOW2_PROBE_MAX_RAYS + ray) * 7919u + probes.update * 104729u;

    float3 light;
    float distance = c_farAway;
    const SceneHit surface = castRay(frame, probes, origin, direction, c_farAway);
    if (!surface.found)
    {
        light = skyLight(frame, direction);
    }
    else
    {
        distance = max(surface.distance, 1e-3);
        if (surface.behind)
        {
            light = 0.0;
            distance = -distance;
        }
        else
        {
            const float3 position = origin + direction * surface.distance;
            const ProbeLight before = probeLight(probes, position, surface.normal, -direction, surface.normal);
            // Past the last grid, the sky's light, as for surfaces on screen. Inside it, what the probes don't know (yet)
            // counts as dark: light that isn't there would go on bouncing between a closed room's walls for seconds.
            const ProbeCascade last = probes.cascades[MEOW2_PROBE_CASCADES - 1];
            const float3 place = position / last.spacing - float3(probeOrigin(last));
            const bool covered = all(place > 0.0) && all(place < float3(c_probeCounts - 1));
            const float3 sky = covered ? 0.0 : skyDiffuseTowards(frame, surface.normal) * (1.0 - before.amount);
            const float3 around = before.diffuse + sky;
            // The strength scales light once, where it comes from; what's handed on again already has it.
            light = (surface.color / c_pi * directLight(frame, probes, position, surface.normal, seed) + surface.emissive) *
                        probes.strength +
                    surface.color * around;
        }
    }
    light = min(light, 60000.0); // half floats
    RWByteAddressBuffer rays = ResourceDescriptorHeap[probes.raysStorage];
    rays.Store2(rayOffset(group.x, ray, probes.rayCount), uint2(f32tof16(light.r) | (f32tof16(light.g) << 16),
                                               f32tof16(light.b) | (f32tof16(distance) << 16)));
}

// The rays of the probe a group blends: light and distance, and the direction.
groupshared float4 g_rayLight[MEOW2_PROBE_MAX_RAYS];
groupshared float3 g_rayDirection[MEOW2_PROBE_MAX_RAYS];


/// A ray's result.
float4 loadRay(ProbeConstants probes, uint probe, uint ray)
{
    const uint2 halves = heapBuffer(probes.rays).Load2(rayOffset(probe, ray, probes.rayCount));
    return float4(f16tof32(halves.x & 0xFFFF), f16tof32(halves.x >> 16), f16tof32(halves.y & 0xFFFF),
                  f16tof32(halves.y >> 16));
}

/// Loads the rays of a probe into g_rayLight and g_rayDirection, `threads` at a time.
void loadRays(ProbeConstants probes, uint probe, uint thread, uint threads)
{
    for (uint ray = thread; ray < probes.rayCount; ray += threads)
    {
        g_rayLight[ray] = loadRay(probes, probe, ray);
        g_rayDirection[ray] = rayDirection(ray, probe, probes.update, probes.rayCount);
    }
    GroupMemoryBarrierWithGroupSync();
}

/// The direction a texel of a tile stands for. The border repeats the texels linear filtering needs past the edge: on
/// the octahedral map, going over an edge comes back in on the same edge, mirrored about its middle.
float3 texelDirection(uint2 texel, int size)
{
    int2 at = int2(texel) - 1;
    if (at.x < 0 || at.x >= size)
    {
        at = int2(clamp(at.x, 0, size - 1), size - 1 - at.y);
    }
    if (at.y < 0 || at.y >= size)
    {
        at = int2(size - 1 - at.x, clamp(at.y, 0, size - 1));
    }
    return octahedralDirection((float2(at) + 0.5) / float(size));
}

/// How much a probe's new rays count: at first all, then less and less down to `newest`. After a change around it,
/// up to half again, less with every update.
float newShare(ProbeState state, float newest)
{
    const float boost = float(state.flags >> MEOW2_PROBE_BOOST_SHIFT) / float(MEOW2_PROBE_BOOST);
    return max(max(1.0 / (state.offset.w + 1.0), newest), 0.5 * boost);
}

/// The probe a group of a blending pass works on.
uint probeOfGroup(uint2 group)
{
    return group.y * (MEOW2_PROBES_X * MEOW2_PROBES_Z) + group.x;
}

/// The light arriving, per direction: the rays' average weighted by the cosine, so it's what falls on a surface facing
/// that way, over pi. One group per probe.
[numthreads(MEOW2_PROBE_LIGHT_SIZE + 2, MEOW2_PROBE_LIGHT_SIZE + 2, 1)]
void csBlendLight(uint3 group : SV_GroupID, uint3 texel : SV_GroupThreadID, uint thread : SV_GroupIndex)
{
    const ProbeConstants probes = loadProbes();
    const uint probe = probeOfGroup(group.xy);
    const uint3 slot = slotOf(probe);
    const ProbeState state =
        loadProbe(probes, g_push.instance, slot, cellOf(slot, probeOrigin(probes.cascades[g_push.instance])));
    if (resting(state, probe, probes.update)) // the same for the whole group
    {
        return;
    }
    loadRays(probes, probe, thread, (MEOW2_PROBE_LIGHT_SIZE + 2) * (MEOW2_PROBE_LIGHT_SIZE + 2));
    const float3 direction = texelDirection(texel.xy, MEOW2_PROBE_LIGHT_SIZE);
    float3 sum = 0.0;
    float weights = 0.0;
    for (uint i = 0; i < probes.rayCount; ++i)
    {
        const float weight = dot(direction, g_rayDirection[i]);
        if (weight > 0.0 && g_rayLight[i].w > 0.0) // not what's hit from behind: nothing is seen from in there
        {
            sum += g_rayLight[i].rgb * weight;
            weights += weight;
        }
    }
    RWTexture2D<float4> output = ResourceDescriptorHeap[probes.lightStorage];
    const uint2 at = probeTile(g_push.instance, slot) * (MEOW2_PROBE_LIGHT_SIZE + 2) + texel.xy;
    const float3 now = sum / max(weights, 1e-4);
    const float share = newShare(state, probes.newest);
    output[at] = float4(share >= 1.0 ? now : lerp(output[at].rgb, now, share), 1.0);
}

/// The distance to what's in each direction, and its square: how far the probe can be trusted to see. One group per
/// probe.
[numthreads(MEOW2_PROBE_DISTANCE_SIZE + 2, MEOW2_PROBE_DISTANCE_SIZE + 2, 1)]
void csBlendDistance(uint3 group : SV_GroupID, uint3 texel : SV_GroupThreadID, uint thread : SV_GroupIndex)
{
    const ProbeConstants probes = loadProbes();
    const uint probe = probeOfGroup(group.xy);
    const ProbeCascade cascade = probes.cascades[g_push.instance];
    const uint3 slot = slotOf(probe);
    const ProbeState state = loadProbe(probes, g_push.instance, slot, cellOf(slot, probeOrigin(cascade)));
    if (resting(state, probe, probes.update)) // the same for the whole group
    {
        return;
    }
    loadRays(probes, probe, thread, (MEOW2_PROBE_DISTANCE_SIZE + 2) * (MEOW2_PROBE_DISTANCE_SIZE + 2));
    const float3 direction = texelDirection(texel.xy, MEOW2_PROBE_DISTANCE_SIZE);
    const float farthest = cascade.spacing * 2.0; // nothing that asks is farther away
    float2 sum = 0.0;
    float weights = 0.0;
    for (uint i = 0; i < probes.rayCount; ++i)
    {
        const float weight = pow(max(dot(direction, g_rayDirection[i]), 1e-4), 50.0);
        // From behind: the probe is in a wall, so it sees nearly nothing.
        const float signedDistance = g_rayLight[i].w;
        const float distance = min(signedDistance < 0.0 ? -signedDistance * 0.2 : signedDistance, farthest);
        sum += float2(distance, distance * distance) * weight;
        weights += weight;
    }
    RWTexture2D<float2> output = ResourceDescriptorHeap[probes.distanceStorage];
    const uint2 at = probeTile(g_push.instance, slot) * (MEOW2_PROBE_DISTANCE_SIZE + 2) + texel.xy;
    const float share = newShare(state, probes.newest);
    const float2 now = sum / max(weights, 1e-6);
    output[at] = share >= 1.0 ? now : lerp(output[at], now, share);
}

/// Where a probe stands and whether it can be used. One thread per probe.
[numthreads(64, 1, 1)]
void csUpdate(uint3 id : SV_DispatchThreadID)
{
    const uint probe = id.x;
    if (probe >= MEOW2_PROBES_PER_CASCADE)
    {
        return;
    }
    const ProbeConstants probes = loadProbes();
    const ProbeCascade cascade = probes.cascades[g_push.instance];
    const uint3 slot = slotOf(probe);
    RWByteAddressBuffer states = ResourceDescriptorHeap[probes.statesStorage];
    const uint at = probeIndex(g_push.instance, slot) * sizeof(ProbeState);
    ProbeState state = keptOrFresh(states.Load<ProbeState>(at), cellOf(slot, probeOrigin(cascade)));
    if (resting(state, probe, probes.update))
    {
        return;
    }
    const bool wasIdle = (state.flags & MEOW2_PROBE_IDLE) != 0;
    uint boost = state.flags >> MEOW2_PROBE_BOOST_SHIFT;
    boost -= min(boost, 1u); // this update had one

    uint behind = 0;
    float wayOut = 1e6; // the nearest surface seen from behind
    float3 wayOutDirection = 0.0;
    float nearest = 1e6; // the nearest one in front
    float3 nearestDirection = 0.0;
    // The directions with nothing solid right ahead, for a probe exactly on a surface. A ray that starts on a surface may
    // or may not hit it at once (triangles don't count there, voxels do), so what's hit at once isn't in the way.
    const float atOnce = 0.01 * cascade.spacing;
    float3 open = 0.0;
    uint openCount = 0;
    uint i;
    for (i = 0; i < probes.rayCount; ++i)
    {
        const float distance = loadRay(probes, probe, i).w;
        const float3 direction = rayDirection(i, probe, probes.update, probes.rayCount);
        if (distance > atOnce || (distance < 0.0 && -distance <= atOnce))
        {
            open += direction;
            ++openCount;
        }
        if (distance < 0.0)
        {
            ++behind;
            if (-distance < wayOut)
            {
                wayOut = -distance;
                wayOutDirection = direction;
            }
        }
        else if (distance < nearest)
        {
            nearest = distance;
            nearestDirection = direction;
        }
    }

    // The wall beside the probe: the nearest thing any recent ray found, and how many of the rays around that direction
    // are stopped there too (the vector's length, 0..1): all of them by a wall or a building's edge, few by a post.
    const float share = newShare(state, probes.newest);
    const float3 stands = float3(cellOf(slot, probeOrigin(cascade))) * cascade.spacing + state.offset.xyz;
    float sure = length(state.plane.xyz);
    float3 planeDirection = state.plane.xyz / max(sure, 1e-4);
    float planeDistance = state.plane.w;
    const FrameConstants frame = frameConstants();
    // Is it still there? Something that moved away or came in between starts over. One ray straight at it and a few close
    // around: straight at a building's edge, a ray can slip past it. They also find the nearest point more exactly than
    // the probe's rays, which are far apart.
    bool known = false;
    const float slack = 0.02 * planeDistance + 0.005 * cascade.spacing;
    const bool check = sure > 0.0 && planeDistance < nearest + slack;
    const float3 middle = check ? planeDirection : nearestDirection;
    uint seed = (probe + probes.update * MEOW2_PROBES_PER_CASCADE) * 7919u + 5u;
    for (i = 0; i < 5 && min(nearest, planeDistance) < cascade.spacing * 1.5; ++i)
    {
        const float3 aside = float3(nextUnit(seed), nextUnit(seed), nextUnit(seed)) * 2.0 - 1.0;
        const float3 direction = normalize(middle + aside * (i == 0 ? 0.0 : 0.3 / float(1u << i)));
        const SceneHit hit = castRay(frame, probes, stands, direction, nearest + slack);
        known = known || (check && hit.found && abs(hit.distance - planeDistance) < slack);
        if (hit.found && hit.distance < nearest)
        {
            nearest = hit.distance;
            nearestDirection = direction;
        }
    }
    if (nearest < c_farAway && (!known || nearest < planeDistance - 1e-4))
    {
        // The ray again, for the normal: which way the surface faces has to be exact to tell its two sides apart a metre
        // along it.
        const SceneHit hit = castRay(frame, probes, stands, nearestDirection, c_farAway);
        if (hit.found)
        {
            // A voxel's guess says nothing of which way it faces: the plane through it, facing the probe.
            planeDirection = hit.exact ? -hit.normal : nearestDirection;
            planeDistance = hit.distance * dot(planeDirection, nearestDirection);
            // Past a building's edge there's nothing straight ahead along the normal. The plane through the edge, facing
            // the probe, keeps apart what's on either side of it.
            const SceneHit ahead = castRay(frame, probes, stands, planeDirection, c_farAway);
            if (!ahead.found || ahead.distance > planeDistance * 1.2 + 0.01 * cascade.spacing)
            {
                planeDirection = nearestDirection;
                planeDistance = hit.distance;
            }
        }
    }
    float around = 0.0;
    float agreeing = 0.0;
    for (i = 0; i < probes.rayCount; ++i)
    {
        const float along = dot(rayDirection(i, probe, probes.update, probes.rayCount), planeDirection);
        if (along > 0.8)
        {
            around += 1.0;
            agreeing += abs(loadRay(probes, probe, i).w) * along < 3.0 * planeDistance + 0.01 * cascade.spacing ? 1.0 : 0.0;
        }
    }
    const float now = around > 0.0 ? agreeing / around : 0.0;
    sure = known ? lerp(sure, now, share) : now;
    state.plane = nearest < c_farAway || known ? float4(planeDirection * max(sure, 1e-3), planeDistance) : 0.0;

    const float farthest = cascade.spacing * 0.45; // a probe stays near its own corner
    const float clearance = cascade.spacing * 0.15;
    if (behind * 4 > probes.rayCount)
    {
        // Inside something solid: out through its nearest side when that's in reach; what it has seen is worthless.
        state.flags = MEOW2_PROBE_TRACED;
        float3 by = wayOutDirection * (wayOut + clearance);
        if (openCount * 4 > probes.rayCount)
        {
            // Half open: exactly on a surface, as a row of probes is on every floor at height 0, or behind a single sheet of
            // triangles. A ray from just off it back at it tells which. From a surface the way out is where it's open,
            // not through the floor to its underside.
            const float3 outward = normalize(open + float3(0.0, 1e-4, 0.0));
            const SceneHit under = castRay(frame, probes, stands + outward * 2.0 * atOnce, -outward, 4.0 * atOnce);
            // Twice the usual distance: so close to a wall, the probe would stand level with a picture hung on it, and
            // the plane through the picture's edge would cut the light on the wall. And never through such a picture.
            const float outBy = 2.0 * clearance;
            const SceneHit ahead = castRay(frame, probes, stands + outward * 2.0 * atOnce, outward, 1.5 * outBy);
            if (under.found && !under.behind && !ahead.found)
            {
                by = outward * outBy;
            }
        }
        const float3 moved = state.offset.xyz + by;
        state.offset = float4(all(abs(moved) < farthest) ? moved : state.offset.xyz, 0.0);
        state.plane = 0.0;
    }
    else
    {
        state.flags = MEOW2_PROBE_TRACED | MEOW2_PROBE_USABLE;
        // A surface reads the probes of the cell it's in, so up to the cell's diagonal away (plus how far they moved).
        if (nearest > cascade.spacing * 2.5)
        {
            state.flags |= MEOW2_PROBE_IDLE;
        }
        else if (wasIdle)
        {
            state.offset.w = 0.0; // what it kept is old: start over
        }
        if (nearest < clearance && state.offset.w < 16.0)
        {
            // Very close to a surface, where it sees little else: away from it, at most halfway to what's opposite. Only
            // while the probe is new, so it can't keep moving between two walls.
            float opposite = 1e6;
            for (i = 0; i < probes.rayCount; ++i)
            {
                if (dot(rayDirection(i, probe, probes.update, probes.rayCount), nearestDirection) < -0.7)
                {
                    opposite = min(opposite, abs(loadRay(probes, probe, i).w));
                }
            }
            const float by = min(clearance - nearest, max(opposite - nearest, 0.0) * 0.5);
            const float3 moved = state.offset.xyz - nearestDirection * by;
            if (all(abs(moved) < farthest))
            {
                state.offset.xyz = moved;
                state.plane.w += by * dot(planeDirection, nearestDirection);
            }
        }
        state.offset.w = min(state.offset.w + 1.0, 255.0);
    }
    // Where the scene changed, new light is taken in quickly for a while. Light goes one bounce further with every
    // update, so a change takes a few dozen to reach every surface of a bright room.
    if (((probes.restartAll >> g_push.instance) & 1u) != 0)
    {
        boost = MEOW2_PROBE_BOOST;
    }
    const float margin = cascade.spacing * 1.5; // light changes around what changed, too
    for (i = 0; i < probes.changeCount; ++i)
    {
        const ProbeChange change = heapBuffer(g_push.userData)
                                       .Load<ProbeChange>(sizeof(ProbeConstants) + MEOW2_PROBE_LAMPS * sizeof(LightData) +
                                                          i * sizeof(ProbeChange));
        if (((asuint(change.low.w) >> g_push.instance) & 1u) != 0 && all(stands > change.low.xyz - margin) &&
            all(stands < change.high.xyz + margin))
        {
            boost = max(boost, uint(change.high.w));
        }
    }
    state.flags = (state.flags & ((1u << MEOW2_PROBE_BOOST_SHIFT) - 1u)) | (boost << MEOW2_PROBE_BOOST_SHIFT);
    states.Store<ProbeState>(at, state);
}

// ---- Building a voxel level (SOFTWARE_TRACE) ----------------------------------------------------------------------
// g_push.userData: the VoxelBuildConstants; g_push.frameBuffer: the view's FrameConstants (instances, materials).

VoxelBuildConstants loadBuild()
{
    return loadElement<VoxelBuildConstants>(g_push.userData, 0);
}

/// Empties the level: one thread per voxel.
[numthreads(64, 1, 1)]
void csVoxelClear(uint3 id : SV_DispatchThreadID)
{
    const VoxelBuildConstants build = loadBuild();
    if (id.x >= MEOW2_VOXELS_PER_LEVEL)
    {
        return;
    }
    RWByteAddressBuffer voxels = ResourceDescriptorHeap[build.voxelsStorage];
    voxels.Store(voxelWord(build.level0, 0, id.x) * 4, 0u);
    voxels.Store(voxelWord(build.level0, 1, id.x) * 4, 0u);
    voxels.Store3(voxelFaces(build.level0, id.x) * 4, uint3(0, 0, 0));
    voxels.Store3((voxelFaces(build.level0, id.x) + 3) * 4, uint3(0, 0, 0));
}

/// How far past half a voxel a surface may be and still go into it, across its plane: one exactly between two voxels goes
/// into both. Without that, rounding could keep it out of both, and rays went through to what's behind it. Along its
/// plane a surface has to come that far into the voxel: one that only touches it with its edge would take up a face.
static const float c_voxelSlack = 0.001;

/// Whether a triangle (in voxel units, relative to a voxel's centre) overlaps the voxel: the separating axis test of
/// Akenine-Möller ("Fast 3D Triangle-Box Overlap Testing", 2001) for a box of half-size
/// `halfSize`.
bool overlapsVoxel(float3 a, float3 b, float3 c, float3 normal, float3 halfSize)
{
    const float3 edges[3] = {b - a, c - b, a - c};
    const float3 axes[3] = {float3(1, 0, 0), float3(0, 1, 0), float3(0, 0, 1)};
    // The nine cross products of the box's axes and the edges.
    for (uint i = 0; i < 3; ++i)
    {
        for (uint j = 0; j < 3; ++j)
        {
            const float3 axis = cross(axes[i], edges[j]);
            const float pa = dot(a, axis);
            const float pb = dot(b, axis);
            const float pc = dot(c, axis);
            const float radius = dot(abs(axis), halfSize);
            if (min(min(pa, pb), pc) > radius || max(max(pa, pb), pc) < -radius)
            {
                return false;
            }
        }
    }
    // The box's own axes.
    if (any(min(min(a, b), c) > halfSize) || any(max(max(a, b), c) < -halfSize))
    {
        return false;
    }
    // The triangle's plane.
    return abs(dot(normal, a)) <= dot(abs(normal), halfSize);
}

/// Which ninths of a voxel a triangle covers, seen along `axis` (a bit each, faceCovers()'s order). Corners relative to
/// the voxel's lowest corner, in voxels.
uint coverage(float3 a, float3 b, float3 c, uint axis)
{
    const uint u = (axis + 1) % 3;
    const uint v = (axis + 2) % 3;
    const float2 corners[3] = {float2(a[u], a[v]) * 3.0, float2(b[u], b[v]) * 3.0, float2(c[u], c[v]) * 3.0};
    const float2 low = min(min(corners[0], corners[1]), corners[2]);
    const float2 high = max(max(corners[0], corners[1]), corners[2]);
    const float2 ab = corners[1] - corners[0];
    const float2 ac = corners[2] - corners[0];
    const float turn = ab.x * ac.y - ab.y * ac.x >= 0.0 ? 1.0 : -1.0;
    // Mostly all of it: the voxel is well inside a wall or a floor.
    bool whole = true;
    for (uint side = 0; side < 3; ++side)
    {
        const float2 along = (corners[(side + 1) % 3] - corners[side]) * turn;
        const float2 inward = float2(-along.y, along.x);
        whole = whole && dot(1.5 - corners[side], inward) - 1.5 * (abs(inward.x) + abs(inward.y)) >= 0.0;
    }
    if (whole)
    {
        return 0x1FF;
    }
    uint covered = 0;
    for (uint part = 0; part < 9; ++part)
    {
        const float2 middle = float2(part % 3, part / 3) + 0.5;
        bool overlaps = all(low < middle + 0.5) && all(high > middle - 0.5);
        for (uint i = 0; i < 3 && overlaps; ++i)
        {
            // Inward from each side: is any of the part on that side of it?
            const float2 along = (corners[(i + 1) % 3] - corners[i]) * turn;
            const float2 inward = float2(-along.y, along.x);
            overlaps = dot(middle - corners[i], inward) + 0.5 * (abs(inward.x) + abs(inward.y)) > 0.0;
        }
        covered |= overlaps ? 1u << part : 0u;
    }
    return covered;
}

/// How much of its glow a surface keeps in a voxel, as packFace() takes it. Coverage rounds a surface up to whole ninths
/// of the voxel, and a glowing edge a few centimetres wide would send out twice its light. `low` and `high` are the box
/// around the whole object, relative to the voxel's lowest corner; `u` and `v` the axes along the surface.
uint glowShare(float3 low, float3 high, uint u, uint v)
{
    const float2 from = saturate(float2(low[u], low[v]));
    const float2 to = saturate(float2(high[u], high[v]));
    const float2 covered = max(ceil(to * 3.0 - 0.01) - floor(from * 3.0 + 0.01), 1.0) / 3.0;
    const float2 share = saturate((to - from) / covered);
    return share.x * share.y > 0.72 ? 3 : (share.x * share.y > 0.36 ? 2 : 1);
}

/// Writes a surface into a voxel. The colour and glow keep the largest value written (so of two surfaces in one voxel,
/// the brighter glow wins; only the faces that glow have it). It joins the face that is the same surface, whose coverage
/// grows, or takes the first free one. When all are taken, the voxel is marked MEOW2_VOXEL_MIXED.
void writeVoxel(RWByteAddressBuffer voxels, uint level, uint index, uint2 words, uint flags, uint packed, uint covered)
{
    // The flags are or-ed in after the colour, so a later colour without them never wins over them.
    voxels.InterlockedMax(voxelWord(level, 0, index) * 4, words.x);
    voxels.InterlockedMax(voxelWord(level, 1, index) * 4, words.y);
    const uint faces = voxelFaces(level, index) * 4;
    bool kept = false;
    for (uint face = 0; face < MEOW2_VOXEL_FACES && !kept; ++face)
    {
        // In one step, so whoever finds the face taken sees all of its plane.
        uint before;
        voxels.InterlockedCompareExchange(faces + face * 4, 0u, packed | covered, before);
        if (before == 0)
        {
            kept = true;
        }
        else if (sameFace(before, packed))
        {
            voxels.InterlockedOr(faces + face * 4, covered);
            kept = true;
        }
    }
    flags |= kept ? 0u : MEOW2_VOXEL_MIXED;
    if (flags != 0)
    {
        voxels.InterlockedOr(voxelWord(level, 0, index) * 4, flags);
    }
}

/// Turns triangles into voxels: one group per VoxelWork item, one thread per triangle. The triangle is walked over the
/// plane its normal points most along, and each column under it gets the few voxels its plane passes through there,
/// each checked exactly (so a thin wall is never missed, and a large floor costs one row of columns).
[numthreads(MEOW2_VOXEL_WORK_TRIANGLES, 1, 1)]
void csVoxelize(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    const VoxelBuildConstants build = loadBuild();
    const uint item = group.y * MEOW2_TASK_GROUPS_X + group.x;
    if (item >= build.workCount)
    {
        return;
    }
    const VoxelWork work = loadElement<VoxelWork>(build.work, item);
    if (thread >= work.count)
    {
        return;
    }
    const FrameConstants frame = frameConstants();
    const InstanceInfo info = loadElement<InstanceInfo>(frame.instanceInfoBuffer, work.instance);
    const InstanceTransform transform = loadElement<InstanceTransform>(build.transformBuffer, work.instance);
    const MeshDraw mesh = loadElement<MeshDraw>(build.meshBuffer, info.mesh);
    const uint primitive = work.firstTriangle + thread;

    // The material at the triangle's middle: a voxel is far coarser than a texel anyway.
    float3 corners[3];
    float3 local = 0.0;
    float2 uv = 0.0;
    float4 color = 0.0;
    for (uint corner = 0; corner < 3; ++corner)
    {
        const PackedVertex vertex = hitVertex(mesh, primitive, corner);
        const float4 position = float4(unpackPosition(vertex, mesh), 1.0);
        corners[corner] = float3(dot(transform.world0, position), dot(transform.world1, position),
                                 dot(transform.world2, position));
        local += unpackOctahedral(vertex.normal) / 3.0;
        uv += unpackUv(vertex) / 3.0;
        color += unpackColor(vertex) / 3.0;
    }
    uint flags = 0;
    float3 glow = 0.0;
    if (info.material < frame.materialCount)
    {
        const MaterialData material = loadElement<MaterialData>(frame.materialBuffer, info.material);
        if ((material.flags & MEOW2_MATERIAL_BLEND) != 0)
        {
            return; // see-through: receives bounced light, passes none on (as with ray tracing)
        }
        float3 missing = 0.0;
        color *= material.baseColorFactor *
                 sampleHit(material.baseColorTexture, material.baseColorSampler,
                           transformUv(material.baseColorUv0, material.baseColorUv1, uv), 6.0);
        if ((material.flags & MEOW2_MATERIAL_MISSING_TEXTURE) != 0)
        {
            color.rgb = 0.5 * c_missingTexture; // half the squares are pink
            missing = color.rgb;
        }
        if ((material.flags & MEOW2_MATERIAL_ALPHA_MASK) != 0 && color.a < material.parameters.x)
        {
            return;
        }
        if ((material.flags & MEOW2_MATERIAL_DOUBLE_SIDED) != 0)
        {
            flags |= MEOW2_VOXEL_DOUBLE_SIDED;
        }
        if (material.glow != 0)
        {
            // The lines' average: rays are too few to hit thin ones evenly. The outline depends on who looks, so it lights
            // nothing.
            const MaterialGlow lines = heapBuffer(frame.materialBuffer).Load<MaterialGlow>(material.glow);
            missing += lines.grid.rgb * lines.gridShare;
        }
        glow = material.emissiveFactor.rgb *
               sampleHit(material.emissiveTexture, material.emissiveSampler,
                         transformUv(material.emissiveUv0, material.emissiveUv1, uv), 4.0).rgb +
               missing;
    }
    else
    {
        const uint hash = info.material * 2654435761u; // the colour psMain makes up
        color.rgb = float3(hash & 255, (hash >> 8) & 255, (hash >> 16) & 255) / 255.0;
    }
    // The normal as hitSurface() makes it: through the inverse transpose, flipped for mirrored instances.
    const float3 ax = float3(transform.world0.x, transform.world1.x, transform.world2.x);
    const float3 ay = float3(transform.world0.y, transform.world1.y, transform.world2.y);
    const float3 az = float3(transform.world0.z, transform.world1.z, transform.world2.z);
    const float side = (info.flags & MEOW2_INSTANCE_MIRRORED) != 0 ? -1.0 : 1.0;
    const float3 normal =
        normalize(side * (local.x * cross(ay, az) + local.y * cross(az, ax) + local.z * cross(ax, ay)));
    const uint2 words = uint2(MEOW2_VOXEL_OCCUPIED | packVoxelColor(color.rgb), packVoxelGlow(glow));

    const VoxelLevel level = build.level;
    const float3 origin = float3(voxelOrigin(level));
    const float3 a = corners[0] / level.size - origin;
    const float3 b = corners[1] / level.size - origin;
    const float3 c = corners[2] / level.size - origin;
    const float3 plane = cross(b - a, c - a);
    if (dot(plane, plane) < 1e-12)
    {
        return; // no area
    }
    const float3 low = max(floor(min(min(a, b), c) - c_voxelSlack), 0.0);
    const float3 high = min(floor(max(max(a, b), c) + c_voxelSlack), float3(c_voxelCounts - 1));
    if (any(low > high))
    {
        return; // outside the level
    }
    // Walk the two axes across the plane's main direction; along it, only the voxels the plane crosses.
    const float3 along = abs(plane);
    const uint w = along.x >= along.y && along.x >= along.z ? 0 : (along.y >= along.z ? 1 : 2);
    const uint u = (w + 1) % 3;
    const uint v = (w + 2) % 3;
    const float offset = dot(plane, a);
    // The way the triangle faces: its own plane's normal, on the side its vertices' normals say.
    const float3 outward = normalize(plane) * (dot(plane, normal) < 0.0 ? -1.0 : 1.0);
    float3 halfSize = 0.5 - c_voxelSlack;
    halfSize[w] = 0.5 + c_voxelSlack;
    // The box around the whole object, in voxels.
    const float4 center = float4(mesh.boundsCenter.xyz, 1.0);
    const float3 extents = mesh.boundsExtents.xyz;
    const float3 middle = float3(dot(transform.world0, center), dot(transform.world1, center),
                                 dot(transform.world2, center)) / level.size - origin;
    const float3 around = float3(dot(abs(transform.world0.xyz), extents), dot(abs(transform.world1.xyz), extents),
                                 dot(abs(transform.world2.xyz), extents)) / level.size;
    RWByteAddressBuffer voxels = ResourceDescriptorHeap[build.voxelsStorage];
    for (float iu = low[u]; iu <= high[u]; iu += 1.0)
    {
        for (float iv = low[v]; iv <= high[v]; iv += 1.0)
        {
            // The plane's depth at the column's four corners.
            float lowest = 1e30;
            float highest = -1e30;
            for (uint k = 0; k < 4; ++k)
            {
                const float pu = iu + float(k & 1);
                const float pv = iv + float(k >> 1);
                const float depth = (offset - plane[u] * pu - plane[v] * pv) / plane[w];
                lowest = min(lowest, depth);
                highest = max(highest, depth);
            }
            const float first = max(floor(lowest - c_voxelSlack), low[w]);
            const float last = min(floor(highest + c_voxelSlack), high[w]);
            for (float iw = first; iw <= last; iw += 1.0)
            {
                float3 voxel;
                voxel[u] = iu;
                voxel[v] = iv;
                voxel[w] = iw;
                const float3 centre = voxel + 0.5;
                if (overlapsVoxel(a - centre, b - centre, c - centre, plane, halfSize))
                {
                    const uint share = words.y != 0 ? glowShare(middle - around - voxel, middle + around - voxel, u, v) : 0;
                    writeVoxel(voxels, build.level0, voxelIndex(int3(voxel)), words, flags,
                               packFace(outward, dot(outward, a - centre), w, share),
                               coverage(a - voxel, b - voxel, c - voxel, w));
                }
            }
        }
    }
}

/// The distance to the nearest voxel a surface goes through, in three passes along x, y and z (g_push.instanceBuffer):
/// along x from the voxels, then the largest of that and the step along y, then along z, which gives the L-infinity
/// distance, up to MEOW2_VOXEL_FAR. One thread per four voxels along x (a uint of distance bytes).
[numthreads(64, 1, 1)]
void csVoxelDistance(uint3 id : SV_DispatchThreadID)
{
    const VoxelBuildConstants build = loadBuild();
    const uint word = id.x;
    if (word >= MEOW2_VOXELS_PER_LEVEL / 4)
    {
        return;
    }
    const uint first = word * 4;
    const int3 voxel = int3(first % MEOW2_VOXELS_X, first / (MEOW2_VOXELS_X * MEOW2_VOXELS_X),
                            (first / MEOW2_VOXELS_X) % MEOW2_VOXELS_X);
    const int reach = int(MEOW2_VOXEL_FAR);
    uint4 result = uint4(reach, reach, reach, reach);
    RWByteAddressBuffer scratch = ResourceDescriptorHeap[build.scratchStorage];
    const uint pass = g_push.instanceBuffer;
    if (pass == 0)
    {
        RWByteAddressBuffer voxels = ResourceDescriptorHeap[build.voxelsStorage];
        for (int k = -reach; k < reach + 4; ++k)
        {
            const int x = voxel.x + k;
            if (x < 0 || x >= int(MEOW2_VOXELS_X))
            {
                continue;
            }
            const uint stored = voxels.Load(voxelWord(build.level0, 0, voxelIndex(int3(x, voxel.y, voxel.z))) * 4);
            if ((stored & MEOW2_VOXEL_OCCUPIED) != 0)
            {
                for (int j = 0; j < 4; ++j)
                {
                    result[j] = min(result[j], uint(abs(k - j)));
                }
            }
        }
    }
    else
    {
        // Along y (pass 1, from the first half of the scratch) or z (pass 2, from the second half).
        const int3 stepBy = pass == 1 ? int3(0, 1, 0) : int3(0, 0, 1);
        const int count = int(pass == 1 ? MEOW2_VOXELS_Y : MEOW2_VOXELS_X);
        const int at = pass == 1 ? voxel.y : voxel.z;
        const uint source = pass == 1 ? 0 : MEOW2_VOXELS_PER_LEVEL;
        for (int k = -reach; k <= reach; ++k)
        {
            if (at + k < 0 || at + k >= count)
            {
                continue;
            }
            const uint bytes = scratch.Load(source + voxelIndex(voxel + stepBy * k));
            for (int j = 0; j < 4; ++j)
            {
                result[j] = min(result[j], max(uint(abs(k)), (bytes >> (j * 8)) & 255));
            }
        }
    }
    const uint packed = result.x | (result.y << 8) | (result.z << 16) | (result.w << 24);
    if (pass == 2)
    {
        RWByteAddressBuffer distances = ResourceDescriptorHeap[build.distancesStorage];
        distances.Store(build.level0 * MEOW2_VOXELS_PER_LEVEL + first, packed);
    }
    else
    {
        scratch.Store(pass * MEOW2_VOXELS_PER_LEVEL + first, packed);
    }
}

// ---- The debug view that shows the probes as balls -----------------------------------------------------------------

struct ProbeBall
{
    float4 position : SV_Position;
    float2 at : TEXCOORD0; ///< Across the square the ball is drawn in, -1..1.
    nointerpolation uint2 tile : TILE0;
    nointerpolation uint flags : FLAGS0;
};

/// Two triangles per probe, facing the camera. Probes a finer grid also covers are left out.
ProbeBall vsProbe(uint vertexId : SV_VertexID)
{
    const FrameConstants frame = frameConstants();
    const ProbeConstants probes = loadProbes();
    const uint index = vertexId / 6;
    const uint cascadeIndex = index / MEOW2_PROBES_PER_CASCADE;
    const ProbeCascade cascade = probes.cascades[cascadeIndex];
    const uint3 slot = slotOf(index % MEOW2_PROBES_PER_CASCADE);
    const int3 cell = cellOf(slot, probeOrigin(cascade));
    const ProbeState state = loadProbe(probes, cascadeIndex, slot, cell);
    const float3 center = float3(cell) * cascade.spacing + state.offset.xyz;

    static const float2 c_corners[6] = {float2(-1, -1), float2(1, -1), float2(1, 1),
                                        float2(-1, -1), float2(1, 1),  float2(-1, 1)};
    ProbeBall output;
    output.at = c_corners[vertexId % 6];
    output.tile = probeTile(cascadeIndex, slot);
    output.flags = state.flags;
    bool hidden = (state.flags & MEOW2_PROBE_TRACED) == 0;
    if (cascadeIndex > 0)
    {
        const ProbeCascade finer = probes.cascades[cascadeIndex - 1];
        const float3 place = center / finer.spacing - float3(probeOrigin(finer));
        hidden = hidden || (all(place > 0.0) && all(place < float3(c_probeCounts - 1)));
    }
    const float4x4 view = MEOW2_ROWS(frame, view);
    const float radius = hidden ? 0.0 : cascade.spacing * ((state.flags & MEOW2_PROBE_USABLE) != 0 ? 0.08 : 0.03);
    const float3 corner = center + radius * (output.at.x * float3(view[0].x, view[1].x, view[2].x) +
                                             output.at.y * float3(view[0].y, view[1].y, view[2].y));
    output.position = mul(float4(corner - frame.cameraPosition.xyz, 1.0), MEOW2_ROWS(frame, viewProjectionRelative));
    return output;
}

/// The light a probe stores, around a ball; red for one that can't be used.
float4 psProbe(ProbeBall input) : SV_Target
{
    const float across = dot(input.at, input.at);
    if (across > 1.0)
    {
        discard;
    }
    if ((input.flags & MEOW2_PROBE_USABLE) == 0)
    {
        return float4(1.0, 0.05, 0.03, 1.0);
    }
    const FrameConstants frame = frameConstants();
    const ProbeConstants probes = loadProbes();
    const float3 local = float3(input.at, -sqrt(1.0 - across));          // towards the viewer
    const float3 normal = mul((float3x3)MEOW2_ROWS(frame, view), local); // view → world: the transpose of a rotation
    const Texture2D<float4> lightMap = ResourceDescriptorHeap[probes.light];
    const float3 light = lightMap.SampleLevel(heapSampler(probes.linearSampler),
                                              probeUv(input.tile, normal, MEOW2_PROBE_LIGHT_SIZE), 0.0).rgb;
    return float4(light * frame.sunColor.w, 1.0);
}
