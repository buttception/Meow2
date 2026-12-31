// How much nebula lies in front of something that's drawn after the nebulas: see-through surfaces, particles, beams.
#ifndef MEOW2_NEBULA_SEEN_HLSLI
#define MEOW2_NEBULA_SEEN_HLSLI

/// The share of light from a point that gets through the nebulas in front of it. `index`: heap index of the depths
/// csMarch noted, 0 without nebulas; `uv`: where it's on the screen; `depth`: its view depth.
float nebulaThrough(uint index, float2 uv, float depth)
{
    if (index == 0)
    {
        return 1.0;
    }
    const Texture2D<float4> depths = ResourceDescriptorHeap[index];
    float2 size;
    depths.GetDimensions(size.x, size.y);
    // Where the cloud begins, where it ends as far as light goes, and how much it stops altogether.
    const float4 seen = depths.Load(int3(clamp(uv * size, 0.0, size - 1.0), 0));
    return exp(-seen.z * saturate((depth - seen.x) / max(seen.y - seen.x, 1e-3)));
}

#endif
