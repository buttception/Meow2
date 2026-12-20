// The light probes (GpuSceneProbes.cpp): bounced light for 3D scenes. Probes.hlsli has how surfaces read them.
//
// 1. csTrace sends MEOW2_PROBE_RAYS rays from every probe and works out the light that comes back along each: what the
//    sun and the lamps shine on the surface it hits, what that surface glows with, and what it got from the probes at
//    their last update. So light goes one bounce further with every update.
// 2. csBlendLight and csBlendDistance mix the rays into the probe's textures, a direction per texel.
// 3. csUpdate moves probes out of walls and notes which can't be used.
//
// Each pass handles one cascade per dispatch. g_push.frameBuffer: the view's FrameConstants; g_push.userData: its
// ProbeConstants; g_push.instance: the cascade; g_push.instanceBuffer: which part of the ray buffer is the cascade's.
#include "Lighting.hlsli"
#include "Vertices.hlsli"

/// What the ray buffer holds for each ray: the light as three half floats, the distance as the fourth (negative when it
/// hit a surface from behind).
static const uint c_rayBytes = 8;
/// The distance kept for a ray that hits nothing.
static const float c_farAway = 1000.0;
/// How much the newest rays count once a probe has had many.
static const float c_newest = 0.05;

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

/// A ray's direction: points spread evenly over the sphere (a Fibonacci spiral), turned a random way for every probe and
/// update, so the rays cover everything between them in time.
float3 rayDirection(uint ray, uint probe, uint update)
{
    const float y = 1.0 - (float(ray) + 0.5) * 2.0 / float(MEOW2_PROBE_RAYS);
    const float around = float(ray) * 2.39996323;
    const float across = sqrt(saturate(1.0 - y * y));
    const float3 direction = float3(cos(around) * across, y, sin(around) * across);
    // A random rotation as a quaternion (Shoemake 1992).
    uint seed = (probe + update * MEOW2_PROBES_PER_CASCADE) * 3u + 1u;
    const float a = nextUnit(seed);
    const float b = nextUnit(seed) * 2.0 * c_pi;
    const float c = nextUnit(seed) * 2.0 * c_pi;
    const float4 turn = float4(sqrt(1.0 - a) * sin(b), sqrt(1.0 - a) * cos(b), sqrt(a) * sin(c), sqrt(a) * cos(c));
    return direction + 2.0 * cross(turn.xyz, cross(turn.xyz, direction) + turn.w * direction);
}

/// Where a ray's result goes.
uint rayOffset(uint probe, uint ray)
{
    return ((g_push.instanceBuffer * MEOW2_PROBES_PER_CASCADE + probe) * MEOW2_PROBE_RAYS + ray) * c_rayBytes;
}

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
        color *= material.baseColorFactor *
                 sampleHit(material.baseColorTexture, material.baseColorSampler,
                           transformUv(material.baseColorUv0, material.baseColorUv1, uv), lod);
        surface.emissive = material.emissiveFactor.rgb *
                           sampleHit(material.emissiveTexture, material.emissiveSampler,
                                     transformUv(material.emissiveUv0, material.emissiveUv1, uv), 2.0).rgb;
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
    const float3 origin = position + normal * (0.002 + 0.0005 * length(position - frame.cameraPosition.xyz));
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

/// One group per probe, one thread per ray.
[numthreads(MEOW2_PROBE_RAYS, 1, 1)]
void csTrace(uint3 group : SV_GroupID, uint ray : SV_GroupIndex)
{
    const FrameConstants frame = frameConstants();
    const ProbeConstants probes = loadProbes();
    const ProbeCascade cascade = probes.cascades[g_push.instance];
    const uint3 slot = slotOf(group.x);
    const int3 cell = cellOf(slot, probeOrigin(cascade));
    const ProbeState state = loadProbe(probes, g_push.instance, slot, cell);
    const float3 origin = float3(cell) * cascade.spacing + state.offset.xyz;
    const float3 direction = rayDirection(ray, group.x, probes.update);
    uint seed = (group.x * MEOW2_PROBE_RAYS + ray) * 7919u + probes.update * 104729u;

    float3 light;
    float distance = c_farAway;
    const RayHit hit = traceRay(frame, probes, origin, direction, c_farAway, RAY_FLAG_NONE);
    if (!hit.found)
    {
        light = skyLight(frame, direction);
    }
    else
    {
        const HitSurface surface = hitSurface(frame, probes, hit, direction);
        distance = max(hit.distance, 1e-3);
        if (surface.behind)
        {
            light = 0.0;
            distance = -distance;
        }
        else
        {
            const float3 position = origin + direction * hit.distance;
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
    rays.Store2(rayOffset(group.x, ray), uint2(f32tof16(light.r) | (f32tof16(light.g) << 16),
                                               f32tof16(light.b) | (f32tof16(distance) << 16)));
}

// The rays of the probe a group blends: light and distance, and the direction.
groupshared float4 g_rayLight[MEOW2_PROBE_RAYS];
groupshared float3 g_rayDirection[MEOW2_PROBE_RAYS];

/// A ray's result.
float4 loadRay(ProbeConstants probes, uint probe, uint ray)
{
    const uint2 halves = heapBuffer(probes.rays).Load2(rayOffset(probe, ray));
    return float4(f16tof32(halves.x & 0xFFFF), f16tof32(halves.x >> 16), f16tof32(halves.y & 0xFFFF),
                  f16tof32(halves.y >> 16));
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

/// How much a probe's new rays count.
float newShare(ProbeState state)
{
    return max(1.0 / (state.offset.w + 1.0), c_newest);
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
    if (thread < MEOW2_PROBE_RAYS)
    {
        g_rayLight[thread] = loadRay(probes, probe, thread);
        g_rayDirection[thread] = rayDirection(thread, probe, probes.update);
    }
    GroupMemoryBarrierWithGroupSync();
    const float3 direction = texelDirection(texel.xy, MEOW2_PROBE_LIGHT_SIZE);
    float3 sum = 0.0;
    float weights = 0.0;
    for (uint i = 0; i < MEOW2_PROBE_RAYS; ++i)
    {
        const float weight = dot(direction, g_rayDirection[i]);
        if (weight > 0.0 && g_rayLight[i].w > 0.0) // not what's hit from behind: nothing is seen from in there
        {
            sum += g_rayLight[i].rgb * weight;
            weights += weight;
        }
    }
    const uint3 slot = slotOf(probe);
    const ProbeState state =
        loadProbe(probes, g_push.instance, slot, cellOf(slot, probeOrigin(probes.cascades[g_push.instance])));
    RWTexture2D<float4> output = ResourceDescriptorHeap[probes.lightStorage];
    const uint2 at = probeTile(g_push.instance, slot) * (MEOW2_PROBE_LIGHT_SIZE + 2) + texel.xy;
    const float3 now = sum / max(weights, 1e-4);
    const float share = newShare(state);
    output[at] = float4(share >= 1.0 ? now : lerp(output[at].rgb, now, share), 1.0);
}

/// The distance to what's in each direction, and its square: how far the probe can be trusted to see. One group per
/// probe.
[numthreads(MEOW2_PROBE_DISTANCE_SIZE + 2, MEOW2_PROBE_DISTANCE_SIZE + 2, 1)]
void csBlendDistance(uint3 group : SV_GroupID, uint3 texel : SV_GroupThreadID, uint thread : SV_GroupIndex)
{
    const ProbeConstants probes = loadProbes();
    const uint probe = probeOfGroup(group.xy);
    if (thread < MEOW2_PROBE_RAYS)
    {
        g_rayLight[thread] = loadRay(probes, probe, thread);
        g_rayDirection[thread] = rayDirection(thread, probe, probes.update);
    }
    GroupMemoryBarrierWithGroupSync();
    const float3 direction = texelDirection(texel.xy, MEOW2_PROBE_DISTANCE_SIZE);
    const ProbeCascade cascade = probes.cascades[g_push.instance];
    const float farthest = cascade.spacing * 2.0; // nothing that asks is farther away
    float2 sum = 0.0;
    float weights = 0.0;
    for (uint i = 0; i < MEOW2_PROBE_RAYS; ++i)
    {
        const float weight = pow(max(dot(direction, g_rayDirection[i]), 1e-4), 50.0);
        // From behind: the probe is in a wall, so it sees nearly nothing.
        const float signedDistance = g_rayLight[i].w;
        const float distance = min(signedDistance < 0.0 ? -signedDistance * 0.2 : signedDistance, farthest);
        sum += float2(distance, distance * distance) * weight;
        weights += weight;
    }
    const uint3 slot = slotOf(probe);
    const ProbeState state = loadProbe(probes, g_push.instance, slot, cellOf(slot, probeOrigin(cascade)));
    RWTexture2D<float2> output = ResourceDescriptorHeap[probes.distanceStorage];
    const uint2 at = probeTile(g_push.instance, slot) * (MEOW2_PROBE_DISTANCE_SIZE + 2) + texel.xy;
    const float share = newShare(state);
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

    uint behind = 0;
    float wayOut = 1e6; // the nearest surface seen from behind
    float3 wayOutDirection = 0.0;
    float nearest = 1e6; // the nearest one in front
    float3 nearestDirection = 0.0;
    uint i;
    for (i = 0; i < MEOW2_PROBE_RAYS; ++i)
    {
        const float distance = loadRay(probes, probe, i).w;
        const float3 direction = rayDirection(i, probe, probes.update);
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
    const float share = newShare(state);
    const float3 stands = float3(cellOf(slot, probeOrigin(cascade))) * cascade.spacing + state.offset.xyz;
    float sure = length(state.plane.xyz);
    float3 planeDirection = state.plane.xyz / max(sure, 1e-4);
    float planeDistance = state.plane.w;
    const FrameConstants frame = frameConstants();
    // Is it still there? Something that moved away or came in between starts over. One ray straight at it and a few close
    // around: straight at a building's edge, a ray can slip past it. They also find the nearest point more exactly than
    // the 64 rays, which are far apart.
    bool known = false;
    const float slack = 0.02 * planeDistance + 0.005 * cascade.spacing;
    const bool check = sure > 0.0 && planeDistance < nearest + slack;
    const float3 middle = check ? planeDirection : nearestDirection;
    uint seed = (probe + probes.update * MEOW2_PROBES_PER_CASCADE) * 7919u + 5u;
    for (i = 0; i < 5 && min(nearest, planeDistance) < cascade.spacing * 1.5; ++i)
    {
        const float3 aside = float3(nextUnit(seed), nextUnit(seed), nextUnit(seed)) * 2.0 - 1.0;
        const float3 direction = normalize(middle + aside * (i == 0 ? 0.0 : 0.3 / float(1u << i)));
        const RayHit hit = traceRay(frame, probes, stands, direction, nearest + slack, RAY_FLAG_NONE);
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
        const RayHit hit = traceRay(frame, probes, stands, nearestDirection, c_farAway, RAY_FLAG_NONE);
        if (hit.found)
        {
            planeDirection = -hitSurface(frame, probes, hit, nearestDirection).normal;
            planeDistance = hit.distance * dot(planeDirection, nearestDirection);
            // Past a building's edge there's nothing straight ahead along the normal. The plane through the edge, facing
            // the probe, keeps apart what's on either side of it.
            const RayHit ahead = traceRay(frame, probes, stands, planeDirection, c_farAway, RAY_FLAG_NONE);
            if (!ahead.found || ahead.distance > planeDistance * 1.2 + 0.01 * cascade.spacing)
            {
                planeDirection = nearestDirection;
                planeDistance = hit.distance;
            }
        }
    }
    float around = 0.0;
    float agreeing = 0.0;
    for (i = 0; i < MEOW2_PROBE_RAYS; ++i)
    {
        const float along = dot(rayDirection(i, probe, probes.update), planeDirection);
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
    if (behind * 4 > MEOW2_PROBE_RAYS)
    {
        // Inside something solid: out through its nearest side when that's in reach; what it has seen is worthless.
        state.flags = MEOW2_PROBE_TRACED;
        const float3 moved = state.offset.xyz + wayOutDirection * (wayOut + clearance);
        state.offset = float4(all(abs(moved) < farthest) ? moved : state.offset.xyz, 0.0);
        state.plane = 0.0;
    }
    else
    {
        state.flags = MEOW2_PROBE_TRACED | MEOW2_PROBE_USABLE;
        if (nearest < clearance && state.offset.w < 16.0)
        {
            // Very close to a surface, where it sees little else: away from it, at most halfway to what's opposite. Only
            // while the probe is new, so it can't keep moving between two walls.
            float opposite = 1e6;
            for (i = 0; i < MEOW2_PROBE_RAYS; ++i)
            {
                if (dot(rayDirection(i, probe, probes.update), nearestDirection) < -0.7)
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
    states.Store<ProbeState>(at, state);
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
