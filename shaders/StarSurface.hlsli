#ifndef MEOW2_STAR_SURFACE_HLSLI
#define MEOW2_STAR_SURFACE_HLSLI
// What a sun looks like without air in front of it: its boiling surface and the glow around it. For the scene's own sun
// in space and for the stars placed in the world (Sky.hlsl). Include NightSky.hlsli first, for the noise.
//
// Everything is worked out from angles as seen from the camera, so a sun looks right from far away, where it is a dot
// that dazzles, to so near that it fills the picture.

/// A sun as one camera sees it.
struct StarView
{
    float3 direction;  ///< Towards its centre.
    float angularRadius; ///< Radians from its centre to its edge.
    float3 color;      ///< Linear, its brightest channel about 1.
    float illuminance; ///< How brightly it lights the camera, times its colour.
    float glow;        ///< 0: no halo.
    float activity;    ///< 0..1: how restless its surface is.
    float place;       ///< Where in the noise its surface is.
    float seconds;     ///< Time.
};

/// The luminance of the middle of a sun's disc, times its colour. The light it gives spread over its disc would be right,
/// but a sun that looks large would then be darker than what it lights, and a small one tens of thousands of times as
/// bright as the picture can show. So a small one burns white, and a large one shows its surface.
float starBrightness(StarView star)
{
    const float real = star.illuminance / (c_pi * star.angularRadius * star.angularRadius);
    const float least = 4.0 * clamp(sqrt(star.illuminance / 3.0), 0.25, 1.5);
    return clamp(real * 0.002, least, 60.0);
}

/// A sun's surface: darker towards its edge, where one looks through more of its cooler outer gas, with grains of hot
/// gas rising and sinking all over it and dark spots.
/// @param direction Unit view direction.
/// @param pixel     The pixel's angular size, radians.
/// @return rgb: luminance; a: how much of the pixel the disc covers.
float4 starDisc(StarView star, float3 direction, float pixel)
{
    // Smaller than a pixel it would flicker as it moves: kept at a pixel, dimmed by as much as that makes it larger.
    const float radius = max(star.angularRadius, 0.75 * pixel);
    const float angle = 2.0 * asin(min(0.5 * length(direction - star.direction), 1.0));
    const float covered = saturate((radius - angle) / pixel + 0.5);
    if (covered <= 0.0)
    {
        return 0.0;
    }
    // The point of the sphere that's seen, as its normal: across the disc from its centre, and towards the camera.
    const float across = min(sin(angle) / sin(radius), 1.0);
    const float facing = sqrt(1.0 - across * across);
    const float3 sideways = direction - star.direction * dot(direction, star.direction);
    const float3 normal = normalize(sideways * across / max(length(sideways), 1e-6) - star.direction * facing);

    float surface = 1.0;
    if (star.activity > 0.0)
    {
        const float3 p = normal * 5.0 + star.place;
        const float finest = 0.25 * radius / pixel; // detail finer than a pixel is left out
        const float drift = star.seconds * 0.03;
        const float churn = nightClouds(p + drift, 3, finest) - 0.5;
        const float grains = nightClouds(p * 2.7 + churn * 3.0 - drift * 1.7, 4, finest / 2.7);
        const float spots = smoothstep(0.6, 0.74, nightClouds(p * 0.5 + 31.0 + drift * 0.3, 3, finest * 2.0));
        surface = lerp(1.0, (0.35 + 1.3 * grains) * (1.0 - 0.75 * spots), star.activity);
    }
    // Limb darkening, after the real sun's: its edge has a third of the middle's light, and is redder.
    const float3 limb = pow(max(0.33 + 0.67 * facing, 0.0), float3(0.8, 1.0, 1.25));
    const float shrunk = star.angularRadius / radius;
    const float brightness = starBrightness(star) * surface * shrunk * shrunk;
    // Where the surface burns brightest its colour washes out towards white, as in any picture of a flame.
    const float3 hot = lerp(star.color, 1.0, 0.25 * saturate(surface - 0.9) + saturate(brightness / 60.0 - 0.2));
    return float4(hot * limb * brightness, covered);
}

/// The glow around a sun: the glare of an eye or a lens (sunGlare()), and close to its edge the gas around it, in
/// streamers. It lies over the disc too: glare is made in the lens, and gas is in front as well. Without it there, the
/// darker edge of the disc would show as a dark ring inside the glow.
/// @param glare sunGlare() at this angle.
/// @return Luminance to add.
float3 starGlow(StarView star, float3 direction, float glare)
{
    const float angle = 2.0 * asin(min(0.5 * length(direction - star.direction), 1.0));
    const float away = max(angle / star.angularRadius, 1.0);
    float corona = 0.16 * pow(away, -3.5) + 0.03 * pow(away, -1.6);
    if (star.activity > 0.0 && star.angularRadius > 0.004)
    {
        // Noise around the edge, not outwards, so it makes rays.
        const float3 sideways = direction - star.direction * dot(direction, star.direction);
        const float3 around = sideways / max(length(sideways), 1e-6);
        const float rays = nightClouds(around * 3.0 + star.place + 11.0 + star.seconds * 0.02, 3, 1e6);
        corona *= lerp(1.0, 0.3 + 1.4 * rays, star.activity * saturate(away - 1.0));
    }
    // Gone at the reach of the glare, like that, so that no edge shows where a star's quad ends.
    const float reach = star.angularRadius + 0.45;
    const float fade = saturate(1.0 - angle * angle / (reach * reach));
    corona *= min(starBrightness(star), 6.0) * fade * fade;
    return star.color * (corona + glare * star.illuminance) * star.glow;
}
#endif
