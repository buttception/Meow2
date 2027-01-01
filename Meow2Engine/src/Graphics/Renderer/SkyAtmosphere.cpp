/// @file
/// @brief SkyAtmosphere: Hillaire's sky LUTs, image-based lighting from them, and the sky behind the scene.

#include "Meow2/Graphics/Renderer/SkyAtmosphere.h"

#include "Meow2/Core/Assert.h"
#include "Meow2/Graphics/Shader/BindlessLayout.h"
#include "Meow2/Math/Scalar.h"

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
// The sizes shaders/Atmosphere.hlsli uses; the shaders read them from there, the textures are made with these.
constexpr std::uint32_t c_transmittanceWidth = 256;
constexpr std::uint32_t c_transmittanceHeight = 64;
constexpr std::uint32_t c_multiScatteringSize = 32;
constexpr std::uint32_t c_skyViewWidth = 192;
constexpr std::uint32_t c_skyViewHeight = 108;
constexpr std::uint32_t c_environmentSize = 128;
constexpr std::uint32_t c_environmentLevels = 8;     // 128 down to 1
constexpr std::uint32_t c_prefilteredLevels = 6;     // 128 down to 4
constexpr std::uint32_t c_irradianceSourceLevel = 3; // the environment's 16 × 16 level, one texel per thread
constexpr std::uint32_t c_group = 8;                 // [numthreads(8, 8, 1)] of the 2D passes
constexpr std::uint32_t c_harmonicCount = 9;
constexpr std::uint32_t c_nightMapSize = 1024; // c_nightMapSize in shaders/NightSky.hlsli
constexpr std::uint32_t c_nightMapLevels = 11; // 1024 down to 1: the environment's levels read 3 and up

/// @brief Thread groups to cover a size.
constexpr std::uint32_t groups(std::uint32_t size)
{
    return (size + c_group - 1) / c_group;
}

/// @brief A setting from a file or a script, kept in range; what isn't a number becomes the least.
float inRange(float value, float least, float most)
{
    return std::isfinite(value) ? std::clamp(value, least, most) : least;
}

/// @brief A colour times a factor, never negative.
Math::Color scaled(const Math::Color& color, float factor)
{
    constexpr float c_most = 1000.0F;
    return {inRange(color.r * factor, 0.0F, c_most), inRange(color.g * factor, 0.0F, c_most),
            inRange(color.b * factor, 0.0F, c_most), 1.0F};
}

/// @brief Whether the night map has anything to show.
bool needsNightMap(const NightSkySettings& night)
{
    return night.amount > 0.0F && (night.milkyWay > 0.0F || night.nebula > 0.0F);
}

/// @brief Whether two skies need the same night map: only what's painted into it counts, not its turn or brightness at
///        dusk.
bool samePainting(const NightSkySettings& a, const NightSkySettings& b)
{
    const auto same = [](const Math::Color& x, const Math::Color& y)
    {
        return x.r == y.r && x.g == y.g && x.b == y.b;
    };
    return a.milkyWay == b.milkyWay && a.nebula == b.nebula && same(a.nebulaColor, b.nebulaColor) &&
           same(a.nebulaColor2, b.nebulaColor2) && same(a.nebulaColor3, b.nebulaColor3) && a.seed == b.seed;
}
} // namespace

SkySettings skySettings(const Scene::Environment& environment, float altitudeKm, float turnDegrees, float seconds)
{
    const bool space = environment.sky == Scene::SkyKind::Space;
    const float moon = inRange(environment.moon, 0.0F, 100.0F);
    const float amount = Scene::nightAmount(environment);
    // By day its face is what it really is, grey ground in the sun: that alone makes it as pale as a real one, since
    // the sky's brightness comes from the same sun. 0.2: the moon's albedo is 0.12, but the face is drawn with dark
    // seas on top.
    const float day = moon > 0.0F ? inRange(environment.moonByDay, 0.0F, 100.0F) * environment.sunIntensity * 0.2F *
                                        std::numbers::inv_pi_v<float> * (1.0F - amount)
                                  : 0.0F;
    // Its face is far dimmer than its light says: shown true to scale, it would be a white spot without its seas.
    constexpr float c_discPerLight = 5.0F;
    const Scene::KeyLight key = Scene::keyLight(environment);
    const float turn = environment.starTurn + turnDegrees;
    // On a planet the sun is white above the air, which gives it its colour; in space nothing else could.
    const Math::Color sun = scaled(space ? environment.sunColor : Math::Color{1.0F, 1.0F, 1.0F, 1.0F},
                                   std::isfinite(environment.sunIntensity) ? environment.sunIntensity : 0.0F);
    return {.sunDirection = Scene::sunDirection(environment),
            .sunIlluminance = sun,
            .sunGlow = inRange(environment.sunGlow, 0.0F, 100.0F),
            // Never smaller than the real sun: size 0 asks for sharp shadows, not for no sun.
            .sunAngularRadius = std::max(Math::toRadians(environment.sunSize) * 0.5F, c_sunAngularRadius),
            .cameraAltitudeKm = altitudeKm,
            .space = space,
            .night = {.amount = amount,
                      .stars = inRange(environment.stars, 0.0F, 100.0F),
                      .starDensity = inRange(environment.starDensity, 0.0F, 3.0F),
                      .starTwinkle = space ? 0.0F : inRange(environment.starTwinkle, 0.0F, 1.0F),
                      .turnDegrees = std::isfinite(turn) ? turn : 0.0F,
                      .seconds = seconds,
                      .milkyWay = inRange(environment.milkyWay, 0.0F, 100.0F),
                      .nebula = inRange(environment.nebula, 0.0F, 100.0F),
                      .nebulaColor = scaled(environment.nebulaColor, 1.0F),
                      .nebulaColor2 = scaled(environment.nebulaColor2, 1.0F),
                      .nebulaColor3 = scaled(environment.nebulaColor3, 1.0F),
                      .starColor = scaled(environment.starColor, 1.0F),
                      .starColor2 = scaled(environment.starColor2, 1.0F),
                      .starColor3 = scaled(environment.starColor3, 1.0F),
                      .seed = environment.skySeed & 0xFFFFFFU,
                      .moonDirection = Scene::moonDirection(environment),
                      .moonAngularRadius = Math::toRadians(inRange(environment.moonSize, 0.1F, 60.0F)) * 0.5F,
                      .moonPhase = inRange(environment.moonPhase, 0.0F, 1.0F),
                      .moonDisc = scaled(environment.moonColor, moon * c_discPerLight * amount + day),
                      .moonLight = key.moon ? scaled(key.color, key.intensity) : Math::Color{0.0F, 0.0F, 0.0F, 1.0F}}};
}

SkyAtmosphere::SkyAtmosphere(RenderDevice& device, PipelineLibrary& pipelines, const SkyAtmosphereDesc& desc)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_desc(desc)
{
}

Result<std::unique_ptr<SkyAtmosphere>> SkyAtmosphere::create(RenderDevice& device, PipelineLibrary& pipelines,
                                                             const SkyAtmosphereDesc& desc)
{
    auto sky = std::make_unique<SkyAtmosphere>(device, pipelines, desc);
    if (Result<void> made = sky->createResources(device.device()); !made)
    {
        sky->release(device.device());
        return Unexpected<Error>{made.error()};
    }
    const auto compute = [&](std::optional<PipelineId>& out, const char* entry, const char* name) -> Result<void>
    {
        Result<PipelineId> pipeline =
            pipelines.add(ComputePipelineRequest{.shader = desc.shader, .options = {}, .entry = entry, .name = name});
        if (!pipeline)
        {
            return Unexpected<Error>{pipeline.error()};
        }
        out = *pipeline;
        return {};
    };
    for (Result<void> made : {compute(sky->m_transmittancePipeline, "csTransmittance", "Sky transmittance"),
                              compute(sky->m_multiScatteringPipeline, "csMultiScattering", "Sky multiple scattering"),
                              compute(sky->m_skyViewPipeline, "csSkyView", "Sky view"),
                              compute(sky->m_nightPipeline, "csNightMap", "Night map"),
                              compute(sky->m_environmentPipeline, "csEnvironment", "Sky environment"),
                              compute(sky->m_prefilterPipeline, "csPrefilter", "Sky prefilter"),
                              compute(sky->m_irradiancePipeline, "csIrradiance", "Sky irradiance")})
    {
        if (!made)
        {
            return Unexpected<Error>{made.error()};
        }
    }
    // Depth is tested, not written: the sky's triangle sits at depth 0 (infinitely far, reversed Z), so it only
    // shows where the cleared depth is still 0.
    Result<PipelineId> draw = pipelines.add(GraphicsPipelineRequest{.shader = desc.shader,
                                                                    .options = {},
                                                                    .vertexEntry = "vsSky",
                                                                    .pixelEntry = "psSky",
                                                                    .colorFormat = desc.colorFormat,
                                                                    .depthFormat = Rhi::RhiFormat::D32Float,
                                                                    .depthWrite = false,
                                                                    .cull = Rhi::CullMode::None,
                                                                    .blend = Rhi::BlendMode::None,
                                                                    .multisampled = true,
                                                                    .name = "Sky"});
    if (!draw)
    {
        return Unexpected<Error>{draw.error()};
    }
    sky->m_skyPipeline = *draw;
    const auto star = [&](std::optional<PipelineId>& out, const char* entry, Rhi::BlendMode blend,
                          const char* name) -> Result<void>
    {
        Result<PipelineId> pipeline = pipelines.add(GraphicsPipelineRequest{.shader = desc.shader,
                                                                            .options = {},
                                                                            .vertexEntry = "vsStar",
                                                                            .pixelEntry = entry,
                                                                            .colorFormat = desc.colorFormat,
                                                                            .depthFormat = Rhi::RhiFormat::D32Float,
                                                                            .depthWrite = false,
                                                                            .cull = Rhi::CullMode::None,
                                                                            .blend = blend,
                                                                            .multisampled = true,
                                                                            .name = name});
        if (!pipeline)
        {
            return Unexpected<Error>{pipeline.error()};
        }
        out = *pipeline;
        return {};
    };
    for (Result<void> made : {star(sky->m_starDiscPipeline, "psStarDisc", Rhi::BlendMode::Alpha, "Star"),
                              star(sky->m_starGlowPipeline, "psStarGlow", Rhi::BlendMode::Additive, "Star glow")})
    {
        if (!made)
        {
            return Unexpected<Error>{made.error()};
        }
    }

    // Registered after the pipeline library, so its pipelines are back before the sky restores.
    SkyAtmosphere* const self = sky.get();
    sky->m_deviceUser = device.addUser(
        "SkyAtmosphere", [self](Rhi::IRhiDevice& old) { self->release(old); },
        [self](Rhi::IRhiDevice& fresh) -> Result<void>
        {
            if (Result<void> made = self->createResources(fresh); !made)
            {
                self->release(fresh); // a failed restore isn't released
                return made;
            }
            return {};
        });
    return sky;
}

SkyAtmosphere::~SkyAtmosphere()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

Result<void> SkyAtmosphere::createResources(Rhi::IRhiDevice& device)
{
    const auto texture = [&device](Rhi::TextureHandle& out, std::uint32_t width, std::uint32_t height,
                                   std::uint32_t levels, const char* name) -> Result<void>
    {
        Result<Rhi::TextureHandle> made = device.createTexture({.width = width,
                                                                .height = height,
                                                                .format = Rhi::RhiFormat::Rgba16Float,
                                                                .mipLevels = levels,
                                                                .renderTarget = false,
                                                                .storage = true,
                                                                .tag = Memory::MemTag::Renderer,
                                                                .name = name});
        if (!made)
        {
            return Unexpected<Error>{made.error()};
        }
        out = *made;
        return {};
    };
    for (Result<void> made :
         {texture(m_transmittance, c_transmittanceWidth, c_transmittanceHeight, 1, "Sky transmittance LUT"),
          texture(m_multiScattering, c_multiScatteringSize, c_multiScatteringSize, 1, "Sky multiple-scattering LUT"),
          texture(m_skyView, c_skyViewWidth, c_skyViewHeight, 1, "Sky-view LUT"),
          texture(m_environment, c_environmentSize, c_environmentSize, c_environmentLevels, "Sky environment"),
          texture(m_prefiltered, c_environmentSize, c_environmentSize, c_prefilteredLevels, "Sky prefiltered")})
    {
        if (!made)
        {
            return made;
        }
    }
    // GpuOnly: shaders can only write GPU memory on D3D12.
    Result<Rhi::BufferHandle> irradiance = device.createBuffer({.size = c_harmonicCount * 16,
                                                                .memory = Rhi::RhiMemory::GpuOnly,
                                                                .tag = Memory::MemTag::Renderer,
                                                                .name = "Sky irradiance"});
    if (!irradiance)
    {
        return Unexpected<Error>{irradiance.error()};
    }
    m_irradiance = *irradiance;
    for (Rhi::BufferHandle& constants : m_constants)
    {
        Result<Rhi::BufferHandle> buffer =
            device.createBuffer({.size = sizeof(Shader::SkyConstants) + MEOW2_MAX_STARS * sizeof(Shader::StarData),
                                 .memory = Rhi::RhiMemory::Upload,
                                 .tag = Memory::MemTag::Renderer,
                                 .name = "Sky constants"});
        if (!buffer)
        {
            return Unexpected<Error>{buffer.error()};
        }
        constants = *buffer;
    }
    // Clamped: the LUTs' edges are the parameter range's ends, and wrapping would bleed one into the other.
    Result<Rhi::SamplerHandle> sampler = device.createSampler({.filter = Rhi::SamplerFilter::Linear,
                                                               .addressU = Rhi::SamplerAddress::Clamp,
                                                               .addressV = Rhi::SamplerAddress::Clamp,
                                                               .maxAnisotropy = 1.0F,
                                                               .name = "Sky sampler"});
    if (!sampler)
    {
        return Unexpected<Error>{sampler.error()};
    }
    m_sampler = *sampler;
    m_lutsBuilt = false;
    m_everDrawn = false;
    m_recorded = false;
    return {};
}

void SkyAtmosphere::release(Rhi::IRhiDevice& device)
{
    // Unset handles are ignored, so this also cleans up after a creation that stopped halfway.
    for (Rhi::TextureHandle* texture :
         {&m_transmittance, &m_multiScattering, &m_skyView, &m_nightMap, &m_environment, &m_prefiltered})
    {
        device.destroy(*texture);
        *texture = {};
    }
    device.destroy(m_irradiance);
    m_irradiance = {};
    for (Rhi::BufferHandle& constants : m_constants)
    {
        device.destroy(constants);
        constants = {};
    }
    device.destroy(m_sampler);
    m_sampler = {};
    m_nightPainted = false;
    m_nightPainting = false;
    m_lutsBuilt = false;
    m_everDrawn = false;
    m_recorded = false;
}

void SkyAtmosphere::ensureNightMap(Rhi::IRhiDevice& device)
{
    if (m_nightMap.isSet() || !needsNightMap(m_settings.night))
    {
        return;
    }
    // A failure leaves the sky without the band and the nebulas, and the next frame tries again.
    if (const Result<Rhi::TextureHandle> made = device.createTexture({.width = c_nightMapSize,
                                                                      .height = c_nightMapSize,
                                                                      .format = Rhi::RhiFormat::Rgba16Float,
                                                                      .mipLevels = c_nightMapLevels,
                                                                      .renderTarget = false,
                                                                      .storage = true,
                                                                      .tag = Memory::MemTag::Renderer,
                                                                      .name = "Night map"}))
    {
        m_nightMap = *made;
        m_nightPainted = false;
    }
}

void SkyAtmosphere::setStars(std::span<const StarDesc> stars)
{
    const std::span<const StarDesc> kept = stars.first(std::min(stars.size(), std::size_t{MEOW2_MAX_STARS}));
    m_stars.assign(kept.begin(), kept.end());
}

void SkyAtmosphere::setView(std::uint32_t frameSlot, const SkySettings& settings, const Math::Mat4& viewProjection)
{
    using namespace DirectX;
    m_settings = settings;
    Rhi::IRhiDevice& device = m_device.device();
    ensureNightMap(device);
    Shader::SkyConstants constants{};
    XMMATRIX inverse = XMMatrixInverse(nullptr, XMLoadFloat4x4(&viewProjection));
    XMStoreFloat4x4(&constants.inverseViewProjection, inverse);
    Math::Vec3 sun;
    XMStoreFloat3(&sun, XMVector3Normalize(Math::load(settings.sunDirection)));
    constants.sunDirection = {sun.x, sun.y, sun.z, settings.sunAngularRadius};
    constants.sunIlluminance = {settings.sunIlluminance.r, settings.sunIlluminance.g, settings.sunIlluminance.b,
                                std::max(settings.cameraAltitudeKm, 0.05F)};
    constants.groundAlbedo = {settings.groundAlbedo.r, settings.groundAlbedo.g, settings.groundAlbedo.b,
                              settings.sunGlow};
    constants.transmittanceLut = device.bindlessIndex(m_transmittance);
    constants.multiScatteringLut = device.bindlessIndex(m_multiScattering);
    constants.skyViewLut = device.bindlessIndex(m_skyView);
    constants.environment = device.bindlessIndex(m_environment);
    constants.transmittanceStorage = device.bindlessStorageIndex(m_transmittance);
    constants.multiScatteringStorage = device.bindlessStorageIndex(m_multiScattering);
    constants.skyViewStorage = device.bindlessStorageIndex(m_skyView);
    constants.irradianceStorage = device.bindlessStorageIndex(m_irradiance);
    constants.linearSampler = device.bindlessIndex(m_sampler);
    constants.environmentLevels = c_environmentLevels;
    const NightSkySettings& night = settings.night;
    const auto lit = [](const Math::Color& color)
    {
        return color.r > 0.0F || color.g > 0.0F || color.b > 0.0F;
    };
    const bool nightMap = needsNightMap(night) && m_nightMap.isSet();
    const bool stars = night.stars * night.amount > 0.0F;
    constants.nightMap = nightMap ? device.bindlessIndex(m_nightMap) : 0;
    constants.skyFlags = (settings.space ? MEOW2_SKY_SPACE : 0U) |
                         (nightMap || stars || lit(night.moonDisc) || lit(night.moonLight) ? MEOW2_SKY_NIGHT : 0U);
    constants.stars = {night.stars * night.amount, night.starDensity, night.starTwinkle, night.seconds};
    constants.night = {night.amount, night.milkyWay, night.nebula, static_cast<float>(night.seed)};
    constants.nebulaColor = {night.nebulaColor.r, night.nebulaColor.g, night.nebulaColor.b, 0.0F};
    constants.nebulaColor2 = {night.nebulaColor2.r, night.nebulaColor2.g, night.nebulaColor2.b, 0.0F};
    constants.nebulaColor3 = {night.nebulaColor3.r, night.nebulaColor3.g, night.nebulaColor3.b, 0.0F};
    constants.starColor = {night.starColor.r, night.starColor.g, night.starColor.b, 0.0F};
    constants.starColor2 = {night.starColor2.r, night.starColor2.g, night.starColor2.b, 0.0F};
    constants.starColor3 = {night.starColor3.r, night.starColor3.g, night.starColor3.b, 0.0F};
    // World → the stars' space: turned about a pole that stands 45° high in the north (+Z), as at middle latitudes, so
    // stars rise and set. The transpose of a rotation turns the other way.
    const XMVECTOR pole = XMVector3Normalize(XMVectorSet(0.0F, 1.0F, 1.0F, 0.0F));
    XMFLOAT4X4 turn;
    XMStoreFloat4x4(&turn, XMMatrixRotationAxis(pole, Math::toRadians(std::fmod(night.turnDegrees, 360.0F))));
    constants.starsX = {turn._11, turn._12, turn._13, 0.0F};
    constants.starsY = {turn._21, turn._22, turn._23, 0.0F};
    constants.starsZ = {turn._31, turn._32, turn._33, 0.0F};
    Math::Vec3 moon;
    XMStoreFloat3(&moon, XMVector3Normalize(Math::load(night.moonDirection)));
    constants.moonDirection = {moon.x, moon.y, moon.z, night.moonAngularRadius};
    constants.moonDisc = {night.moonDisc.r, night.moonDisc.g, night.moonDisc.b,
                          night.moonPhase * 2.0F * std::numbers::pi_v<float>};
    constants.moonLight = {night.moonLight.r, night.moonLight.g, night.moonLight.b, 0.0F};
    std::byte* mapped = device.mappedMemory(m_constants[frameSlot]).data();
    std::memcpy(mapped, &constants, sizeof(constants));
    mapped += sizeof(constants);
    for (const StarDesc& star : m_stars)
    {
        const Shader::StarData data{
            .position = {star.position.x, star.position.y, star.position.z, star.radius},
            // No two surfaces alike: each looks at another place in the noise.
            .color = {star.color.r, star.color.g, star.color.b, static_cast<float>(star.key % 61U) * 7.0F},
            .light = {star.intensity, star.falloffDistance, star.glow, star.activity}};
        std::memcpy(mapped, &data, sizeof(data));
        mapped += sizeof(data);
    }
}

void SkyAtmosphere::addPasses(RenderGraph& graph, std::uint32_t frameSlot)
{
    using Rhi::ResourceState;
    Rhi::IRhiDevice& device = m_device.device();
    // Everything this pass needs, looked up now: the record function runs on a job.
    struct Work
    {
        std::uint32_t constants = 0;
        bool buildLuts = false;
        ResourceState perFrameState = ResourceState::Undefined;
        bool paintNight = false;
        ResourceState nightState = ResourceState::Undefined;
        std::array<std::uint32_t, c_nightMapLevels> nightLevels{};
        std::array<std::uint32_t, c_environmentLevels> environmentLevels{};
        std::array<std::uint32_t, c_prefilteredLevels> prefilteredLevels{};
    };
    Work work;
    work.constants = device.bindlessIndex(m_constants[frameSlot]);
    work.buildLuts = !m_lutsBuilt;
    // After the first frame the per-frame textures are left readable; before it they hold nothing.
    work.perFrameState = m_everDrawn ? ResourceState::ShaderRead : ResourceState::Undefined;
    work.paintNight = m_nightMap.isSet() && needsNightMap(m_settings.night) &&
                      !(m_nightPainted && samePainting(m_painted, m_settings.night));
    if (work.paintNight)
    {
        work.nightState = m_nightPainted ? ResourceState::ShaderRead : ResourceState::Undefined;
        for (std::uint32_t level = 0; level < c_nightMapLevels; ++level)
        {
            work.nightLevels[level] = device.bindlessStorageIndex(m_nightMap, level);
        }
        m_painted = m_settings.night;
        m_nightPainting = true;
    }
    for (std::uint32_t level = 0; level < c_environmentLevels; ++level)
    {
        work.environmentLevels[level] = device.bindlessStorageIndex(m_environment, level);
    }
    for (std::uint32_t level = 0; level < c_prefilteredLevels; ++level)
    {
        work.prefilteredLevels[level] = device.bindlessStorageIndex(m_prefiltered, level);
    }
    m_recorded = true;

    graph.addPass({.name = "Sky atmosphere",
                   .accesses = {},
                   .record =
                       [this, work](Rhi::IRhiCommandList& list)
                   {
                       const auto push = [&list, &work](std::uint32_t storage, std::uint32_t level, std::uint32_t size)
                       {
                           Shader::PushConstants constants{};
                           constants.frameBuffer = size;
                           constants.instanceBuffer = level;
                           constants.instance = storage;
                           constants.userData = work.constants;
                           list.setPushConstants(constants);
                       };
                       if (work.buildLuts)
                       {
                           // The multiple-scattering LUT reads the transmittance LUT, so it must be finished first.
                           list.barrier(m_transmittance, ResourceState::Undefined, ResourceState::ShaderWrite);
                           list.setPipeline(m_pipelines.get(*m_transmittancePipeline));
                           push(0, 0, 0);
                           list.dispatch(groups(c_transmittanceWidth), groups(c_transmittanceHeight));
                           list.barrier(m_transmittance, ResourceState::ShaderWrite, ResourceState::ShaderRead);
                           list.barrier(m_multiScattering, ResourceState::Undefined, ResourceState::ShaderWrite);
                           list.setPipeline(m_pipelines.get(*m_multiScatteringPipeline));
                           list.dispatch(c_multiScatteringSize, c_multiScatteringSize); // a group per texel
                           list.barrier(m_multiScattering, ResourceState::ShaderWrite, ResourceState::ShaderRead);
                       }
                       // The sky for this sun and altitude.
                       list.barrier(m_skyView, work.perFrameState, ResourceState::ShaderWrite);
                       list.setPipeline(m_pipelines.get(*m_skyViewPipeline));
                       push(0, 0, 0);
                       list.dispatch(groups(c_skyViewWidth), groups(c_skyViewHeight));
                       list.barrier(m_skyView, ResourceState::ShaderWrite, ResourceState::ShaderRead);
                       if (work.paintNight)
                       {
                           list.barrier(m_nightMap, work.nightState, ResourceState::ShaderWrite);
                           list.setPipeline(m_pipelines.get(*m_nightPipeline));
                           for (std::uint32_t level = 0; level < c_nightMapLevels; ++level)
                           {
                               const std::uint32_t size = c_nightMapSize >> level;
                               push(work.nightLevels[level], level, size);
                               list.dispatch(groups(size), groups(size));
                           }
                           list.barrier(m_nightMap, ResourceState::ShaderWrite, ResourceState::ShaderRead);
                       }
                       // The environment, every level straight from the sky-view LUT (no level reads another).
                       list.barrier(m_environment, work.perFrameState, ResourceState::ShaderWrite);
                       list.setPipeline(m_pipelines.get(*m_environmentPipeline));
                       for (std::uint32_t level = 0; level < c_environmentLevels; ++level)
                       {
                           const std::uint32_t size = std::max(c_environmentSize >> level, 1U);
                           push(work.environmentLevels[level], level, size);
                           list.dispatch(groups(size), groups(size));
                       }
                       list.barrier(m_environment, ResourceState::ShaderWrite, ResourceState::ShaderRead);
                       // Prefiltered for roughness, and the diffuse light, both read the finished environment.
                       list.barrier(m_prefiltered, work.perFrameState, ResourceState::ShaderWrite);
                       list.setPipeline(m_pipelines.get(*m_prefilterPipeline));
                       for (std::uint32_t level = 0; level < c_prefilteredLevels; ++level)
                       {
                           const std::uint32_t size = std::max(c_environmentSize >> level, 1U);
                           push(work.prefilteredLevels[level], level, size);
                           list.dispatch(groups(size), groups(size));
                       }
                       list.barrier(m_prefiltered, ResourceState::ShaderWrite, ResourceState::ShaderRead);
                       list.barrier(m_irradiance, work.perFrameState, ResourceState::ShaderWrite);
                       list.setPipeline(m_pipelines.get(*m_irradiancePipeline));
                       push(c_irradianceSourceLevel, 0, 0);
                       list.dispatch(1);
                       list.barrier(m_irradiance, ResourceState::ShaderWrite, ResourceState::ShaderRead);
                   },
                   .small = false});
}

void SkyAtmosphere::endFrame()
{
    if (m_recorded)
    {
        m_lutsBuilt = true;
        m_everDrawn = true;
        m_recorded = false;
        m_nightPainted = m_nightPainted || m_nightPainting;
        m_nightPainting = false;
    }
}

void SkyAtmosphere::drawSky(Rhi::IRhiCommandList& list, std::uint32_t frameSlot, std::uint32_t frameConstants,
                            const Math::Vec3& camera, std::uint32_t samples) const
{
    Shader::PushConstants push{};
    push.frameBuffer = frameConstants;
    push.userData = m_device.device().bindlessIndex(m_constants[frameSlot]);
    list.setPipeline(m_pipelines.get(m_pipelines.variant(*m_skyPipeline, samples)));
    list.setPushConstants(push);
    list.draw(3);

    // The stars, farthest first, each with its glow: a near one hides a far one's light.
    std::vector<std::pair<float, std::uint32_t>> order;
    order.reserve(m_stars.size());
    for (std::uint32_t i = 0; i < m_stars.size(); ++i)
    {
        const Math::Vec3& at = m_stars[i].position;
        order.emplace_back(std::hypot(at.x - camera.x, at.y - camera.y, at.z - camera.z), i);
    }
    std::ranges::sort(order, std::greater{});
    for (const auto& [distance, star] : order)
    {
        push.instance = star;
        list.setPipeline(m_pipelines.get(m_pipelines.variant(*m_starDiscPipeline, samples)));
        list.setPushConstants(push);
        list.draw(6);
        if (m_stars[star].glow > 0.0F)
        {
            list.setPipeline(m_pipelines.get(m_pipelines.variant(*m_starGlowPipeline, samples)));
            list.setPushConstants(push);
            list.draw(6);
        }
    }
}

SkyShadingInputs SkyAtmosphere::shadingInputs() const
{
    Rhi::IRhiDevice& device = m_device.device();
    return {.environmentMap = device.bindlessIndex(m_prefiltered),
            .environmentLevels = c_prefilteredLevels,
            .irradianceBuffer = device.bindlessIndex(m_irradiance),
            .transmittanceLut = m_settings.space ? 0 : device.bindlessIndex(m_transmittance),
            .environmentSampler = device.bindlessIndex(m_sampler)};
}
} // namespace Meow2::Renderer
