// The bindless contract (techstack.md §11): every shader includes this file.
//
// There's one binding layout in the whole engine: push constants, and the global descriptor heap. A shader reads the
// indices it needs from g_push and fetches its resources from the heap with the helpers below. Nothing else is bound,
// which is what lets a compute shader drive thousands of draws.
#ifndef MEOW2_COMMON_HLSLI
#define MEOW2_COMMON_HLSLI

#include "Meow2Shared.hlsli"

// Vulkan: push constants. D3D12: root constants in b0. The attribute is ignored when compiling for D3D12.
[[vk::push_constant]] ConstantBuffer<PushConstants> g_push : register(b0);

/// A raw buffer from the heap. Buffers are ByteAddressBuffers, so one heap slot type serves every struct.
ByteAddressBuffer heapBuffer(uint index)
{
    ByteAddressBuffer buffer = ResourceDescriptorHeap[index];
    return buffer;
}

/// A sampler from the sampler heap. Slot 0 is linear filtering with repeat addressing.
SamplerState heapSampler(uint index)
{
    SamplerState sampler = SamplerDescriptorHeap[index];
    return sampler;
}

/// The frame's constants.
FrameConstants frameConstants()
{
    const uint which = (g_push.frameBuffer & ~MEOW2_COATED_PASS) >> 16;
    return heapBuffer(g_push.frameBuffer & 0xFFFF).Load<FrameConstants>(which * sizeof(FrameConstants));
}

/// The current instance.
InstanceData instanceData()
{
    return heapBuffer(g_push.instanceBuffer).Load<InstanceData>(g_push.instance * sizeof(InstanceData));
}

/// The index of the instance an indirect draw (IndirectDraw) is for, from the vertex shader's SV_InstanceID. Vulkan's
/// SV_InstanceID includes the draw's first instance; D3D12's starts at 0 for every draw, so there the command signature
/// writes the index into g_push.instance instead.
uint indirectInstance(uint instanceId)
{
#ifdef __spirv__
    return instanceId;
#else
    return g_push.instance + instanceId;
#endif
}

/// Element `element` of an array of T in a buffer from the heap.
template <typename T>
T loadElement(uint bufferIndex, uint element)
{
    return heapBuffer(bufferIndex).Load<T>(element * sizeof(T));
}

/// A texture's UV after its KHR_texture_transform, stored as the two rows of a 2 × 3 matrix (MaterialData).
float2 transformUv(float4 row0, float4 row1, float2 uv)
{
    const float3 homogeneous = float3(uv, 1.0);
    return float2(dot(row0.xyz, homogeneous), dot(row1.xyz, homogeneous));
}

// HLSL's half of the size checks; BindlessLayout.h has the C++ half.
// A wrong size makes an array of negative length, a compile error: DXC has no global _Static_assert.
typedef uint Meow2CheckPushConstants[sizeof(PushConstants) == 16 ? 1 : -1];
typedef uint Meow2CheckFrameConstants[sizeof(FrameConstants) == 624 ? 1 : -1];
typedef uint Meow2CheckTemporalConstants[sizeof(TemporalConstants) == 144 ? 1 : -1];
typedef uint Meow2CheckCameraBlurConstants[sizeof(CameraBlurConstants) == 128 ? 1 : -1];
typedef uint Meow2CheckLookConstants[sizeof(LookConstants) == 112 ? 1 : -1];
typedef uint Meow2CheckRayShadowConstants[sizeof(RayShadowConstants) == 256 ? 1 : -1];
typedef uint Meow2CheckDeferredInputs[sizeof(DeferredInputs) == 48 ? 1 : -1];
typedef uint Meow2CheckScreenSpaceConstants[sizeof(ScreenSpaceConstants) == 304 ? 1 : -1];
typedef uint Meow2CheckFogConstants[sizeof(FogConstants) == 272 ? 1 : -1];
typedef uint Meow2CheckRayShadowLight[sizeof(RayShadowLight) == 96 ? 1 : -1];
typedef uint Meow2CheckProbeState[sizeof(ProbeState) == 48 ? 1 : -1];
typedef uint Meow2CheckProbeConstants[sizeof(ProbeConstants) == 224 ? 1 : -1];
typedef uint Meow2CheckVoxelBuildConstants[sizeof(VoxelBuildConstants) == 48 ? 1 : -1];
typedef uint Meow2CheckRayInstanceInputs[sizeof(RayInstanceInputs) == 32 ? 1 : -1];
typedef uint Meow2CheckInstanceData[sizeof(InstanceData) == 80 ? 1 : -1];
typedef uint Meow2CheckInstanceTransform[sizeof(InstanceTransform) == 96 ? 1 : -1];
typedef uint Meow2CheckInstanceInfo[sizeof(InstanceInfo) == 16 ? 1 : -1];
typedef uint Meow2CheckInstanceUpdate[sizeof(InstanceUpdate) == 112 ? 1 : -1];
typedef uint Meow2CheckSwarmPlacement[sizeof(SwarmPlacement) == 80 ? 1 : -1];
typedef uint Meow2CheckIndirectDraw[sizeof(IndirectDraw) == 32 ? 1 : -1];
typedef uint Meow2CheckPackedVertex[sizeof(PackedVertex) == 24 ? 1 : -1];
typedef uint Meow2CheckMaterialData[sizeof(MaterialData) == 272 ? 1 : -1];
typedef uint Meow2CheckMaterialCoating[sizeof(MaterialCoating) == 336 ? 1 : -1];
typedef uint Meow2CheckUiDraw[sizeof(UiDraw) == 32 ? 1 : -1];
typedef uint Meow2CheckDebugDisplay[sizeof(DebugDisplay) == 32 ? 1 : -1];
typedef uint Meow2CheckMeshDraw[sizeof(MeshDraw) == 144 ? 1 : -1];
typedef uint Meow2CheckMeshlet[sizeof(Meshlet) == 48 ? 1 : -1];
typedef uint Meow2CheckTaskItem[sizeof(TaskItem) == 16 ? 1 : -1];
typedef uint Meow2CheckCullConstants[sizeof(CullConstants) == 304 ? 1 : -1];
typedef uint Meow2CheckSkyConstants[sizeof(SkyConstants) == 384 ? 1 : -1];
typedef uint Meow2CheckStarData[sizeof(StarData) == 48 ? 1 : -1];

#endif
