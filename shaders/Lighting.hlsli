// Metallic-roughness shading, shared by the forward path (GpuDriven.hlsl's psMain) and the deferred one (Deferred.hlsl's
// psLighting), so both light a surface with exactly the same maths: Cook-Torrance with GGX, the sun, and the sky's
// image-based light (or a flat sky and ground colour without a sky). Also the one function that turns a pixel's depth
// back into a position, used by deferred lighting and by Meow2Renderer's Position debug view.
#ifndef MEOW2_LIGHTING_HLSLI
#define MEOW2_LIGHTING_HLSLI

#include "Common.hlsli"
#include "Atmosphere.hlsli" // c_pi, the sky lookups
#include "Probes.hlsli"
#include "SoftShadows.hlsli"

/// What shading needs to know about a surface at a pixel: what a G-buffer stores, plus the position (which deferred
/// rebuilds from depth instead of storing).
struct Surface
{
    float3 baseColor; ///< Linear base colour.
    float metallic;   ///< 0..1.
    float roughness;  ///< Perceptual roughness, already clamped to 0.045..1.
    float occlusion;  ///< Ambient occlusion, 0..1.
    float3 emissive;  ///< Emitted light, linear.
    float3 normal;    ///< Unit shading normal, facing the viewer's side.
    float3 position;  ///< In the instances' space (camera relative).
    uint2 pixel;      ///< The pixel it's seen at: picks the tile its point and spot lights are listed in.
    // What a coated material changes (MaterialCoating); clearCoating() sets what every other surface has.
    float3 f0;            ///< What a non-metal reflects head on: 0.04.
    float f90;            ///< And at grazing angles: 1.
    float coat;           ///< A clear layer on top, 0..1.
    float coatRoughness;  ///< Its perceptual roughness, 0.045..1.
    float3 coatNormal;    ///< Its unit normal.
    float3 sheenColor;    ///< The light fibres standing up from the surface scatter; black: none.
    float sheenRoughness; ///< How spread out: 0.1..1.
    float transmission;   ///< Glass: how much of the light that enters passes through instead of scattering back, 0..1.
};

/// Makes a surface plain: no coat, no sheen, the usual reflections, nothing passing through. The compiler then drops all of their maths.
void clearCoating(inout Surface surface)
{
    surface.f0 = float3(0.04, 0.04, 0.04);
    surface.f90 = 1.0;
    surface.coat = 0.0;
    surface.coatRoughness = 0.045;
    surface.coatNormal = surface.normal;
    surface.sheenColor = 0.0;
    surface.sheenRoughness = 1.0;
    surface.transmission = 0.0;
}

/// The parts of a pixel's light, before exposure; the sum (plus emissive) is its colour. Debug views show them apart.
struct LightTerms
{
    float3 sunDiffuse;     ///< Sunlight entering the surface.
    float3 sunSpecular;    ///< Sunlight reflected off it.
    float3 ambientDiffuse; ///< Light from the surroundings, entering.
    float3 ambientSpecular; ///< Light from the surroundings, reflected.
    float3 localDiffuse;   ///< Light from point and spot lights, entering.
    float3 localSpecular;  ///< Light from point and spot lights, reflected.
    float3 sun;            ///< The sun's light reaching the ground (after the atmosphere).
    float3 skyDiffuse;     ///< The surroundings' diffuse light in the normal's direction, before the surface's colour.
    float3 bounced;        ///< The part of skyDiffuse that comes from the light probes; 0 without them.
    float3 view;           ///< Unit vector towards the camera.
    float nDotL;           ///< Normal · sun.
    float nDotV;           ///< Normal · view.
    float nDotH;           ///< Normal · half vector.
    float vDotH;           ///< View · half vector.
    float alpha;           ///< roughness².
    float f90;             ///< What the surface reflects at grazing angles.
    float underCoat;       ///< How much light gets through the clear coat, there and back; 1 without one.
    float underSheen;      ///< How much the sheen leaves for what's under it; 1 without one.
};

/// GGX (Trowbridge-Reitz) normal distribution: how many microfacets face along the half vector.
float distributionGgx(float nDotH, float alpha)
{
    const float alpha2 = alpha * alpha;
    const float d = nDotH * nDotH * (alpha2 - 1.0) + 1.0;
    return alpha2 / (c_pi * d * d);
}

/// Height-correlated Smith visibility for GGX, with the 1 / (4 n·l n·v) of the specular term folded in.
float visibilitySmithGgx(float nDotL, float nDotV, float alpha)
{
    const float alpha2 = alpha * alpha;
    const float lightTerm = nDotV * sqrt(nDotL * nDotL * (1.0 - alpha2) + alpha2);
    const float viewTerm = nDotL * sqrt(nDotV * nDotV * (1.0 - alpha2) + alpha2);
    return 0.5 / max(lightTerm + viewTerm, 1e-5);
}

/// Schlick's Fresnel: reflectance rises towards 1 at grazing angles.
float3 fresnelSchlick(float3 f0, float f90, float vDotH)
{
    return f0 + (f90 - f0) * pow(1.0 - vDotH, 5.0);
}

/// The sheen's highlight (KHR_materials_sheen): Charlie's distribution of fibres, brightest at a right angle to the
/// normal, with Ashikhmin's simple visibility.
float sheenLobe(float nDotL, float nDotV, float nDotH, float roughness)
{
    const float inverse = 1.0 / (roughness * roughness);
    const float sine2 = max(1.0 - nDotH * nDotH, 1e-4);
    const float distribution = (2.0 + inverse) * pow(sine2, inverse * 0.5) / (2.0 * c_pi);
    return distribution / (4.0 * max(nDotL + nDotV - nDotL * nDotV, 1e-4));
}

/// How much of the light from all around a white sheen reflects towards the viewer: a fit of sheenLobe() summed over the
/// hemisphere, within 0.035 of it for roughness 0.1..1.
float sheenAlbedo(float nDotV, float roughness)
{
    const float4 powers = float4(1.0, roughness, roughness * roughness, 1.0 / roughness);
    const float constant = dot(powers, float4(0.3748, -1.8260, 0.8463, 0.0955));
    const float slope = dot(powers, float4(0.1328, -1.2813, 0.7503, -1.2200));
    const float curve = dot(powers, float4(-0.2764, 2.0918, -1.3521, -0.2155));
    return min(exp(constant + slope * nDotV + curve * nDotV * nDotV), 1.0);
}

/// Karis' analytic fit of the split-sum environment BRDF, for the ambient specular without a lookup texture.
float3 environmentBrdf(float3 f0, float f90, float nDotV, float roughness)
{
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    const float4 r = roughness * c0 + c1;
    const float a004 = min(r.x * r.x, exp2(-9.28 * nDotV)) * r.x + r.y;
    const float2 scaleBias = float2(-1.04, 1.04) * a004 + r.zw;
    return f0 * scaleBias.x + f90 * scaleBias.y;
}

/// Irradiance from the sky in a normal's direction: its 9 spherical-harmonic coefficients (already convolved with
/// the cosine lobe by Sky.hlsl's csIrradiance) evaluated there.
float3 skyIrradiance(uint buffer, float3 n)
{
    const ByteAddressBuffer coefficients = heapBuffer(buffer);
    const float basis[9] = {0.282095,
                            0.488603 * n.y,
                            0.488603 * n.z,
                            0.488603 * n.x,
                            1.092548 * n.x * n.y,
                            1.092548 * n.y * n.z,
                            0.315392 * (3.0 * n.z * n.z - 1.0),
                            1.092548 * n.x * n.z,
                            0.546274 * (n.x * n.x - n.y * n.y)};
    float3 irradiance = 0.0;
    for (uint k = 0; k < 9; ++k)
    {
        irradiance += coefficients.Load<float4>(k * 16).rgb * basis[k];
    }
    return max(irradiance, 0.0);
}

/// The light the whole sky sends to a surface facing one way, over pi.
float3 skyDiffuseTowards(FrameConstants frame, float3 normal)
{
    return frame.environmentMap != 0 ? skyIrradiance(frame.irradianceBuffer, normal) / c_pi
                                     : lerp(frame.groundColor.rgb, frame.skyColor.rgb, normal.y * 0.5 + 0.5);
}

/// The light the sky sends from one direction, blurred for a surface's roughness; a sky and a ground colour without one.
float3 skyReflection(FrameConstants frame, float3 direction, float roughness)
{
    if (frame.environmentMap == 0)
    {
        return lerp(frame.groundColor.rgb, frame.skyColor.rgb, direction.y * 0.5 + 0.5);
    }
    Texture2D<float4> environment = ResourceDescriptorHeap[frame.environmentMap];
    const float lod = roughness * float(frame.environmentLevels - 1);
    return environment.SampleLevel(heapSampler(frame.environmentSampler), octahedralUv(direction), lod).rgb;
}

/// How much of a cascade's map at a point is lit (1) or in shadow (0), filtered over the texels around it.
///
/// The point is pushed out along its normal by about a texel first (normal-offset bias): a surface facing the sun at
/// a grazing angle would otherwise shadow itself in stripes (shadow acne), since its own depth is stored at the
/// map's coarser resolution. Then a 3 × 3 tent filter over 4 × 4 texels: each texel is compared with the point's
/// depth (reversed Z: a caster nearer the sun has the larger depth), and the comparisons are weighted so the edge is
/// smooth and moves smoothly as the point does.
float sharpShadowCascade(ShadowConstants shadows, uint index, float3 position, float3 normal)
{
    const ShadowCascadeData cascade = shadows.cascades[index];
    const float3 offset = position + normal * cascade.texelSize * 1.5;
    const float4 clip = mul(float4(offset, 1.0), MEOW2_ROWS(cascade, viewProjection));
    const float2 uv = float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0))
    {
        return 1.0; // outside the cascade's box: nothing known, lit
    }
    const float depth = clip.z + shadows.depthBias;
    const Texture2D<float> map = ResourceDescriptorHeap[NonUniformResourceIndex(cascade.depthTexture)];
    const float size = float(shadows.resolution);
    const float2 texel = uv * size - 0.5;
    const int2 base = int2(floor(texel)) - 1;
    const float2 f = frac(texel);
    // Tent weights along each axis for the 4 texels: (1 − f, 1, 1, f) / 3.
    const float4 wx = float4(1.0 - f.x, 1.0, 1.0, f.x) / 3.0;
    const float4 wy = float4(1.0 - f.y, 1.0, 1.0, f.y) / 3.0;
    float lit = 0.0;
    [unroll]
    for (int y = 0; y < 4; ++y)
    {
        [unroll]
        for (int x = 0; x < 4; ++x)
        {
            const int2 at = clamp(base + int2(x, y), 0, int(shadows.resolution) - 1);
            const float stored = map.Load(int3(at, 0));
            lit += (depth >= stored ? 1.0 : 0.0) * wx[x] * wy[y];
        }
    }
    return lit;
}

/// How much of a cascade's map at a point is lit: with sharp edges, or soft ones when the sun has a size.
float sampleShadowCascade(FrameConstants frame, ShadowConstants shadows, uint index, float3 position, float3 normal,
                          uint2 pixel)
{
    return shadows.sunTangent > 0.0
               ? softShadowCascade(shadows, index, position, normal, frame.sunDirection.xyz, pixel)
               : sharpShadowCascade(shadows, index, position, normal);
}

/// Which cascade covers a point: the first whose far split is beyond the point's view distance; count when none does.
uint shadowCascadeIndex(FrameConstants frame, ShadowConstants shadows, float3 position)
{
    const float viewZ = mul(float4(position, 1.0), MEOW2_ROWS(frame, view)).z;
    for (uint i = 0; i < shadows.count; ++i)
    {
        if (viewZ < shadows.cascades[i].splitFar)
        {
            return i;
        }
    }
    return shadows.count;
}

/// How much sunlight reaches a point: 1 lit, 0 in the sun's shadow. The cascade is picked by the point's distance from
/// the camera; near a cascade's far end it blends into the next, so the change of resolution doesn't show as a line;
/// past the last, the shadow fades out.
float sunShadow(FrameConstants frame, float3 position, float3 normal, uint2 pixel)
{
    float traced;
    if (tracedShadow(0, pixel, traced))
    {
        return traced;
    }
    if (frame.shadowBuffer == 0)
    {
        return 1.0;
    }
    const ShadowConstants shadows = loadElement<ShadowConstants>(frame.shadowBuffer, 0);
    const uint index = shadowCascadeIndex(frame, shadows, position);
    if (index >= shadows.count)
    {
        return 1.0;
    }
    const ShadowCascadeData cascade = shadows.cascades[index];
    const float viewZ = mul(float4(position, 1.0), MEOW2_ROWS(frame, view)).z;
    const float band = (cascade.splitFar - cascade.splitNear) * shadows.blend;
    const float toEnd = (cascade.splitFar - viewZ) / max(band, 1e-4);
    float shadow = sampleShadowCascade(frame, shadows, index, position, normal, pixel);
    if (toEnd < 1.0)
    {
        // The last few percent of the cascade: mix in the next one, or, after the last, no shadow at all.
        const float next = index + 1 < shadows.count
                               ? sampleShadowCascade(frame, shadows, index + 1, position, normal, pixel)
                               : 1.0;
        shadow = lerp(next, shadow, saturate(toEnd));
    }
    return shadow;
}

/// The first and last light (low and high 16 bits) that reach a point's slice of view depth. Past the farthest light's
/// reach that's the last slice: suns reach on, and the others fade to nothing by themselves.
uint lightBinRange(FrameConstants frame, float3 position)
{
    const float viewZ = mul(float4(position, 1.0), MEOW2_ROWS(frame, view)).z;
    const float bin = viewZ * frame.lightBinScale;
    return heapBuffer(frame.lightBuffer)
        .Load(MEOW2_LIGHT_BIN_OFFSET + uint(clamp(bin, 0.0, float(MEOW2_LIGHT_BINS - 1))) * 4);
}

/// A tile's lights among 32 × word onwards, without those outside the range a depth bin gives.
uint lightMask(FrameConstants frame, uint2 pixel, uint word, uint first, uint last)
{
    const uint2 tile = pixel / MEOW2_LIGHT_TILE_SIZE;
    const uint index = (tile.y * frame.lightTilesWide + tile.x) * frame.lightTileWords + word;
    uint mask = heapBuffer(frame.lightTiles).Load(index * 4);
    const uint base = word * 32;
    if (first > base)
    {
        mask &= 0xFFFFFFFFu << (first - base);
    }
    if (last < base + 31)
    {
        mask &= 0xFFFFFFFFu >> (base + 31 - last);
    }
    return mask;
}

/// A light's brightness at a distance (squared): the inverse square law, faded smoothly to nothing at the light's range
/// (Karis 2013), so culling by range can't show.
float lightFalloff(float distance2, float range)
{
    const float ratio = distance2 / (range * range);
    const float window = saturate(1.0 - ratio * ratio);
    return window * window / max(distance2, 1e-4); // closer than 1 cm counts as 1 cm: no infinite light
}

/// Heap indices of what ScreenSpace.hlsl worked out for the opaque surface in each pixel, while a pass may read it: only
/// deferred lighting sets them. 0: the surface is lit as if nothing around it were known.
static uint g_occlusion = 0;
static uint g_reflections = 0;

/// Lets this pixel's lighting read what earlier passes found out for its opaque surface.
void useScreenResults(DeferredInputs inputs)
{
    g_rayShadows = inputs.rayShadows;
    g_occlusion = inputs.occlusion;
    g_reflections = inputs.reflections;
}

/// How much of a surface's reflection is left when only `open` of the light from all around reaches it: a smooth one
/// loses less, since it looks one way only (Lagarde and de Rousiers 2014).
float reflectionOcclusion(float nDotV, float open, float roughness)
{
    return saturate(pow(nDotV + open, exp2(-16.0 * roughness - 1.0)) - 1.0 + open);
}

/// Occlusion with the light that bounces between the surfaces of a corner given back: bright ones stay brighter and keep
/// their colour (Jimenez et al. 2016, a fit to path-traced pictures).
float3 occlusionWithBounces(float open, float3 color)
{
    const float3 a = 2.0404 * color - 0.3324;
    const float3 b = -4.7951 * color + 0.6417;
    const float3 c = 2.7552 * color + 0.6903;
    return max(open, ((open * a + b) * open + c) * open);
}

/// Whether anything lies on top of a surface: a clear coat or a sheen.
bool hasLayers(Surface surface)
{
    return surface.coat > 0.0 || any(surface.sheenColor > 0.0);
}

/// The part of the light arriving from one direction that a surface's layers reflect to the viewer (their N · L is
/// included).
float3 layerReflection(Surface surface, LightTerms terms, float3 direction)
{
    const float3 halfway = normalize(terms.view + direction);
    float3 reflected = 0.0;
    if (any(surface.sheenColor > 0.0))
    {
        const float nDotL = saturate(dot(surface.normal, direction));
        reflected = surface.sheenColor * terms.underCoat * nDotL *
                    sheenLobe(nDotL, terms.nDotV, saturate(dot(surface.normal, halfway)), surface.sheenRoughness);
    }
    if (surface.coat > 0.0)
    {
        const float alpha = surface.coatRoughness * surface.coatRoughness;
        const float nDotL = saturate(dot(surface.coatNormal, direction));
        const float nDotV = max(dot(surface.coatNormal, terms.view), 1e-4);
        reflected += surface.coat * nDotL *
                     fresnelSchlick(float3(0.04, 0.04, 0.04), 1.0, saturate(dot(terms.view, halfway))) *
                     distributionGgx(saturate(dot(surface.coatNormal, halfway)), alpha) *
                     visibilitySmithGgx(nDotL, nDotV, alpha);
    }
    return reflected;
}

/// Adds the point and spot lights that reach a surface: the sun's maths, each with its own direction and falloff.
void addLocalLights(FrameConstants frame, Surface surface, float3 diffuseColor, float3 f0, inout LightTerms terms)
{
    terms.localDiffuse = 0.0;
    terms.localSpecular = 0.0;
    if (frame.lightCount == 0)
    {
        return;
    }
    const uint range = lightBinRange(frame, surface.position);
    const uint first = range & 0xFFFF;
    const uint last = range >> 16;
    if (first > last)
    {
        return;
    }
    for (uint word = first / 32; word <= last / 32; ++word)
    {
        uint mask = lightMask(frame, surface.pixel, word, first, last);
        while (mask != 0)
        {
            const uint bit = firstbitlow(mask);
            mask &= mask - 1; // drops that bit
            const LightData light = loadElement<LightData>(frame.lightBuffer, word * 32 + bit);
            const float3 toLight = light.position.xyz - surface.position;
            const float distance2 = dot(toLight, toLight);
            const float3 direction = toLight / sqrt(max(distance2, 1e-8));
            const float nDotL = saturate(dot(surface.normal, direction));
            float reach = nDotL;
            if (surface.coat > 0.0)
            {
                reach = max(reach, saturate(dot(surface.coatNormal, direction))); // the coat may face it more
            }
            float brightness = lightFalloff(distance2, light.position.w) * reach;
            if (light.direction.w > -1.5)
            {
                const float cone =
                    saturate((dot(-direction, light.direction.xyz) - light.direction.w) * light.bounds.w);
                brightness *= cone * cone;
            }
            if (brightness <= 0.0)
            {
                continue;
            }
            brightness *= localLightShadow(frame, light, surface.position, surface.normal, surface.pixel);
            if (brightness <= 0.0)
            {
                continue;
            }
            const float3 halfway = normalize(terms.view + direction);
            const float nDotH = saturate(dot(surface.normal, halfway));
            const float3 fresnel = fresnelSchlick(f0, terms.f90, saturate(dot(terms.view, halfway)));
            float3 arriving = light.color.rgb * brightness;
            if (hasLayers(surface))
            {
                const float3 straight = arriving / reach; // as if it came straight down
                terms.localSpecular += layerReflection(surface, terms, direction) * straight;
                arriving = straight * nDotL * terms.underCoat * terms.underSheen;
            }
            terms.localDiffuse += (1.0 - fresnel) * diffuseColor / c_pi * arriving;
            terms.localSpecular += fresnel * distributionGgx(nDotH, terms.alpha) *
                                   visibilitySmithGgx(nDotL, terms.nDotV, terms.alpha) * arriving;
        }
    }
}

/// The sun's light above a surface, before shadows. With a sky it has crossed the atmosphere: reddened and dimmed when
/// the sun is low.
float3 sunlight(FrameConstants frame)
{
    float3 sun = frame.sunColor.rgb * frame.sunDirection.w;
    if (frame.transmittanceLut != 0) // none in space: no air to cross
    {
        sun *= sampleTransmittance(frame.transmittanceLut, frame.environmentSampler,
                                   viewHeightFromAltitude(frame.groundColor.w), frame.sunDirection.y);
    }
    return sun;
}

/// Lights a surface: Cook-Torrance, Lambert diffuse for the light that enters the surface, GGX specular for what
/// reflects off it. Metals have no diffuse and tint their reflection; dielectrics reflect 4 % at normal incidence, unless
/// a coating says otherwise. A sheen and then a clear coat lie on top: what they reflect is taken from what's under them.
LightTerms lightSurface(FrameConstants frame, Surface surface)
{
    LightTerms terms;
    terms.alpha = surface.roughness * surface.roughness;
    const float3 diffuseColor = surface.baseColor * (1.0 - surface.metallic) * (1.0 - surface.transmission);
    const float3 f0 = lerp(surface.f0, surface.baseColor, surface.metallic);
    const float3 normal = surface.normal;

    terms.view = normalize(frame.cameraPosition.xyz - surface.position);
    const float3 light = frame.sunDirection.xyz;
    const float3 halfway = normalize(terms.view + light);
    terms.nDotV = max(dot(normal, terms.view), 1e-4);
    terms.nDotL = saturate(dot(normal, light));
    terms.nDotH = saturate(dot(normal, halfway));
    terms.vDotH = saturate(dot(terms.view, halfway));

    terms.f90 = lerp(surface.f90, 1.0, surface.metallic);
    terms.underCoat = 1.0;
    terms.underSheen = 1.0;
    float3 coatReflectance = 0.0;
    float coatNDotV = 1.0;
    if (surface.coat > 0.0)
    {
        coatNDotV = max(dot(surface.coatNormal, terms.view), 1e-4);
        coatReflectance = surface.coat * fresnelSchlick(float3(0.04, 0.04, 0.04), 1.0, coatNDotV);
        terms.underCoat = 1.0 - coatReflectance.x;
    }
    const float strongestSheen = max(surface.sheenColor.r, max(surface.sheenColor.g, surface.sheenColor.b));
    float sheenReflectance = 0.0;
    if (strongestSheen > 0.0)
    {
        sheenReflectance = sheenAlbedo(terms.nDotV, surface.sheenRoughness);
        terms.underSheen = 1.0 - min(strongestSheen, 1.0) * sheenReflectance;
    }
    const float through = terms.underCoat * terms.underSheen;

    const float3 fresnel = fresnelSchlick(f0, terms.f90, terms.vDotH);
    const float3 specular =
        fresnel * distributionGgx(terms.nDotH, terms.alpha) * visibilitySmithGgx(terms.nDotL, terms.nDotV, terms.alpha);
    const float3 diffuse = (1.0 - fresnel) * diffuseColor / c_pi;
    terms.sun = sunlight(frame) * sunShadow(frame, surface.position, normal, surface.pixel); // the sun's cascaded shadow maps
    terms.sunDiffuse = diffuse * terms.sun * terms.nDotL * through;
    terms.sunSpecular = specular * terms.sun * terms.nDotL * through;
    if (hasLayers(surface))
    {
        terms.sunSpecular += layerReflection(surface, terms, light) * terms.sun;
    }
    addLocalLights(frame, surface, diffuseColor, f0, terms);

    // Ambient light from the surroundings. With a sky: image-based lighting, the split-sum approximation (Karis 2013)
    // - diffuse from the sky's spherical harmonics, specular from its environment map blurred for this roughness,
    // weighted by the analytic environment BRDF. Without one: a sky colour above and a ground colour below.
    const float3 reflected = reflect(-terms.view, normal);
    float3 specularAmbient = skyReflection(frame, reflected, surface.roughness);
    float3 coatAmbient = 0.0;
    if (surface.coat > 0.0)
    {
        coatAmbient = skyReflection(frame, reflect(-terms.view, surface.coatNormal), surface.coatRoughness);
    }
    terms.skyDiffuse = skyDiffuseTowards(frame, normal);
    terms.bounced = 0.0;
    if (frame.probes != 0)
    {
        // The probes know how much of the sky is seen from here, and what the surfaces around pass on.
        const ProbeLight probes =
            probeLight(loadElement<ProbeConstants>(frame.probes, 0), surface.position, normal, terms.view, reflected);
        terms.bounced = probes.diffuse;
        terms.skyDiffuse = terms.skyDiffuse * (1.0 - probes.amount) + probes.diffuse;
        // Reflections: a smooth surface keeps the sky's picture, dimmed by how much less light comes from there than the
        // open sky would send; a rough one shows the probes' own light, which is about as blurred as its reflection.
        const float3 grey = float3(0.2126, 0.7152, 0.0722);
        const float expected = dot(skyDiffuseTowards(frame, reflected), grey) * probes.amount;
        const float open = saturate(dot(probes.reflected, grey) / max(expected, 1e-4));
        const float rough = smoothstep(0.4, 0.9, surface.roughness);
        specularAmbient = specularAmbient * (1.0 - probes.amount + probes.amount * open * (1.0 - rough)) +
                          probes.reflected * rough;
        // The coat faces nearly the same way, so what the probes say about the surface under it serves for both.
        const float coatRough = smoothstep(0.4, 0.9, surface.coatRoughness);
        coatAmbient = coatAmbient * (1.0 - probes.amount + probes.amount * open * (1.0 - coatRough)) +
                      probes.reflected * coatRough;
    }
    float3 openDiffuse = 1.0;
    if (g_occlusion != 0)
    {
        const Texture2D<float> occlusion = ResourceDescriptorHeap[g_occlusion];
        const float open = occlusion.Load(int3(surface.pixel, 0));
        openDiffuse = occlusionWithBounces(open, diffuseColor);
        specularAmbient *= reflectionOcclusion(terms.nDotV, open, surface.roughness);
        coatAmbient *= reflectionOcclusion(coatNDotV, open, surface.coatRoughness);
    }
    if (g_reflections != 0)
    {
        // Traced for the topmost layer: the coat where there is one.
        const Texture2D<float4> reflections = ResourceDescriptorHeap[g_reflections];
        const float4 seen = reflections.Load(int3(surface.pixel, 0));
        if (surface.coat > 0.0)
        {
            coatAmbient = lerp(coatAmbient, seen.rgb, seen.a);
        }
        else
        {
            specularAmbient = lerp(specularAmbient, seen.rgb, seen.a);
        }
    }
    terms.ambientDiffuse = diffuseColor * terms.skyDiffuse * surface.occlusion * openDiffuse * through;
    terms.ambientSpecular =
        environmentBrdf(f0, terms.f90, terms.nDotV, surface.roughness) * specularAmbient * surface.occlusion * through;
    if (hasLayers(surface))
    {
        terms.ambientSpecular +=
            (surface.sheenColor * sheenReflectance * terms.skyDiffuse * openDiffuse * terms.underCoat +
             surface.coat * environmentBrdf(float3(0.04, 0.04, 0.04), 1.0, coatNDotV, surface.coatRoughness) * coatAmbient) *
            surface.occlusion;
    }
    return terms;
}

/// Every light term and the emitted light, times the exposure.
float3 sumLight(FrameConstants frame, Surface surface, LightTerms terms)
{
    const float3 color = terms.sunDiffuse + terms.sunSpecular + terms.ambientDiffuse + terms.ambientSpecular +
                         surface.emissive * terms.underCoat + terms.localDiffuse + terms.localSpecular;
    return color * frame.sunColor.w;
}

/// A surface's colour as the scene shows it: every light term and the emitted light, times the exposure. In linear
/// light: the tone curve comes later, in its own pass (ToneMap.hlsl).
float3 shadeSurface(FrameConstants frame, Surface surface)
{
    return sumLight(frame, surface, lightSurface(frame, surface));
}

/// The position a pixel's depth stands for: the pixel's centre and its depth, back through the inverse of the
/// view-projection. This is how deferred lighting gets a position without storing one.
/// @param pixel                  The pixel (its top-left corner; the centre is half a pixel in).
/// @param size                   The target's size in pixels.
/// @param depth                  Its depth (reversed Z: 1 at the near plane, 0 at infinity; 0 means nothing drawn).
/// @param inverseViewProjection  Clip space → the instances' space.
float3 positionFromDepth(uint2 pixel, float2 size, float depth, float4x4 inverseViewProjection)
{
    // Clip space: x right, y up (D3D's convention; Vulkan's flipped viewport gives the same), depth as stored.
    const float2 ndc = float2((float(pixel.x) + 0.5) / size.x * 2.0 - 1.0, 1.0 - (float(pixel.y) + 0.5) / size.y * 2.0);
    const float4 position = mul(float4(ndc, depth, 1.0), inverseViewProjection);
    return position.xyz / position.w;
}

#endif
