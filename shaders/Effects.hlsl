/// Particles, trails and beams (Renderer::EffectPass).
///
/// csParticles makes and moves one emitter's particles, once a frame; vsParticles and vsRibbon turn particles and
/// ribbons to the camera, for each view; psMain colours both. Particles lie in a ring per emitter and are numbered in
/// the order they were made, so a particle's number gives its place and its random numbers.
///
/// g_push: frameBuffer is the heap index of the view (EffectView; unused by csParticles), instanceBuffer of the
/// EmitterData or RibbonData array, instance which one of them, userData of the ribbons' points.

#include "Common.hlsli"
#include "NebulaSeen.hlsli"

/// An emitter for one frame. 384 bytes; written by EffectPass.cpp. Matrices are row vectors' (mul(v, m)).
struct EmitterData
{
    float4 now[4];       ///< Where particles made at the end of the frame start: the entity's transform, or none.
    float4 before[4];    ///< And at its beginning.
    float4 draw[4];      ///< From the space particles live in to the world.
    float3 inherited;    ///< Velocity they start with, m/s.
    float seconds;       ///< How far to move them.
    float3 gravity;      ///< m/s².
    float drag;          ///< Per second.
    float3 boxSize;
    float radius;
    float coneAngle;     ///< Radians.
    float turbulence;    ///< m/s².
    float turbulenceSize;
    float time;          ///< The emitter's clock, seconds, wrapped.
    float lifetimeMin;
    float lifetimeMax;
    float speedMin;
    float speedMax;
    float sizeStart;
    float sizeEnd;
    float sizeVariation;
    float stretch;       ///< Seconds of movement.
    float4 colorStart;   ///< Linear, brightness included.
    float4 colorEnd;
    float fadeIn;
    float spin;          ///< Radians per second.
    float softness;      ///< Metres.
    uint base;           ///< Where its ring starts in the buffer, particles.
    uint first;          ///< The number of the oldest particle that may live.
    uint spawnFrom;      ///< The first one made this frame.
    uint count;          ///< How many from `first`.
    uint burst;          ///< The last ones, made all at once at the end of the frame.
    uint mask;           ///< The ring's size - 1.
    uint seed;
    uint shape;          ///< Effects::EmitterShape.
    uint flags;          ///< 1: added; 2: flat, in the XY plane; bits 8 to 15: cloudiness, 0..255.
    uint particles;      ///< Heap index of the ring.
    uint writable;       ///< And its writable one.
    uint texture;        ///< 0: a soft round dot.
    uint sheet;          ///< Columns | rows << 16.
};
typedef uint CheckEmitterData[sizeof(EmitterData) == 384 ? 1 : -1];

/// A particle. 32 bytes.
struct Particle
{
    float3 position;
    float age;           ///< Seconds; dead from `lifetime` on.
    float3 velocity;
    float lifetime;
};
static const uint c_particleBytes = 32;

/// A ribbon. 32 bytes.
struct RibbonData
{
    uint firstPoint;
    uint pointCount;
    uint texture;        ///< 0: a soft-edged band.
    uint additive;
    float softness;
    float3 padding;
};

/// A ribbon's point. 48 bytes.
struct RibbonPoint
{
    float3 position;
    float width;
    float3 tangent;
    float along;
    float4 color;
};

/// A view. 160 bytes.
struct EffectView
{
    float4 viewProjection[4];
    float3 cameraPosition;
    float orthographic;  ///< 1: looked at along `forward` everywhere.
    float3 right;
    float width;         ///< Of the picture, pixels.
    float3 up;
    float height;
    float3 forward;
    uint depth;          ///< Heap index of the scene's depth.
    float4 depthToView;  ///< (y - d·w) / (d·z - x) is the distance ahead for a depth d.
    float nearPlane;
    uint nebulas;        ///< Heap index of the depths the nebulas lie at; 0: none.
    float2 padding;
};
typedef uint CheckEffectView[sizeof(EffectView) == 160 ? 1 : -1];

float4x4 matrixOf(float4 rows[4])
{
    return float4x4(rows[0], rows[1], rows[2], rows[3]);
}

/// Four random numbers in [0, 1) for a particle (PCG4D, Jarzynski and Olano 2020). `which` gives it more of them.
float4 randomOf(uint number, uint seed, uint which)
{
    uint4 v = uint4(number, seed, which, 0x9E3779B9u);
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.w;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v.w += v.y * v.z;
    v ^= v >> 16u;
    v.x += v.y * v.w;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v.w += v.y * v.z;
    return float4(v >> 8u) / 16777216.0;
}

static const float c_twoPi = 6.28318530718;

/// Swirls: a smooth field of directions, about 1 long, repeating so rarely that it isn't seen. Each part leaves out
/// its own coordinate, so nothing gathers or thins out in it (its divergence is 0), as in moving air.
float3 swirl(float3 p, float time)
{
    const float3 a = float3(sin(p.y * 1.3 + time) + sin(p.z * 1.7 - time * 0.7),
                            sin(p.z * 1.1 + time * 0.9) + sin(p.x * 1.9 + 2.1),
                            sin(p.x * 1.5 - time * 0.8) + sin(p.y * 1.2 + 4.2));
    const float3 b = float3(sin(p.z * 2.9 + p.y * 1.1 + 1.0), sin(p.x * 3.1 + p.z * 1.3 + time),
                            sin(p.y * 2.7 + p.x * 0.9 - time));
    return a * 0.5 + b * 0.35;
}

Particle makeParticle(EmitterData emitter, uint number, float part)
{
    const float4 r0 = randomOf(number, emitter.seed, 0);
    const float4 r1 = randomOf(number, emitter.seed, 1);
    float3 position = float3(0.0, 0.0, 0.0);
    float3 direction;
    if ((emitter.flags & 2u) != 0)
    {
        const float turn = r0.x * c_twoPi;
        direction = float3(cos(turn), sin(turn), 0.0);
    }
    else
    {
        const float z = r0.y * 2.0 - 1.0;
        const float ring = sqrt(saturate(1.0 - z * z));
        direction = float3(ring * cos(r0.x * c_twoPi), ring * sin(r0.x * c_twoPi), z);
    }
    const float3 ahead = (emitter.flags & 2u) != 0 ? float3(0.0, 1.0, 0.0) : float3(0.0, 0.0, 1.0);
    switch (emitter.shape)
    {
        case 1: // sphere: evenly through it (a circle in 2D)
            position = direction * emitter.radius * pow(r0.z, (emitter.flags & 2u) != 0 ? 0.5 : 1.0 / 3.0);
            break;
        case 2: // box
            position = (r0.xyz - 0.5) * emitter.boxSize;
            position.z = (emitter.flags & 2u) != 0 ? 0.0 : position.z;
            direction = ahead;
            break;
        case 3: // cone
            if ((emitter.flags & 2u) != 0)
            {
                const float side = r0.x * 2.0 - 1.0;
                const float turn = side * emitter.coneAngle;
                position = float3(side * emitter.radius, 0.0, 0.0);
                direction = float3(sin(turn), cos(turn), 0.0);
            }
            else
            {
                // The further out on the disc, the further out the direction, so they don't cross.
                const float out01 = sqrt(r0.y);
                const float2 around = float2(cos(r0.x * c_twoPi), sin(r0.x * c_twoPi));
                const float turn = out01 * emitter.coneAngle;
                position = float3(around * out01 * emitter.radius, 0.0);
                direction = float3(around * sin(turn), cos(turn));
            }
            break;
        default: // point
            break;
    }
    const float4x4 now = matrixOf(emitter.now);
    const float4x4 before = matrixOf(emitter.before);
    const float3 velocity = direction * lerp(emitter.speedMin, emitter.speedMax, r1.x);
    Particle particle;
    particle.position = lerp(mul(float4(position, 1.0), before).xyz, mul(float4(position, 1.0), now).xyz, part);
    particle.velocity = lerp(mul(velocity, (float3x3)before), mul(velocity, (float3x3)now), part) + emitter.inherited;
    particle.age = 0.0;
    particle.lifetime = lerp(emitter.lifetimeMin, emitter.lifetimeMax, r1.y);
    return particle;
}

[numthreads(64, 1, 1)]
void csParticles(uint3 id : SV_DispatchThreadID)
{
    const EmitterData emitter = loadElement<EmitterData>(g_push.instanceBuffer, g_push.instance);
    if (id.x >= emitter.count)
    {
        return;
    }
    const uint number = emitter.first + id.x;
    RWByteAddressBuffer ring = ResourceDescriptorHeap[emitter.writable];
    const uint at = (emitter.base + (number & emitter.mask)) * c_particleBytes;
    Particle particle;
    float seconds = emitter.seconds;
    const uint newFrom = emitter.spawnFrom - emitter.first;
    if (id.x >= newFrom)
    {
        // Those made steadily are spread over the frame: each starts where the emitter was then, and has moved since.
        const uint steady = emitter.count - newFrom - emitter.burst;
        const uint place = id.x - newFrom;
        const float part = place < steady ? (float(place) + 1.0) / float(steady) : 1.0;
        particle = makeParticle(emitter, number, part);
        seconds *= 1.0 - part;
    }
    else
    {
        particle = ring.Load<Particle>(at);
        if (particle.age >= particle.lifetime)
        {
            return;
        }
    }
    particle.age += seconds;
    // A long step (a stall) mustn't throw them away: pushes are limited, movement isn't.
    const float push = min(seconds, 0.1);
    particle.velocity += emitter.gravity * push;
    if (emitter.turbulence > 0.0)
    {
        float3 wind = swirl(particle.position / emitter.turbulenceSize, emitter.time) * emitter.turbulence;
        wind.z = (emitter.flags & 2u) != 0 ? 0.0 : wind.z;
        particle.velocity += wind * push;
    }
    particle.velocity *= exp(-emitter.drag * seconds);
    particle.position += particle.velocity * seconds;
    ring.Store<Particle>(at, particle);
}

struct VertexOutput
{
    float4 position : SV_Position;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float2 across : TEXCOORD1;                  ///< -1..1 over a particle; y alone across a ribbon.
    nointerpolation uint texture : TEXCOORD2;
    nointerpolation uint additive : TEXCOORD3;
    nointerpolation float cloudiness : TEXCOORD4; ///< Of a particle without a picture; its uv is a place in the noise.
    nointerpolation float softness : TEXCOORD5;
};

/// A corner of the unit square for the six vertices of two triangles.
float2 cornerOf(uint vertex)
{
    return float2(vertex == 1 || vertex == 2 || vertex == 4 ? 1.0 : 0.0,
                  vertex == 2 || vertex == 4 || vertex == 5 ? 1.0 : 0.0);
}

/// The way from a point to the camera, not of any particular length.
float3 toCamera(EffectView view, float3 position)
{
    return view.orthographic != 0.0 ? -view.forward : view.cameraPosition - position;
}

float3 normalizeOr(float3 v, float3 instead)
{
    const float squared = dot(v, v);
    return squared > 1e-12 ? v / sqrt(squared) : instead;
}

VertexOutput vsParticles(uint vertexId : SV_VertexID)
{
    const EmitterData emitter = loadElement<EmitterData>(g_push.instanceBuffer, g_push.instance);
    const EffectView view = loadElement<EffectView>(g_push.frameBuffer, 0);
    const uint number = emitter.first + vertexId / 6;
    const Particle particle = heapBuffer(emitter.particles).Load<Particle>((emitter.base + (number & emitter.mask)) * c_particleBytes);
    VertexOutput output = (VertexOutput)0;
    if (!(particle.age < particle.lifetime))
    {
        return output; // dead: a triangle without area
    }
    const float t = particle.age / particle.lifetime;
    const float4 random = randomOf(number, emitter.seed, 2);
    const float size = lerp(emitter.sizeStart, emitter.sizeEnd, t) *
                       (1.0 + (random.x * 2.0 - 1.0) * emitter.sizeVariation);
    const float4x4 draw = matrixOf(emitter.draw);
    const float3 center = mul(float4(particle.position, 1.0), draw).xyz;
    const float2 corner = cornerOf(vertexId % 6);
    const float2 across = corner * 2.0 - 1.0;
    float3 right = view.right;
    float3 up = view.up;
    float length = size;
    float3 middle = center;
    if (emitter.stretch > 0.0)
    {
        // Its long side lies along the movement and its short one faces the camera; its front is where it is.
        const float3 velocity = mul(particle.velocity, (float3x3)draw);
        const float3 eye = normalizeOr(toCamera(view, center), -view.forward);
        const float3 seen = velocity - eye * dot(velocity, eye);
        up = normalizeOr(seen, view.up);
        right = normalizeOr(cross(up, eye), view.right);
        const float trail = sqrt(dot(seen, seen)) * emitter.stretch;
        length = size + trail;
        middle = center - up * trail * 0.5;
    }
    else if (emitter.spin > 0.0)
    {
        const float angle = random.y * c_twoPi + (random.z * 2.0 - 1.0) * emitter.spin * particle.age;
        const float c = cos(angle);
        const float s = sin(angle);
        right = view.right * c + view.up * s;
        up = view.up * c - view.right * s;
    }
    const float3 world = middle + right * across.x * size * 0.5 + up * across.y * length * 0.5;
    output.position = mul(float4(world, 1.0), matrixOf(view.viewProjection));
    output.color = lerp(emitter.colorStart, emitter.colorEnd, t);
    output.color.a *= emitter.fadeIn > 0.0 ? saturate(t / emitter.fadeIn) : 1.0;
    // Fades out as the camera flies into it, instead of filling the screen for a frame.
    const float ahead = dot(center - view.cameraPosition, view.forward) - view.nearPlane;
    output.color.a *= view.orthographic != 0.0 ? 1.0 : saturate(ahead / max(size, 1e-4));
    const uint2 sheet = uint2(emitter.sheet & 0xFFFFu, emitter.sheet >> 16u);
    const uint frames = sheet.x * sheet.y;
    const uint frame = min(uint(t * float(frames)), frames - 1);
    output.uv = (float2(frame % sheet.x, frame / sheet.x) + float2(corner.x, 1.0 - corner.y)) / float2(sheet);
    output.across = across;
    output.cloudiness = emitter.texture != 0 ? 0.0 : float((emitter.flags >> 8u) & 0xFFu) / 255.0;
    if (output.cloudiness > 0.0)
    {
        // A place of its own in the noise, that drifts, so no two puffs look alike and each one churns.
        output.uv = across * 1.6 + random.zw * 61.0 + float2(0.0, t * 0.8);
        output.cloudiness *= lerp(0.7, 1.0, t); // more torn as it ages
    }
    output.texture = emitter.texture;
    output.additive = emitter.flags & 1u;
    output.softness = emitter.softness;
    return output;
}

VertexOutput vsRibbon(uint vertexId : SV_VertexID)
{
    const RibbonData ribbon = loadElement<RibbonData>(g_push.instanceBuffer, g_push.instance);
    const EffectView view = loadElement<EffectView>(g_push.frameBuffer, 0);
    const float2 corner = cornerOf(vertexId % 6);
    const RibbonPoint at =
        loadElement<RibbonPoint>(g_push.userData, ribbon.firstPoint + vertexId / 6 + uint(corner.x));
    // Across it and across the view: the side the camera sees is always the wide one.
    const float3 eye = normalizeOr(toCamera(view, at.position), -view.forward);
    const float3 side = normalizeOr(cross(at.tangent, eye), view.right);
    const float across = corner.y * 2.0 - 1.0;
    VertexOutput output;
    output.position = mul(float4(at.position + side * across * at.width * 0.5, 1.0), matrixOf(view.viewProjection));
    output.color = at.color;
    output.uv = float2(at.along, corner.y);
    output.cloudiness = 0.0; // written, or the stages don't fit together
    output.across = float2(0.0, across);
    output.texture = ribbon.texture;
    output.additive = ribbon.additive;
    output.softness = ribbon.softness;
    return output;
}

/// How far ahead of the camera a depth is, metres; very far for the sky.
float distanceAhead(EffectView view, float depth)
{
    return (view.depthToView.y - depth * view.depthToView.w) /
           max(depth * view.depthToView.z - view.depthToView.x, 1e-9);
}

/// Smooth noise, 0..1: random values at whole numbers, blended between.
float noiseAt(float2 at)
{
    const float2 cell = floor(at);
    const float2 f = at - cell;
    const float2 w = f * f * (3.0 - 2.0 * f);
    const uint2 c = uint2(int2(cell));
    const float2 low = float2(randomOf(c.x, c.y, 7).x, randomOf(c.x + 1, c.y, 7).x);
    const float2 high = float2(randomOf(c.x, c.y + 1, 7).x, randomOf(c.x + 1, c.y + 1, 7).x);
    const float2 across = lerp(low, high, w.y);
    return lerp(across.x, across.y, w.x);
}

float4 psMain(VertexOutput input) : SV_Target
{
    const EffectView view = loadElement<EffectView>(g_push.frameBuffer, 0);
    float4 color = input.color;
    // Sampled before anything is thrown away: choosing the mip level needs the neighbouring pixels.
    if (input.texture != 0)
    {
        const Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(input.texture)];
        color *= image.Sample(heapSampler(0), input.uv);
    }
    else
    {
        const float edge = saturate(1.0 - dot(input.across, input.across));
        float shape = edge * edge;
        if (input.cloudiness > 0.0)
        {
            // Three sizes of noise, eaten away from the edge inwards.
            const float noise = noiseAt(input.uv) * 0.55 + noiseAt(input.uv * 2.3 + 17.0) * 0.3 +
                                noiseAt(input.uv * 5.1 + 31.0) * 0.15;
            const float wisps = saturate((edge - (1.0 - noise) * 0.95) * 2.2);
            shape = lerp(shape, wisps, input.cloudiness);
        }
        color.a *= shape;
    }
    // The scene's depth is read rather than tested against, because soft edges need it: near what's behind, it fades.
    const Texture2D<float> sceneDepth = ResourceDescriptorHeap[view.depth];
    const float behind = sceneDepth.Load(int3(input.position.xy, 0));
    if (input.position.z < behind) // reversed: smaller is further
    {
        discard;
    }
    if (input.softness > 0.0)
    {
        const float gap = distanceAhead(view, behind) - distanceAhead(view, input.position.z);
        color.a *= saturate(gap / input.softness);
    }
    color.a *= nebulaThrough(view.nebulas, input.position.xy / float2(view.width, view.height),
                             distanceAhead(view, input.position.z));
    if (!(color.a > 0.0))
    {
        discard;
    }
    return input.additive != 0 ? float4(color.rgb * color.a, 0.0) : color;
}
