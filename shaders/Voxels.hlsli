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

/// How far a surface may lie from its voxel's centre, along its normal, in voxels: a plane through a voxel is never
/// farther than half its diagonal.
static const float c_voxelPlaneReach = 0.875;

/// A surface's plane in a voxel: its normal as two 13-bit signed numbers (octahedral), its distance from the voxel's
/// centre along the normal (`plane`, in voxels) in 5 bits, and the top bit set, so nothing packs to 0, which stands for
/// "none yet". Kept in one word, so normal and distance always come from the same surface.
uint packVoxelNormal(float3 normal, float plane)
{
    float2 xy = normal.xy / (abs(normal.x) + abs(normal.y) + abs(normal.z));
    if (normal.z < 0.0)
    {
        xy = (1.0 - abs(xy.yx)) * float2(xy.x >= 0.0 ? 1.0 : -1.0, xy.y >= 0.0 ? 1.0 : -1.0);
    }
    const int2 axes = int2(round(clamp(xy, -1.0, 1.0) * 4095.0));
    const uint distance = uint(round(saturate(plane / (2.0 * c_voxelPlaneReach) + 0.5) * 31.0));
    return (uint(axes.x) & 0x1FFF) | ((uint(axes.y) & 0x1FFF) << 13) | (distance << 26) | 0x80000000u;
}

/// The plane's distance from the voxel's centre, in voxels, as packVoxelNormal() keeps it.
float unpackVoxelPlane(uint packed)
{
    return ((float((packed >> 26) & 31) / 31.0) - 0.5) * 2.0 * c_voxelPlaneReach;
}

/// The normal packVoxelNormal() keeps.
float3 unpackVoxelNormal(uint packed)
{
    const int2 axes = int2(int(packed << 19) >> 19, int(packed << 6) >> 19);
    float2 xy = max(float2(axes) / 4095.0, -1.0);
    const float z = 1.0 - abs(xy.x) - abs(xy.y);
    if (z < 0.0)
    {
        xy = (1.0 - abs(xy.yx)) * float2(xy.x >= 0.0 ? 1.0 : -1.0, xy.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(float3(xy, z));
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

/// The voxel's plane word, as packVoxelNormal() makes it.
uint voxelPlane(ProbeConstants probes, uint level, uint index)
{
    return heapBuffer(probes.voxels).Load(voxelWord(level, 1, index) * 4);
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
/// A voxel's surface is taken as the plane it keeps: the ray hits it where it crosses that plane inside the voxel, and
/// passes the voxel if it doesn't, so a surface is as large and as far as it really is, not a voxel larger. Probes
/// depend on that: their visibility test compares distances with how far a shaded point is, and a surface grown by a
/// voxel would light more than it should. Where surfaces facing different ways share a voxel (edges, thin walls), one
/// plane can't stand for them, so the ray hits where it enters it: no ray slips past a corner.
///
/// The voxel the ray starts in may hold the surface the ray starts from. A shadow ray (`shadow`) starts off the surface
/// and ignores it. Otherwise the plane tells which side of the surface the start is on: away from it, the voxel is
/// passed; into it, it's hit there. A ray that starts in a thin wall's voxel can't tell its side, so it's seen as
/// inside something solid (`behind`): a probe there is switched off rather than lighting both sides of the wall.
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
                const uint planeWord = voxelPlane(probes, level, index);
                float3 normal = unpackVoxelNormal(planeWord);
                const float plane = unpackVoxelPlane(planeWord);
                const bool thin = (word & MEOW2_VOXEL_THIN) != 0;
                const bool doubleSided = (word & MEOW2_VOXEL_DOUBLE_SIDED) != 0 || thin;
                const float facing = dot(normal, direction);
                // Where the ray leaves the voxel, and where it crosses the plane before that (from here, in metres).
                const float3 toWall = (float3(voxel) + float3(safe > 0.0) - place) * inverse;
                const float leave = max(min(min(toWall.x, toWall.y), toWall.z), 0.0) * at.size;
                const float above = dot(place - (float3(voxel) + 0.5), normal) - plane; // in voxels
                // A thin wall's two sides share the voxel and its one plane, which may be the far side: its near side
                // is taken where the ray enters, or a probe beside it would see through to the other side.
                const bool edge = (word & MEOW2_VOXEL_EDGE) != 0 && !thin;
                const bool exact = !thin && !edge;
                // An edge's voxel keeps the plane of one of its faces: a ray through that face hits it where it really
                // is, and one that misses it halfway through the voxel, on average where the other face is. Hit where
                // it entered, a probe beside an edge saw it a voxel nearer than a shaded point on it, took the point
                // for hidden, and corners went black (owner report). No further: a ray past the middle of a wall's
                // outer corner would see into the room.
                const float toPlane = abs(facing) > 1e-4 ? -above * at.size / facing : -1.0;
                const float crossing = exact ? clamp(toPlane, 0.0, leave)
                                             : (edge ? (toPlane >= 0.0 && toPlane <= leave ? toPlane : leave * 0.5) : 0.0);
                // Through the plane between entering and leaving (its sign changes), or into it from where it starts.
                const float beyond = above + facing * leave / at.size;
                bool counts = !exact || (above >= 0.0) != (beyond >= 0.0);
                bool inside = false;
                if (first)
                {
                    // Passed: by a shadow ray; by any ray through a double-sided surface it starts on; and by one that
                    // leaves the surface on the side it starts. Hit: by any other ray, a thin wall's as from inside.
                    counts = !shadow && (thin || (!doubleSided && (above >= 0.0) == (facing < 0.0) && (!exact || counts ||
                                                                                                      above < 0.0)));
                    inside = thin;
                }
                if (counts)
                {
                    hit.found = true;
                    hit.distance = max(t + crossing, 0.05 * at.size);
                    // An edge's one plane is one of its faces: a ray from beside the other face meets it from behind,
                    // though it comes from outside. Taken as hit from behind, it hid the block's faces from the probes
                    // beside it, and its corners went black (owner report). From the edge's own voxel it still is: a
                    // probe there is in the corner of a wall.
                    hit.behind = inside || (facing > 0.0 && !doubleSided && (!edge || first));
                    hit.normal = facing > 0.0 ? -normal : normal;
                    hit.color = unpackVoxelColor(word);
                    hit.glow = unpackVoxelGlow(heapBuffer(probes.voxels).Load(voxelWord(level, 2, index) * 4));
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
