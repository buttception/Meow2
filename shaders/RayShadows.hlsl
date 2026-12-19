// Ray-traced shadows (GpuSceneRayShadows.cpp), for the sun and the local lights that matter most on screen:
//
// 1. csInstances writes the records the scene's acceleration structure is built from, out of GpuScene's own buffers.
// 2. csTrace sends one ray per pixel and light towards a random point of the light, and keeps a bit: lit or not.
// 3. AMD's FidelityFX shadow denoiser (external/ffx-shadows-dnsr) turns those bits into soft shadows: csClassify blends
//    in the last frames where the surface was visible in them, then csFilter0..2 blur along surfaces, more where the
//    result is uncertain.
// 4. csKeepDepth keeps the depth buffer for the next frame, which needs it to tell what was visible.
//
// g_push.frameBuffer: the view's FrameConstants; g_push.userData: its RayShadowConstants (csInstances: a
// RayInstanceInputs); g_push.instance: the light's slot.
#include "Common.hlsli"
#include "Lighting.hlsli" // positionFromDepth, axesAcross

/// The records' layout, the same on both APIs: 3 × 4 matrix, id and mask, flags, the mesh structure's address.
static const uint c_rayInstanceBytes = 64;
/// The instance flag for "ask the shader about every triangle", in the top byte (Rhi::c_rayInstanceNonOpaque).
static const uint c_nonOpaque = 8u << 24;

[numthreads(64, 1, 1)]
void csInstances(uint3 id : SV_DispatchThreadID)
{
    const RayInstanceInputs inputs = loadElement<RayInstanceInputs>(g_push.userData, 0);
    if (id.x >= inputs.instanceCount)
    {
        return;
    }
    const InstanceTransform transform = loadElement<InstanceTransform>(inputs.transformBuffer, id.x);
    const InstanceInfo info = loadElement<InstanceInfo>(inputs.infoBuffer, id.x);
    uint2 address = uint2(0, 0); // address 0: the instance is left out
    if ((info.flags & MEOW2_INSTANCE_FREE) == 0 && info.mesh < inputs.meshCount)
    {
        address = heapBuffer(inputs.addressBuffer).Load2(info.mesh * 8);
    }
    uint mask = any(address != 0) ? 0xFFu : 0u;
    uint flags = 0;
    if (info.material < inputs.materialCount)
    {
        const uint material = loadElement<MaterialData>(inputs.materialBuffer, info.material).flags;
        mask = (material & MEOW2_MATERIAL_BLEND) != 0 ? 0u : mask; // see-through surfaces cast no shadow
        flags = (material & MEOW2_MATERIAL_ALPHA_MASK) != 0 ? c_nonOpaque : 0u;
    }
    RWByteAddressBuffer output = ResourceDescriptorHeap[inputs.output];
    const uint at = id.x * c_rayInstanceBytes;
    output.Store4(at, asuint(transform.world0));
    output.Store4(at + 16, asuint(transform.world1));
    output.Store4(at + 32, asuint(transform.world2));
    output.Store4(at + 48, uint4((id.x & 0xFFFFFFu) | (mask << 24), flags, address));
}

// What the passes below share, loaded once by their entry points.
static RayShadowConstants g_rays;
static RayShadowLight g_light;

void loadRayConstants()
{
    const ByteAddressBuffer buffer = heapBuffer(g_push.userData);
    g_rays = buffer.Load<RayShadowConstants>(0);
    g_light = buffer.Load<RayShadowLight>(sizeof(RayShadowConstants) + g_push.instance * sizeof(RayShadowLight));
}

int2 viewSize()
{
    return int2(g_rays.width, g_rays.height);
}

float loadDepth(int2 pixel)
{
    const Texture2D<float> depth = ResourceDescriptorHeap[g_rays.depth];
    return depth.Load(int3(pixel, 0));
}

float3 loadNormal(int2 pixel)
{
    const Texture2D<float4> normal = ResourceDescriptorHeap[g_rays.normal];
    return normal.Load(int3(pixel, 0)).xyz;
}

/// Whether a ray's candidate on an alpha-masked surface is really there, as psShadow decides it for the shadow maps.
bool alphaSolid(FrameConstants frame, uint slot, uint primitive, float2 barycentrics)
{
    const InstanceInfo info = loadElement<InstanceInfo>(frame.instanceInfoBuffer, slot);
    const MeshDraw mesh = loadElement<MeshDraw>(g_rays.meshBuffer, info.mesh);
    const MaterialData material = loadElement<MaterialData>(frame.materialBuffer, info.material);
    const float3 weights = float3(1.0 - barycentrics.x - barycentrics.y, barycentrics);
    float2 uv = float2(0, 0);
    float alpha = 0.0;
    for (uint corner = 0; corner < 3; ++corner)
    {
        const uint index = loadElement<uint>(NonUniformResourceIndex(mesh.indexBuffer),
                                             mesh.firstIndex + primitive * 3 + corner);
        const PackedVertex vertex = loadElement<PackedVertex>(NonUniformResourceIndex(mesh.vertexBuffer), index);
        uv += weights[corner] * float2(f16tof32(vertex.uv & 0xFFFF), f16tof32(vertex.uv >> 16));
        alpha += weights[corner] * float(vertex.color >> 24) / 255.0;
    }
    alpha *= material.baseColorFactor.a;
    if (material.baseColorTexture != 0)
    {
        const Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(material.baseColorTexture)];
        alpha *= image.SampleLevel(heapSampler(NonUniformResourceIndex(material.baseColorSampler)),
                                   transformUv(material.baseColorUv0, material.baseColorUv1, uv), 0.0).a;
    }
    return alpha >= material.parameters.x;
}

/// Two numbers in 0..1 for a pixel, different every frame: interleaved gradient noise spreads them evenly over
/// neighbouring pixels, and the R2 sequence steps them evenly through time, so a few frames cover the light.
float2 rayNoise(uint2 pixel)
{
    const float3 magic = float3(0.06711056, 0.00583715, 52.9829189);
    const float2 base = float2(frac(magic.z * frac(dot(float2(pixel), magic.xy))),
                               frac(magic.z * frac(dot(float2(pixel.yx) + 47.0, magic.xy))));
    return frac(base + float(g_rays.frameNumber & 1023u) * float2(0.7548776662, 0.5698402910));
}

/// Whether the light reaches a pixel along one random ray. Pixels the light can't brighten anyway (nothing drawn, facing
/// away, out of reach) count as lit: the denoiser mixes neighbours, and a dark one would darken the edge of the light.
bool litByRay(uint2 pixel)
{
    const float depth = loadDepth(pixel);
    if (depth <= 0.0)
    {
        return true;
    }
    const FrameConstants frame = frameConstants();
    const float3 position = positionFromDepth(pixel, float2(viewSize()), depth, MEOW2_ROWS(frame, inverseViewProjection));
    const float3 normal = normalize(loadNormal(pixel));
    const bool lamp = g_light.kind == MEOW2_RAY_LIGHT_LAMP;
    const float3 offset = g_light.position.xyz - position;
    const float3 center = lamp ? normalize(offset) : g_light.position.xyz;
    if (dot(normal, center) <= 0.0 ||
        (lamp && (length(offset) >= g_light.position.w || dot(-center, g_light.direction.xyz) < g_light.direction.w)))
    {
        return true;
    }

    // Off the surface a little, more when it's far from the camera, where its position is less exact.
    const float3 origin = position + normal * (0.001 + 0.0005 * length(position - frame.cameraPosition.xyz));
    float3 across;
    float3 up;
    axesAcross(center, across, up);
    const float2 noise = rayNoise(pixel);
    const float radius = sqrt(noise.x) * g_light.size; // even over the disc
    const float2 disc = radius * float2(cos(noise.y * 2.0 * c_pi), sin(noise.y * 2.0 * c_pi));
    const float3 target = (lamp ? g_light.position.xyz - origin : center) + across * disc.x + up * disc.y;

    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = normalize(target);
    ray.TMin = 0.0;
    ray.TMax = lamp ? max(length(target) - g_light.nearPlane, 0.0) : 1e5;
    const RaytracingAccelerationStructure scene = ResourceDescriptorHeap[g_rays.scene];
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(scene, RAY_FLAG_NONE, 0xFF, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            alphaSolid(frame, query.CandidateInstanceID(), query.CandidatePrimitiveIndex(),
                       query.CandidateTriangleBarycentrics()))
        {
            query.CommitNonOpaqueTriangleHit();
        }
    }
    return query.CommittedStatus() == COMMITTED_NOTHING;
}

groupshared uint g_litBits;

/// One group per uint of the mask: 8 × 4 pixels, in the bit order the denoiser reads.
[numthreads(8, 4, 1)]
void csTrace(uint3 group : SV_GroupID, uint3 id : SV_DispatchThreadID, uint index : SV_GroupIndex)
{
    if (index == 0)
    {
        g_litBits = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    loadRayConstants();
    // Past the edge, the edge again: the denoiser reads whole tiles.
    if (litByRay(min(id.xy, uint2(viewSize()) - 1)))
    {
        InterlockedOr(g_litBits, 1u << index);
    }
    GroupMemoryBarrierWithGroupSync();
    if (index == 0)
    {
        RWByteAddressBuffer mask = ResourceDescriptorHeap[g_light.maskStorage];
        mask.Store((group.y * ((g_rays.width + 7) / 8) + group.x) * 4, g_litBits);
    }
}

// ---- AMD's denoiser: the functions its headers ask for, then the headers. ------------------------------------------
// Its matrices multiply column vectors (mul(M, v)); ours are for row vectors, hence the transposes. Its half floats are
// full ones here, so the shader needs no 16-bit feature.
#define float16_t2 float2
#define float16_t3 float3
#define INVERTED_DEPTH_RANGE // reversed Z

uint2 FFX_DNSR_Shadows_GetBufferDimensions() { return uint2(g_rays.width, g_rays.height); }
float2 FFX_DNSR_Shadows_GetInvBufferDimensions() { return 1.0 / float2(viewSize()); }
float4x4 FFX_DNSR_Shadows_GetProjectionInverse() { return transpose(MEOW2_ROWS(g_rays, inverseProjection)); }
float4x4 FFX_DNSR_Shadows_GetReprojectionMatrix() { return transpose(MEOW2_ROWS(g_rays, reprojection)); }
float4x4 FFX_DNSR_Shadows_GetViewProjectionInverse() { return transpose(MEOW2_ROWS(g_rays, inverseViewProjection)); }
float3 FFX_DNSR_Shadows_GetEye() { return float3(0, 0, 0); } // that space is around the camera
float FFX_DNSR_Shadows_GetDepthSimilaritySigma() { return 1.0; }
float FFX_DNSR_Shadows_ReadDepth(int2 pixel) { return loadDepth(pixel); }
float3 FFX_DNSR_Shadows_ReadNormals(int2 pixel) { return loadNormal(pixel); }
bool FFX_DNSR_Shadows_IsShadowReciever(uint2 pixel) { return all(pixel < uint2(viewSize())) && loadDepth(pixel) > 0.0; }
uint FFX_DNSR_Shadows_IsFirstFrame() { return g_light.firstFrame; }
uint FFX_DNSR_Shadows_ReadRaytracedShadowMask(uint tile) { return heapBuffer(g_light.mask).Load(tile * 4); }
uint FFX_DNSR_Shadows_ReadTileMetaData(uint tile) { return heapBuffer(g_light.tiles).Load(tile * 4); }

float FFX_DNSR_Shadows_ReadPreviousDepth(int2 pixel)
{
    const Texture2D<float> depth = ResourceDescriptorHeap[g_rays.previousDepth];
    return depth.Load(int3(pixel, 0));
}

/// The motion of the nearest surface in the pixel's 2 x 2 block, so a moving object's edge takes its history along. The
/// header would ask the neighbouring threads (QuadReadAcross), but it numbers threads differently from shader model 6.6's
/// quads, and on Vulkan that needs an extension: so we read the textures, and its own search (below) finds only itself.
float2 FFX_DNSR_Shadows_ReadVelocity(int2 pixel)
{
    const Texture2D<float2> motion = ResourceDescriptorHeap[g_rays.motion];
    const int2 corner = pixel & ~1;
    int2 nearest = pixel;
    float nearestDepth = loadDepth(pixel);
    for (int i = 0; i < 4; ++i)
    {
        const int2 at = min(corner + int2(i & 1, i >> 1), viewSize() - 1);
        const float depth = loadDepth(at);
        if (depth > nearestDepth) // reversed Z
        {
            nearestDepth = depth;
            nearest = at;
        }
    }
    return motion.Load(int3(nearest, 0));
}

float3 FFX_DNSR_Shadows_ReadPreviousMomentsBuffer(int2 pixel)
{
    if (g_light.firstFrame != 0)
    {
        return float3(0, 0, 0); // no samples yet
    }
    const Texture2D<float3> moments = ResourceDescriptorHeap[g_light.previousMoments];
    return moments.Load(int3(pixel, 0));
}

float FFX_DNSR_Shadows_ReadHistory(float2 uv)
{
    const Texture2D<float2> history = ResourceDescriptorHeap[g_light.history];
    return history.SampleLevel(heapSampler(g_rays.linearSampler), uv, 0.0).x;
}

void FFX_DNSR_Shadows_WriteMetadata(uint tile, uint value)
{
    RWByteAddressBuffer tiles = ResourceDescriptorHeap[g_light.tilesStorage];
    tiles.Store(tile * 4, value);
}

/// Writes a pixel of a mean-and-variance texture; groups hang over the view's edge, where there's none.
void writePair(uint texture, uint2 pixel, float2 value)
{
    if (all(pixel < uint2(viewSize())))
    {
        RWTexture2D<float2> output = ResourceDescriptorHeap[texture];
        output[pixel] = value;
    }
}

void FFX_DNSR_Shadows_WriteReprojectionResults(uint2 pixel, float2 value)
{
    writePair(g_light.scratchStorage, pixel, value);
}

void FFX_DNSR_Shadows_WriteMoments(uint2 pixel, float3 value)
{
    if (all(pixel < uint2(viewSize())))
    {
        RWTexture2D<float3> output = ResourceDescriptorHeap[g_light.momentsStorage];
        output[pixel] = value;
    }
}

/// Heap index of the texture the current filter pass reads.
static uint g_filterInput;

float2 FFX_DNSR_Shadows_ReadInput(int2 pixel)
{
    const Texture2D<float2> input = ResourceDescriptorHeap[g_filterInput];
    return input.Load(int3(pixel, 0));
}

// Both headers define this function, for shaders that include one of them: one copy gets another name.
#define FFX_DNSR_Shadows_GetLinearDepth FFX_DNSR_Shadows_GetLinearDepthClassify
#define QuadReadAcrossX(value) (value) // see ReadVelocity
#define QuadReadAcrossY(value) (value)
#include "../external/ffx-shadows-dnsr/ffx_denoiser_shadows_tileclassification.h"
#undef QuadReadAcrossX
#undef QuadReadAcrossY
#undef FFX_DNSR_Shadows_GetLinearDepth
#include "../external/ffx-shadows-dnsr/ffx_denoiser_shadows_filter.h"

[numthreads(8, 8, 1)]
void csClassify(uint index : SV_GroupIndex, uint3 group : SV_GroupID)
{
    loadRayConstants();
    FFX_DNSR_Shadows_TileClassification(index, group.xy);
}

/// The first blur; its result is also what the next frame starts from.
[numthreads(8, 8, 1)]
void csFilter0(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID, uint3 id : SV_DispatchThreadID)
{
    loadRayConstants();
    g_filterInput = g_light.scratch;
    bool write;
    const float2 value = FFX_DNSR_Shadows_FilterSoftShadowsPass(group.xy, thread.xy, id.xy, write, 0, 1);
    if (write)
    {
        writePair(g_light.historyStorage, id.xy, value);
    }
}

[numthreads(8, 8, 1)]
void csFilter1(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID, uint3 id : SV_DispatchThreadID)
{
    loadRayConstants();
    g_filterInput = g_light.history;
    bool write;
    const float2 value = FFX_DNSR_Shadows_FilterSoftShadowsPass(group.xy, thread.xy, id.xy, write, 1, 2);
    if (write)
    {
        writePair(g_light.scratchStorage, id.xy, value);
    }
}

/// The last blur, into the texture lighting reads.
[numthreads(8, 8, 1)]
void csFilter2(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID, uint3 id : SV_DispatchThreadID)
{
    loadRayConstants();
    g_filterInput = g_light.scratch;
    bool write;
    const float2 value = FFX_DNSR_Shadows_FilterSoftShadowsPass(group.xy, thread.xy, id.xy, write, 2, 4);
    if (write && all(id.xy < uint2(viewSize())))
    {
        // Wins back some of the contrast the blurs took, as in AMD's sample.
        RWTexture2D<float> output = ResourceDescriptorHeap[g_light.resultStorage];
        output[id.xy] = pow(saturate(value.x), max(1.2 - value.y, 1.0));
    }
}

[numthreads(8, 8, 1)]
void csKeepDepth(uint3 id : SV_DispatchThreadID)
{
    loadRayConstants();
    if (all(id.xy < uint2(viewSize())))
    {
        RWTexture2D<float> output = ResourceDescriptorHeap[g_rays.previousDepthStorage];
        output[id.xy] = loadDepth(id.xy);
    }
}
