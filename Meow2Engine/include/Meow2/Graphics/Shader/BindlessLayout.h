#pragma once

/// @file
/// @brief The C++ side of the bindless contract: the structs shared with HLSL, from `shaders/Meow2Shared.hlsli`.
///
/// That file is compiled by both languages, so a struct can't drift apart between them. This header supplies HLSL's
/// type names and checks the sizes, and `shaders/Common.hlsli` checks the same sizes on the HLSL side.
/// @see techstack.md §11, docs/wiki/Shaders.md

#include <Meow2/Math/Types.h>

#include <cstddef>
#include <cstdint>

namespace Meow2::Shader
{
/// @brief HLSL's `uint`, for the shared structs.
using uint = std::uint32_t;
/// @brief HLSL's `uint4`, for the shared structs. Plain data.
struct uint4
{
    std::uint32_t x = 0; ///< First.
    std::uint32_t y = 0; ///< Second.
    std::uint32_t z = 0; ///< Third.
    std::uint32_t w = 0; ///< Fourth.
};
/// @brief HLSL's `float2`, for the shared structs.
using float2 = Math::Vec2;
/// @brief HLSL's `float4`, for the shared structs.
using float4 = Math::Vec4;
/// @brief HLSL's `float4x4`, row-major on both sides (`-Zpr`), for the shared structs.
using float4x4 = Math::Mat4;

/// @cond
#define MEOW2_MATRIX(name) float4x4 name // a Mat4 is four rows already
#include "Meow2Shared.hlsli"
#undef MEOW2_MATRIX
/// @endcond

// C++'s half of the size checks; shaders/Common.hlsli has the HLSL half.
static_assert(sizeof(PushConstants) == 16, "16 bytes: Vulkan guarantees 128, and D3D12 root constants are costly");
static_assert(sizeof(FrameConstants) == 624);
static_assert(sizeof(TemporalConstants) == 144);
static_assert(sizeof(CameraBlurConstants) == 128);
static_assert(sizeof(LookConstants) == 112);
static_assert(sizeof(RayShadowConstants) == 256);
static_assert(sizeof(VertexInfluences) == 16);
static_assert(sizeof(MorphDelta) == 24);
static_assert(sizeof(DeformJoint) == 48);
static_assert(sizeof(ActiveMorph) == 8);
static_assert(sizeof(DeformConstants) == 80);
static_assert(sizeof(RayShadowLight) == 96);
static_assert(sizeof(ProbeState) == 48);
static_assert(sizeof(ProbeConstants) == 224);
static_assert(sizeof(VoxelBuildConstants) == 48);
static_assert(sizeof(VoxelWork) == 16);
static_assert(sizeof(ProbeChange) == 32);
static_assert(MEOW2_PROBES_PER_CASCADE == MEOW2_PROBES_X * MEOW2_PROBES_Y * MEOW2_PROBES_Z);
static_assert(sizeof(RayInstanceInputs) == 32);
static_assert(sizeof(LightData) == 80);
static_assert(sizeof(LightShadowHeader) == 16);
static_assert(sizeof(LightShadowFace) == 48);
static_assert(MEOW2_LIGHT_BIN_OFFSET == MEOW2_MAX_LIGHTS * sizeof(LightData));
static_assert(MEOW2_LIGHT_FOG_OFFSET == MEOW2_LIGHT_BIN_OFFSET + MEOW2_LIGHT_BINS * sizeof(uint));
static_assert(sizeof(FogConstants) == 272);
static_assert(sizeof(ShadowCascadeData) == 80);
static_assert(sizeof(ShadowConstants) == 352);
static_assert(sizeof(InstanceData) == 80);
static_assert(sizeof(InstanceTransform) == 96);
static_assert(sizeof(InstanceInfo) == 16);
static_assert(sizeof(InstanceUpdate) == 112);
static_assert(sizeof(SwarmPlacement) == 80);
static_assert(offsetof(InstanceUpdate, world0) == 16, "csScatter copies the transform from here");
static_assert(offsetof(FrameConstants, viewProjectionRelative) == 416);
static_assert(sizeof(IndirectDraw) == 32);
static_assert(offsetof(IndirectDraw, instance) == 0, "D3D12's command signature writes it first");
static_assert(offsetof(IndirectDraw, vertexCount) == 4, "Where the draw arguments start");
static_assert(sizeof(PackedVertex) == 24);
static_assert(sizeof(MaterialData) == 272);
static_assert(sizeof(MaterialCoating) == 336);
static_assert(sizeof(MaterialGlass) == 112);
static_assert(sizeof(MaterialGlow) == 48);
static_assert(sizeof(DeferredInputs) == 48);
static_assert(sizeof(ScreenSpaceConstants) == 304);
static_assert(sizeof(UiDraw) == 32);
static_assert(sizeof(DebugDisplay) == 32);
static_assert(sizeof(MeshDraw) == 144);
static_assert(sizeof(Meshlet) == 48);
static_assert(sizeof(TaskItem) == 16);
static_assert(sizeof(CullConstants) == 304);
static_assert(sizeof(SkyConstants) == 384);
static_assert(sizeof(StarData) == 48);
static_assert(offsetof(FrameConstants, cameraPosition) == 192);
static_assert(offsetof(InstanceData, material) == 64);
} // namespace Meow2::Shader
