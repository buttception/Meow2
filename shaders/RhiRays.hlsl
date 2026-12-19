// Tests of ray queries (RhiDrawTests.cpp): traces rays along +Z against the scene structure in heap slot
// g_push.userData, one per cell of an 8 × 8 grid over -1..1 in X and Y, and writes what each one hits to the buffer in
// slot g_push.instance: InstanceID() + 1, or 0 for a miss. See-through (non-opaque) candidates are skipped.
#include "Common.hlsli"

[numthreads(8, 8, 1)]
void csTrace(uint3 id : SV_DispatchThreadID)
{
    RaytracingAccelerationStructure scene = ResourceDescriptorHeap[g_push.userData];
    RWByteAddressBuffer results = ResourceDescriptorHeap[g_push.instance];

    RayDesc ray;
    ray.Origin = float3((float2(id.xy) + 0.5) / 4.0 - 1.0, -1.0);
    ray.Direction = float3(0, 0, 1);
    ray.TMin = 0;
    ray.TMax = 100;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(scene, RAY_FLAG_NONE, 0xFF, ray);
    while (query.Proceed())
    {
    }
    const uint hit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? query.CommittedInstanceID() + 1 : 0;
    results.Store((id.y * 8 + id.x) * 4, hit);
}
