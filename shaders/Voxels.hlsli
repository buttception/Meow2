// The scene as voxels, for tracing probe rays on GPUs without ray tracing (ProbeConstants::voxelLevels): how a voxel is
// stored, and a ray's march through the levels. Probes.hlsl builds the levels (csVoxelClear, csVoxelize,
// csVoxelDistance) and traces through them when SOFTWARE_TRACE is 1.
#ifndef MEOW2_VOXELS_HLSLI
#define MEOW2_VOXELS_HLSLI

#include "Common.hlsli"

/// The voxels along each axis of a level.
static const int3 c_voxelCounts = int3(MEOW2_VOXELS_X, MEOW2_VOXELS_Y, MEOW2_VOXELS_X);

/// A level's lowest voxel.
int3 voxelOrigin(VoxelLevel level)
{
    return int3(asint(level.originX), asint(level.originY), asint(level.originZ));
}

/// Where a voxel of a level is kept, 0 .. MEOW2_VOXELS_PER_LEVEL - 1.
uint voxelIndex(int3 voxel)
{
    return (uint(voxel.y) * MEOW2_VOXELS_X + uint(voxel.z)) * MEOW2_VOXELS_X + uint(voxel.x);
}

/// Where a word of a voxel is in ProbeConstants::voxels, in uints.
uint voxelWord(uint level, uint word, uint index)
{
    return (level * MEOW2_VOXEL_WORDS + word) * MEOW2_VOXELS_PER_LEVEL + index;
}

// ---- Packing -----------------------------------------------------------------------------------------------------

/// Where a voxel's faces are in ProbeConstants::voxels, in uints: MEOW2_VOXEL_FACES of them in a row, after the arrays of
/// colours and glows.
uint voxelFaces(uint level, uint index)
{
    return voxelWord(level, 2, 0) + index * MEOW2_VOXEL_FACES;
}

/// A colour 0..1 into 24 bits, with more steps for dark colours (the square root is kept).
uint packVoxelColor(float3 color)
{
    const uint3 steps = uint3(round(sqrt(saturate(color)) * 255.0));
    return steps.r | (steps.g << 8) | (steps.b << 16);
}

/// The inverse of packVoxelColor().
float3 unpackVoxelColor(uint packed)
{
    const float3 root = float3(packed & 255, (packed >> 8) & 255, (packed >> 16) & 255) / 255.0;
    return root * root;
}

/// Set in every face that's there.
static const uint c_faceUsed = 0x80000000u;

/// A surface's plane in a voxel, as a face keeps it. Which face says the axis the surface faces most, and which way
/// along it (axis * 2, + 1 for down it); this adds how far it leans towards the next two axes, 7 bits each, and its
/// distance from the voxel's centre along its normal, in 64ths of 2 voxels (6 bits), so a surface exactly between two
/// voxels stays there. The lowest 9 bits are for coverage: see csVoxelize.
uint packFace(float3 normal, float plane, uint axis)
{
    const float2 lean = float2(normal[(axis + 1) % 3], normal[(axis + 2) % 3]) / max(abs(normal[axis]), 1e-6);
    const uint2 steps = uint2(int2(round(clamp(lean, -1.0, 1.0) * 63.0)) + 63);
    const uint distance = uint(clamp(int(round(plane * 32.0)) + 32, 0, 63));
    return c_faceUsed | (steps.x << 9) | (steps.y << 16) | (distance << 23);
}

/// Which way packFace()'s face number `face` faces, not of unit length: 1 along its axis.
float3 unpackFaceDirection(uint packed, uint face)
{
    // Along the face's axis, then the two after it.
    const float3 turned = float3((face & 1) != 0 ? -1.0 : 1.0, (float((packed >> 9) & 127) - 63.0) / 63.0,
                                 (float((packed >> 16) & 127) - 63.0) / 63.0);
    return face < 2 ? turned.xyz : (face < 4 ? turned.zxy : turned.yzx);
}

/// The normal packFace() keeps for a voxel's face number `face`.
float3 unpackFaceNormal(uint packed, uint face)
{
    return normalize(unpackFaceDirection(packed, face));
}

/// The plane's distance from the voxel's centre along its normal, in voxels.
float unpackFacePlane(uint packed)
{
    return (float((packed >> 23) & 63) - 32.0) / 32.0;
}

/// Whether a face covers a point of its plane. `at` is the point in the voxel, 0..1. Coverage is a third of a voxel
/// fine; a point near two parts counts for both, so nothing slips between two surfaces that meet.
bool faceCovers(uint packed, uint face, float3 at)
{
    const float2 across = face < 2 ? at.yz : (face < 4 ? at.zx : at.xy); // the two axes after the face's
    const int2 low = clamp(int2(floor((across - 0.02) * 3.0)), 0, 2);
    const int2 high = clamp(int2(floor((across + 0.02) * 3.0)), 0, 2);
    const uint parts = (1u << (low.y * 3 + low.x)) | (1u << (low.y * 3 + high.x)) | (1u << (high.y * 3 + low.x)) |
                       (1u << (high.y * 3 + high.x));
    return (packed & parts) != 0;
}

/// Where a ray through a voxel crosses a face, in voxels from `from` (its place in the voxel, 0..1), or 1e6: it's along
/// the ray, or its plane is crossed outside the voxel (`leave` is where the ray leaves it) or beside the face.
float faceCrossing(uint packed, uint face, float3 outward, float3 from, float3 direction, float leave)
{
    const float facing = dot(outward, direction);
    if (abs(facing) < 1e-4)
    {
        return 1e6;
    }
    // Ahead of where the ray comes in and before where it leaves, each by a hundredth of a voxel more, measured across
    // the plane: for surfaces exactly between two voxels, also where the ray barely grazes them.
    const float above = dot(from - 0.5, outward) - unpackFacePlane(packed) * length(outward);
    const float beyond = above + facing * leave;
    const float side = facing > 0.0 ? 1.0 : -1.0;
    const float crossing = clamp(-above / facing, 0.0, leave);
    const bool crossed =
        above * side <= 0.01 && beyond * side >= -0.01 && faceCovers(packed, face, from + direction * crossing);
    return crossed ? crossing : 1e6;
}

/// A glow (linear, 0 and up) into 32 bits: three 9-bit numbers sharing a 5-bit exponent (as DXGI's RGB9E5). The
/// exponent is in the high bits, so of two glows InterlockedMax keeps the brighter, near enough.
uint packVoxelGlow(float3 glow)
{
    const float largest = max(max(glow.r, glow.g), glow.b);
    if (!(largest > 1e-6))
    {
        return 0;
    }
    const int exponent = clamp(int(floor(log2(largest))) + 1, -15, 16); // largest / 2^exponent in [0.5, 1)
    const float scale = exp2(float(-exponent)) * 511.0;
    const uint3 steps = uint3(min(round(max(glow, 0.0) * scale), 511.0));
    return (uint(exponent + 15) << 27) | (steps.r << 18) | (steps.g << 9) | steps.b;
}

/// The inverse of packVoxelGlow().
float3 unpackVoxelGlow(uint packed)
{
    if (packed == 0)
    {
        return 0.0;
    }
    const float scale = exp2(float(int(packed >> 27) - 15)) / 511.0;
    return float3((packed >> 18) & 511, (packed >> 9) & 511, packed & 511) * scale;
}

// ---- Marching ----------------------------------------------------------------------------------------------------

/// What a ray found in the voxels.
struct VoxelHit
{
    bool found;     ///< A surface.
    float distance; ///< How far along the ray it starts.
    bool behind;    ///< Seen from behind (never for double-sided surfaces): the ray started inside something solid.
    bool exact;     ///< Hit on a face; otherwise somewhere in a voxel of too many surfaces, with no plane to trust.
    float3 normal;  ///< Facing where the ray came from.
    float3 color;   ///< Its base colour.
    float3 glow;    ///< What it glows with.
};

/// The distance kept for a voxel, in voxels: to the nearest that a surface goes through, up to MEOW2_VOXEL_FAR.
uint voxelDistance(ProbeConstants probes, uint level, uint index)
{
    const uint at = level * MEOW2_VOXELS_PER_LEVEL + index;
    return (heapBuffer(probes.voxelDistances).Load((at / 4) * 4) >> ((at % 4) * 8)) & 255;
}

/// The finest built level with a point inside it, or MEOW2_PROBE_CASCADES for none.
uint voxelLevelAt(ProbeConstants probes, float3 position, uint from)
{
    for (uint level = from; level < MEOW2_PROBE_CASCADES; ++level)
    {
        const VoxelLevel at = probes.voxelLevels[level];
        const float3 place = position / at.size - float3(voxelOrigin(at));
        if (((probes.voxelsReady >> level) & 1u) != 0 && all(place >= 0.0) && all(place < float3(c_voxelCounts)))
        {
            return level;
        }
    }
    return MEOW2_PROBE_CASCADES;
}

/// The first surface along a ray, through the voxel levels: it leaps over empty space by the distances, steps voxel by
/// voxel near surfaces, and moves to a coarser level where it leaves a finer one. Past the coarsest, nothing.
///
/// In a full voxel the ray hits the first of its faces whose plane it crosses inside the voxel, where the face covers it.
/// So surfaces are as large and as far away as they really are, also at the edges of a block and on both sides of a wall
/// thinner than a voxel. Probes depend on that: they compare distances with how far a shaded point is, and keep the
/// plane of the nearest surface. With one plane for all of a voxel's surfaces, points beside edges were taken for hidden
/// and went black (owner report). A ray that crosses none goes on, except in a voxel with more surfaces than faces
/// (MEOW2_VOXEL_MIXED): it's hit halfway, or light would slip through.
///
/// A shadow ray (`shadow`) starts off its surface and ignores the voxel it starts in.
VoxelHit marchVoxels(ProbeConstants probes, float3 origin, float3 direction, float reach, bool shadow)
{
    VoxelHit hit = (VoxelHit)0;
    uint level = voxelLevelAt(probes, origin, 0);
    if (level >= MEOW2_PROBE_CASCADES)
    {
        return hit;
    }
    // No division by 0: a direction along an axis gets a tiny positive part there, used for its side as well, or a
    // step to the next voxel would come out 0 or below and the ray would stand still.
    const float3 safe = select(abs(direction) < 1e-6, float3(1e-6, 1e-6, 1e-6), direction);
    const float3 inverse = 1.0 / safe;
    const float widest = max(max(abs(direction.x), abs(direction.y)), abs(direction.z));
    float t = 0.0;
    bool first = true;
    for (uint step = 0; step < 256; ++step)
    {
        const VoxelLevel at = probes.voxelLevels[level];
        const float3 place = (origin + direction * t) / at.size - float3(voxelOrigin(at));
        if (any(place < 0.0) || any(place >= float3(c_voxelCounts)))
        {
            // Out of this level: on in a coarser one, where the ray is now.
            level = voxelLevelAt(probes, origin + direction * t, level + 1);
            if (level >= MEOW2_PROBE_CASCADES)
            {
                return hit;
            }
            continue;
        }
        const int3 voxel = min(int3(floor(place)), c_voxelCounts - 1);
        const uint index = voxelIndex(voxel);
        const uint distance = voxelDistance(probes, level, index);
        if (distance >= 2)
        {
            // Nothing within distance - 1 voxels along any axis: leap that far, but not out of the level, whose
            // distances know nothing of what's beyond it.
            const float3 toEdge = (float3(safe > 0.0) * float3(c_voxelCounts) - place) * inverse;
            t += min(float(distance - 1) / widest, min(min(toEdge.x, toEdge.y), toEdge.z) + 1e-3) * at.size;
        }
        else
        {
            const uint word = distance == 0 ? heapBuffer(probes.voxels).Load(voxelWord(level, 0, index) * 4) : 0;
            if ((word & MEOW2_VOXEL_OCCUPIED) != 0)
            {
                const float3 toWall = (float3(voxel) + float3(safe > 0.0) - place) * inverse;
                const float leave = max(min(min(toWall.x, toWall.y), toWall.z), 0.0); // in voxels, like all here
                const float3 inside = place - float3(voxel);
                const uint faces = voxelFaces(level, index) * 4;
                const uint3 lower = heapBuffer(probes.voxels).Load3(faces);
                const uint3 upper = heapBuffer(probes.voxels).Load3(faces + 12);
                // A bit per face that's there: mostly one or two.
                uint left = dot(uint3(lower != 0), uint3(1, 2, 4)) | dot(uint3(upper != 0), uint3(8, 16, 32));
                left = shadow && first ? 0 : left;
                float nearest = 1e6;
                float3 normal = -direction;
                bool behind = false;
                while (left != 0)
                {
                    const uint face = firstbitlow(left);
                    left &= left - 1;
                    const uint packed = face < 3 ? lower[face] : upper[face - 3];
                    const float3 outward = unpackFaceDirection(packed, face);
                    const float crossing = faceCrossing(packed, face, outward, inside, direction, leave);
                    if (crossing < nearest)
                    {
                        nearest = crossing;
                        behind = dot(outward, direction) > 0.0;
                        normal = behind ? -outward : outward;
                    }
                }
                const bool exact = nearest < 1e5;
                // and()/or() rather than && and ||: DXC v1.9.2609 crashes on those here in unoptimised DXIL.
                const bool guessed = and(!first, (word & MEOW2_VOXEL_MIXED) != 0);
                if (or(exact, guessed))
                {
                    hit.found = true;
                    hit.exact = exact;
                    hit.distance = max(t + (exact ? nearest : leave * 0.5) * at.size, 0.0);
                    hit.behind = behind && (word & MEOW2_VOXEL_DOUBLE_SIDED) == 0;
                    hit.normal = normalize(normal);
                    hit.color = unpackVoxelColor(word);
                    hit.glow = unpackVoxelGlow(heapBuffer(probes.voxels).Load(voxelWord(level, 1, index) * 4));
                    return hit;
                }
            }
            // To the next voxel: where the ray leaves this one.
            const float3 toWall = (float3(voxel) + float3(safe > 0.0) - place) * inverse;
            t += max(min(min(toWall.x, toWall.y), toWall.z), 0.0) * at.size + 1e-4 * at.size;
        }
        first = false;
        if (t > reach)
        {
            return hit;
        }
    }
    return hit;
}

#endif
