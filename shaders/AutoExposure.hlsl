/// Automatic exposure: counts how bright the scene's pixels are, in steps of log2 luminance. The counts are read back by
/// the CPU (Renderer::AutoExposure), which picks the exposure the next frames are drawn with.
///
/// g_push.userData is the heap index of a buffer holding one HistogramConstants record (layout below; written by
/// AutoExposure.cpp).

#include "Common.hlsli"

/// The pass's inputs. 32 bytes.
struct HistogramConstants
{
    uint colorTexture;     ///< Heap index of the scene's HDR colour.
    uint output;           ///< Writable heap index of the histogram: MEOW2_EXPOSURE_BINS counts, cleared before.
    uint width;            ///< The texture's size in pixels.
    uint height;
    float inverseExposure; ///< 1 / the exposure the colour was drawn with: gives back the scene's own brightness.
    float minLog;          ///< log2 luminance where bin 1 starts; anything darker (black too) goes into bin 0.
    float binsPerStop;     ///< Bins per doubling of the luminance.
    float padding;
};

/// One group's counts, so the shared buffer sees one atomic add per bin and group instead of one per pixel.
groupshared uint s_bins[MEOW2_EXPOSURE_BINS];

/// The bin of a colour (linear, exposure included).
uint binOf(float3 color, HistogramConstants constants)
{
    const float luminance = dot(color, float3(0.2126, 0.7152, 0.0722)) * constants.inverseExposure;
    // Written so that a NaN fails it and counts as black.
    if (!(luminance > exp2(constants.minLog)))
    {
        return 0;
    }
    const float bin = (log2(luminance) - constants.minLog) * constants.binsPerStop;
    return 1 + uint(min(bin, float(MEOW2_EXPOSURE_BINS - 2)));
}

[numthreads(16, 16, 1)]
void csHistogram(uint3 group : SV_GroupID, uint3 id : SV_DispatchThreadID, uint index : SV_GroupIndex)
{
    // 256 threads and 256 bins: each thread clears one before counting, and adds one to the buffer after.
    s_bins[index] = 0;
    GroupMemoryBarrierWithGroupSync();

    const HistogramConstants constants = loadElement<HistogramConstants>(g_push.userData, 0);
    if (id.x < constants.width && id.y < constants.height)
    {
        const Texture2D<float4> color = ResourceDescriptorHeap[constants.colorTexture];
        InterlockedAdd(s_bins[binOf(color.Load(int3(id.xy, 0)).rgb, constants)], 1);
    }
    GroupMemoryBarrierWithGroupSync();

    if (s_bins[index] > 0)
    {
        RWByteAddressBuffer histogram = ResourceDescriptorHeap[constants.output];
        histogram.InterlockedAdd(index * 4, s_bins[index]);
    }
}
