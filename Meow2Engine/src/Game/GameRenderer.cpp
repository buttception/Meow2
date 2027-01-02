/// @file
/// @brief GameRenderer (GameRenderer.h).

#include <Meow2/Game/GameRenderer.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Math/Bounds.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <string_view>
#include <utility>

namespace Meow2::Game
{
namespace
{
/// @brief A cooked shader's AssetId from its `.meta` id.
AssetId shaderId(std::string_view text)
{
    return Uuid::parse(text).and_then([](const Uuid& uuid) { return AssetId::fromUuid(uuid); }).value_or(AssetId{});
}

constexpr Rhi::RhiFormat c_sceneFormat = Rhi::RhiFormat::Rgba16Float; ///< The scene's HDR colour.
constexpr Math::Color c_clear{.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
/// @brief The selection mask's format: one channel (the RHI has no 8-bit single-channel format).
constexpr Rhi::RhiFormat c_maskFormat = Rhi::RhiFormat::R32Float;
/// @brief The pick buffer's size: the header (the record count) and MEOW2_PICK_CAPACITY records.
constexpr std::uint64_t c_pickBytes =
    MEOW2_PICK_HEADER_BYTES + std::uint64_t{MEOW2_PICK_CAPACITY} * MEOW2_PICK_RECORD_BYTES;
} // namespace

GameRenderer::GameRenderer(const GameRendererDeps& deps, const GameRendererDesc& desc)
    : m_deps(deps)
    , m_desc(desc)
{
}

Result<std::unique_ptr<GameRenderer>> GameRenderer::create(const GameRendererDeps& deps, const GameRendererDesc& desc)
{
    auto renderer = std::make_unique<GameRenderer>(deps, desc);
    Result<std::unique_ptr<Renderer::RenderDevice>> device =
        Renderer::RenderDevice::create({.backend = desc.backend,
                                        .appName = desc.appName,
                                        .validation = desc.validation,
                                        .presentation = desc.presentation,
                                        .recordingThreads = deps.jobs.threadCount()},
                                       deps.log);
    if (!device)
    {
        return Unexpected<Error>{device.error()};
    }
    renderer->m_device = std::move(*device);
    renderer->m_pipelines = std::make_unique<Renderer::PipelineLibrary>(
        Renderer::PipelineLibraryDeps{*renderer->m_device, deps.assets, deps.events, deps.log});

    // The sky lights the scene and is drawn behind it; the GPU scene draws through the deferred path with shadows.
    Result<std::unique_ptr<Renderer::SkyAtmosphere>> sky = Renderer::SkyAtmosphere::create(
        *renderer->m_device, *renderer->m_pipelines,
        {.shader = shaderId("01a1b5e2-3c16-8000-80a4-7b19d2e6c057"), .colorFormat = c_sceneFormat});
    if (!sky)
    {
        return Unexpected<Error>{sky.error()};
    }
    renderer->m_sky = std::move(*sky);
    Result<std::unique_ptr<Renderer::GpuScene>> scene = renderer->makeScene();
    if (!scene)
    {
        return Unexpected<Error>{scene.error()};
    }
    renderer->m_scene = std::move(*scene);
    renderer->m_toneMapShader = shaderId("01a1b5e2-3c17-8000-80a4-7b19d2e6c058");
    renderer->m_debug =
        std::make_unique<Renderer::RenderDebug>(*renderer->m_pipelines, renderer->m_toneMapShader, deps.log);
    renderer->m_capture = std::make_unique<Renderer::FrameCapture>(
        *renderer->m_device, *renderer->m_pipelines, shaderId("01a1b5e2-3c18-8000-80a4-7b19d2e6c059"), deps.log);
    if (Result<void> overlays = renderer->makeOverlayPipelines(); !overlays)
    {
        return Unexpected<Error>{overlays.error()};
    }
    Result<Renderer::PipelineId> outline = renderer->m_pipelines->add(
        Renderer::GraphicsPipelineRequest{.shader = shaderId("01a1b5e2-3c1f-8000-80a4-7b19d2e6c060"),
                                          .colorFormat = c_sceneFormat,
                                          .depthFormat = Rhi::RhiFormat::Unknown,
                                          .depthWrite = false,
                                          .name = "Selection outline"});
    if (!outline)
    {
        return Unexpected<Error>{outline.error()};
    }
    renderer->m_outlinePipeline = *outline;

    // The pick records: a count, then {instance, depth, distance} records (MEOW2_PICK_*); one GPU buffer, a readback
    // per slot.
    Rhi::IRhiDevice& rhi = renderer->m_device->device();
    Result<Rhi::BufferHandle> pick = rhi.createBuffer(
        {.size = c_pickBytes, .memory = Rhi::RhiMemory::GpuOnly, .tag = Memory::MemTag::Renderer, .name = "Pick"});
    if (!pick)
    {
        return Unexpected<Error>{pick.error()};
    }
    renderer->m_pickBuffer = *pick;
    for (std::uint32_t slot = 0; slot < Rhi::c_maxFramesInFlight; ++slot)
    {
        Result<Rhi::BufferHandle> readback = rhi.createBuffer({.size = c_pickBytes,
                                                               .memory = Rhi::RhiMemory::Readback,
                                                               .tag = Memory::MemTag::Renderer,
                                                               .name = std::format("Pick readback {}", slot)});
        if (!readback)
        {
            return Unexpected<Error>{readback.error()};
        }
        renderer->m_pickReadback[slot] = *readback;
    }
    return renderer;
}

Result<void> GameRenderer::makeOverlayPipelines()
{
    // From the debug-view variant, whose vertex output carries the instance index. No depth test: a pick finds every
    // surface under the cursor (sorted on the CPU), and the outline shows a selected object behind others.
    const Renderer::DrawPipelineOptions common{
        .options = {{"DEBUG_VIEW", "1"}}, .depthTest = false, .depthWrite = false, .colorFormat = c_maskFormat};
    Renderer::DrawPipelineOptions pick = common;
    pick.pixelEntry = "psPick";
    pick.name = "Pick";
    Result<Renderer::DrawPipelines> pickPipelines = m_scene->makeDrawPipelines(pick);
    if (!pickPipelines)
    {
        return Unexpected<Error>{pickPipelines.error()};
    }
    Renderer::DrawPipelineOptions mask = common;
    mask.pixelEntry = "psSelectionMask";
    mask.name = "Selection mask";
    Result<Renderer::DrawPipelines> maskPipelines = m_scene->makeDrawPipelines(mask);
    if (!maskPipelines)
    {
        return Unexpected<Error>{maskPipelines.error()};
    }
    m_pickPipelines = *pickPipelines;
    m_maskPipelines = *maskPipelines;
    return {};
}

void GameRenderer::requestPick(ViewportId viewport, std::uint32_t x, std::uint32_t y)
{
    m_pickRequest = PickRequest{.viewport = viewport, .x = x, .y = y};
}

std::optional<PickResult> GameRenderer::takePickResult()
{
    return std::exchange(m_pickResult, std::nullopt);
}

bool GameRenderer::pickPending() const
{
    return m_pickRequest.has_value() ||
           std::ranges::any_of(m_pickInFlight, [](const std::optional<PickRequest>& slot) { return slot.has_value(); });
}

void GameRenderer::requestScreenshot(ViewportId viewport)
{
    m_shotRequest = viewport;
}

std::optional<ViewportImage> GameRenderer::takeScreenshot()
{
    return std::exchange(m_shotResult, std::nullopt);
}

bool GameRenderer::screenshotPending() const
{
    return m_shotRequest.has_value() || std::ranges::any_of(m_shotInFlight, [](const std::optional<ShotInFlight>& slot)
                                                            { return slot.has_value(); });
}

Result<void> GameRenderer::recordScreenshot(const Renderer::RenderGraph& graph, std::uint32_t slot,
                                            std::vector<Rhi::IRhiCommandList*>& lists)
{
    if (!m_shotRequest || *m_shotRequest >= m_viewports.size() || !m_viewports[*m_shotRequest].drawn)
    {
        return {}; // not drawn this frame (hidden, no camera): the request waits for a frame that draws it
    }
    const ViewportId id = *std::exchange(m_shotRequest, std::nullopt);
    Viewport& viewport = m_viewports[id];
    Rhi::IRhiDevice& device = m_device->device();
    const std::uint32_t width = viewport.swapchain ? viewport.swapchain->width() : viewport.width;
    const std::uint32_t height = viewport.swapchain ? viewport.swapchain->height() : viewport.height;
    if (m_shotInFlight[slot])
    {
        device.destroy(m_shotInFlight[slot]->buffer); // never read: a newer frame in the same slot replaces it
        m_shotInFlight[slot].reset();
    }
    // Made per screenshot, at the viewport's size: screenshots are rare, and the size changes with the widget.
    Result<Rhi::BufferHandle> buffer = device.createBuffer({.size = std::uint64_t{width} * height * 4,
                                                            .memory = Rhi::RhiMemory::Readback,
                                                            .tag = Memory::MemTag::Renderer,
                                                            .name = std::format("Screenshot {}", viewport.name)});
    if (!buffer)
    {
        return Unexpected<Error>{buffer.error()};
    }
    // A list of its own after every other, so it copies what the tone map and the overlays left. Thread 0: this one.
    Result<Rhi::IRhiCommandList*> list = device.commandList(0);
    if (!list)
    {
        device.destroy(*buffer);
        return Unexpected<Error>{list.error()};
    }
    Rhi::RhiFormat format = Renderer::OffscreenTarget::format();
    if (viewport.swapchain)
    {
        (*list)->copySwapchainToBuffer(*viewport.swapchain, *buffer);
        format = viewport.swapchain->format();
    }
    else
    {
        // From where the frame left it: the offscreen readback (tests) already made it a copy source; otherwise as
        // the graph left it (a colour target, or shader-read after a capture's copy).
        const Rhi::ResourceState before = m_desc.readBackOffscreen     ? Rhi::ResourceState::CopySource
                                          : viewport.offscreenResource ? graph.finalState(*viewport.offscreenResource)
                                                                       : Rhi::ResourceState::ColorTarget;
        if (before != Rhi::ResourceState::CopySource)
        {
            (*list)->barrier(viewport.offscreen->texture(), before, Rhi::ResourceState::CopySource);
        }
        (*list)->copyTextureToBuffer(viewport.offscreen->texture(), *buffer);
    }
    (*list)->barrier(*buffer, Rhi::ResourceState::CopyTarget, Rhi::ResourceState::HostRead);
    lists.push_back(*list);
    m_shotInFlight[slot] =
        ShotInFlight{.viewport = id, .width = width, .height = height, .format = format, .buffer = *buffer};
    return {};
}

void GameRenderer::readScreenshot(std::uint32_t slot)
{
    std::optional<ShotInFlight> shot = std::exchange(m_shotInFlight[slot], std::nullopt);
    if (!shot)
    {
        return;
    }
    const std::span<const std::byte> bytes = m_device->device().mappedMemory(shot->buffer);
    ViewportImage image{.viewport = shot->viewport, .width = shot->width, .height = shot->height, .rgba = {}};
    const std::size_t size = std::size_t{shot->width} * shot->height * 4;
    image.rgba.assign(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(std::min(size, bytes.size())));
    image.rgba.resize(size);
    const bool bgra = shot->format == Rhi::RhiFormat::Bgra8Srgb;
    for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4)
    {
        if (bgra)
        {
            std::swap(image.rgba[i], image.rgba[i + 2]);
        }
        image.rgba[i + 3] = std::byte{255}; // a swapchain's alpha means nothing on screen
    }
    m_device->device().destroy(shot->buffer);
    m_shotResult = std::move(image);
}

void GameRenderer::setOutline(ViewportId viewport, bool outline)
{
    m_viewports.at(viewport).outline = outline;
}

void GameRenderer::setParallax(ViewportId viewport, bool parallax)
{
    m_viewports.at(viewport).parallax = parallax;
}

void GameRenderer::setCameraEffects(ViewportId viewport, bool effects)
{
    m_viewports.at(viewport).cameraEffects = effects;
}

void GameRenderer::setHasSelection(bool any)
{
    m_hasSelection = any;
}

void GameRenderer::setSpriteLighting(const Renderer::SpriteLighting& lighting)
{
    m_spriteLighting = lighting;
}

void GameRenderer::setSprites(const Renderer::SpriteList& sprites)
{
    m_sprites = sprites; // the tilemaps are shared, only the separate sprites are copied
}

void GameRenderer::setEffects(const Effects::EffectFrame& effects)
{
    m_effectFrame = effects;
}

void GameRenderer::setCompute(std::span<const Effects::ComputeRun> runs)
{
    m_computeRuns.assign(runs.begin(), runs.end());
}

std::vector<Effects::ComputeResult> GameRenderer::takeComputeResults()
{
    return m_computePass ? m_computePass->takeResults() : std::vector<Effects::ComputeResult>{};
}

void GameRenderer::setNebulas(std::span<const Effects::NebulaVolume> volumes, const Effects::NebulaNoise* noise)
{
    if (!m_nebulaPass)
    {
        if (volumes.empty())
        {
            return;
        }
        m_nebulaPass = std::make_unique<Renderer::NebulaPass>(
            *m_device, *m_pipelines, shaderId("01a1b5e2-3c2d-8000-80a4-7b19d2e6c06e"), c_sceneFormat, m_deps.log);
    }
    m_nebulaPass->setVolumes(volumes, noise);
}

void GameRenderer::setStars(std::span<const Renderer::StarDesc> stars)
{
    m_stars.assign(stars.begin(), stars.end());
}

void GameRenderer::setSelectedSprites(std::span<const std::uint32_t> entities)
{
    m_selectedSprites.assign(entities.begin(), entities.end());
    std::ranges::sort(m_selectedSprites); // looked up per quad when the mask is drawn
}

void GameRenderer::setDebugViewport(std::optional<ViewportId> viewport)
{
    m_debugViewport = viewport;
}

Renderer::RenderDebugState& GameRenderer::debugState()
{
    return m_debug->state();
}

void GameRenderer::setGrid(bool on)
{
    m_gridOn = on;
}

bool GameRenderer::debugFailed() const
{
    return m_debug->failed();
}

void GameRenderer::updateOverlay(Renderer::PerformanceOverlay& overlay, ViewportId viewport, float frameMilliseconds,
                                 float workMilliseconds) const
{
    const Viewport& shown = m_viewports.at(viewport);
    overlay.update(m_device->device(), frameMilliseconds, workMilliseconds,
                   {.width = shown.width,
                    .height = shown.height,
                    .objects = m_scene->instanceCount(),
                    .lights = m_scene->lightCount(),
                    .textures = m_scene->textureCount()});
}

RenderStats GameRenderer::stats() const
{
    Rhi::IRhiDevice& device = m_device->device(); // memoryStats() asks the driver: not const
    Renderer::LightShadowStats shadows{};
    Renderer::OcclusionStats occlusion{};
    for (const Viewport& viewport : m_viewports)
    {
        const Renderer::OcclusionStats hidden = m_scene->occlusionStats(viewport.view);
        occlusion.instances += hidden.instances;
        occlusion.instancesHidden += hidden.instancesHidden;
        occlusion.instancesSimpler += hidden.instancesSimpler;
        occlusion.meshletsHidden += hidden.meshletsHidden;
        occlusion.valid = occlusion.valid || hidden.valid;
        const Renderer::LightShadowStats view = m_scene->lightShadowStats(viewport.view);
        shadows.lights += view.lights;
        shadows.dropped += view.dropped;
        shadows.maps += view.maps;
        shadows.staticDrawn += view.staticDrawn;
        shadows.mapsDrawn += view.mapsDrawn;
    }
    return RenderStats{.backend = m_device->backend() == Rhi::RhiBackend::D3D12 ? "D3D12" : "Vulkan",
                       .gpu = device.adapter().name,
                       .gpuMemory = device.memoryStats(),
                       .validationErrors = device.validationErrorCount(),
                       .instances = m_scene->instanceCount(),
                       .meshes = m_scene->meshCount(),
                       .materials = m_scene->materialCount(),
                       .textures = m_scene->textureCount(),
                       .lights = m_scene->lightCount(),
                       .lightShadows = shadows,
                       .occlusion = occlusion,
                       .meshlets = m_scene->usesMeshlets()};
}

void GameRenderer::setOverlay(ViewportId viewport, ViewportOverlay overlay)
{
    m_viewports.at(viewport).overlay = std::move(overlay);
}

void GameRenderer::setWorldUi(std::vector<GameUi::UiPanelPicture> panels)
{
    m_worldUi = std::move(panels);
}

Renderer::UiPass& GameRenderer::uiPass(std::uint32_t slot)
{
    if (!m_uiPass)
    {
        m_uiPass = std::make_unique<Renderer::UiPass>(*m_device, *m_pipelines,
                                                      shaderId("01a24c62-5a10-8000-80a8-ab5e98d7d172"), m_deps.log);
        m_uiPass->beginFrame(slot); // made mid-frame: this frame's buffers start here
    }
    return *m_uiPass;
}

void GameRenderer::setUi(ViewportId viewport, std::vector<GameUi::UiQuad> quads)
{
    m_viewports.at(viewport).ui = std::move(quads);
}

bool pickedBefore(const PickHit& a, const PickHit& b)
{
    if (a.distance != b.distance)
    {
        return a.distance < b.distance; // what covers the cursor's pixel first
    }
    if (a.sprite != b.sprite)
    {
        return a.sprite > b.sprite; // the one drawn later is on top (meshes all have 0)
    }
    return a.depth != b.depth ? a.depth > b.depth : a.instance < b.instance;
}

void GameRenderer::readPick(std::uint32_t slot)
{
    std::optional<PickRequest> request = std::exchange(m_pickInFlight[slot], std::nullopt);
    if (!request)
    {
        return;
    }
    const std::span<const std::byte> bytes = m_device->device().mappedMemory(m_pickReadback[slot]);
    const auto word = [&bytes](std::size_t offset)
    {
        std::uint32_t value = 0;
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
        return value;
    };
    // Every fragment near the cursor appended one record. Each instance is kept once, at its closest pixel to the
    // cursor and its nearest depth there: what covers the cursor's own pixel beats something nearer that only covers
    // a pixel beside it (the window is there for thin things, not to reorder what's right under the cursor).
    const std::uint32_t count = std::min(word(0), static_cast<std::uint32_t>(MEOW2_PICK_CAPACITY));
    std::vector<PickHit> records;
    records.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const std::size_t offset = MEOW2_PICK_HEADER_BYTES + static_cast<std::size_t>(i) * MEOW2_PICK_RECORD_BYTES;
        records.push_back({.instance = word(offset),
                           .depth = std::bit_cast<float>(word(offset + 4)),
                           .distance = word(offset + 8),
                           .sprite = word(offset + 12)});
    }
    m_pickResult =
        PickResult{.viewport = request->viewport, .x = request->x, .y = request->y, .hits = orderPickHits(records)};
}

std::vector<PickHit> orderPickHits(std::span<const PickHit> records)
{
    std::vector<PickHit> meshes;
    std::vector<PickHit> sprites;
    for (const PickHit& record : records)
    {
        // A sprite's id is its entity, so a tilemap's tiles and a 9-slice's cells are one hit.
        std::vector<PickHit>& hits = record.sprite != 0 ? sprites : meshes;
        const auto found =
            std::ranges::find_if(hits, [&record](const PickHit& hit) { return hit.instance == record.instance; });
        if (found == hits.end())
        {
            hits.push_back(record);
        }
        else if (pickedBefore(record, *found))
        {
            *found = record;
        }
    }
    // Closest to the cursor first, then on top. Meshes and sprites are each sorted by their own rule (meshes by depth,
    // sprites by draw order: they don't write depth, and those on one plane have the same depth), then interleaved by
    // distance and depth, so a mesh in front of a sprite still comes first. Interleaving two sorted lists keeps each
    // list's order, which one sort over both couldn't: the two rules don't make one consistent order. (A hand-written
    // loop, not std::merge: the sprite list isn't sorted by depth, which std::merge would require of both.)
    std::ranges::sort(meshes, pickedBefore);
    std::ranges::sort(sprites, pickedBefore);
    std::vector<PickHit> hits;
    hits.reserve(meshes.size() + sprites.size());
    std::size_t mesh = 0;
    std::size_t sprite = 0;
    while (mesh < meshes.size() || sprite < sprites.size())
    {
        const bool takeMesh =
            sprite == sprites.size() || (mesh < meshes.size() && (meshes[mesh].distance != sprites[sprite].distance
                                                                      ? meshes[mesh].distance < sprites[sprite].distance
                                                                      : meshes[mesh].depth >= sprites[sprite].depth));
        hits.push_back(takeMesh ? meshes[mesh++] : sprites[sprite++]);
    }
    return hits;
}

bool GameRenderer::ensureMask(Viewport& viewport)
{
    Rhi::IRhiDevice& device = m_device->device();
    if (viewport.mask.isSet() && viewport.maskWidth == viewport.sceneWidth &&
        viewport.maskHeight == viewport.sceneHeight)
    {
        return true;
    }
    device.destroy(viewport.mask);
    viewport.mask = {};
    Result<Rhi::TextureHandle> mask = device.createTexture({.width = viewport.sceneWidth,
                                                            .height = viewport.sceneHeight,
                                                            .format = c_maskFormat,
                                                            .renderTarget = true,
                                                            .tag = Memory::MemTag::Renderer,
                                                            .name = viewport.name + " selection mask"});
    if (!mask)
    {
        MEOW2_LOG_WARN(m_deps.log, "Viewport '{}': no selection mask: {}", viewport.name, mask.error());
        return false;
    }
    viewport.mask = *mask;
    viewport.maskState = Rhi::ResourceState::Undefined;
    viewport.maskWidth = viewport.sceneWidth;
    viewport.maskHeight = viewport.sceneHeight;
    return true;
}

Result<std::unique_ptr<Renderer::GpuScene>> GameRenderer::makeScene() const
{
    Result<std::unique_ptr<Renderer::GpuScene>> scene =
        Renderer::GpuScene::create(*m_device, *m_pipelines,
                                   {.shader = shaderId("01a1b5e2-3c12-8000-80a4-7b19d2e6c053"),
                                    .deferredShader = shaderId("01a1b5e2-3c1c-8000-80a4-7b19d2e6c05d"),
                                    .shadowShader = shaderId("01a1b5e2-3c1e-8000-80a4-7b19d2e6c05f"),
                                    .rayShadowShader = shaderId("01a1b5e2-3c23-8000-80a4-7b19d2e6c064"),
                                    .probeShader = shaderId("01a1b5e2-3c26-8000-80a4-7b19d2e6c067"),
                                    .occlusionShader = shaderId("01a1b5e2-3c27-8000-80a4-7b19d2e6c068"),
                                    .screenSpaceShader = shaderId("01a1b5e2-3c29-8000-80a4-7b19d2e6c06a"),
                                    .fogShader = shaderId("01a1b5e2-3c2a-8000-80a4-7b19d2e6c06b"),
                                    .resolveShader = shaderId("01a1b5e2-3c2e-8000-80a4-7b19d2e6c06f"),
                                    .instanceCapacity = m_desc.instanceCapacity,
                                    .colorFormat = c_sceneFormat});
    if (!scene)
    {
        return Unexpected<Error>{scene.error()};
    }
    (*scene)->setSky(m_sky.get());
    (*scene)->setDeferred(true);
    // 1024 per cascade: each view has its own maps (two maps a cascade), so two viewports at 2048 would take 256 MB.
    (*scene)->setShadows({.enabled = true, .cascades = {.count = 4, .resolution = 1024}});
    (*scene)->setRayShadows(m_rayShadows);
    (*scene)->setScreenSpace(m_screenSpace);
    (*scene)->setFog(m_fog);
    (*scene)->setBouncedLight(m_bouncedLight, m_bounceIntensity);
    (*scene)->setBouncedLightSettings(m_bounceSettings);
    (*scene)->setLighting({.sunDirection = m_sunDirection,
                           .sunColor = m_sunColor,
                           .sunIntensity = m_sunIntensity,
                           .exposure = m_exposure,
                           .sunAngle = m_sunAngle});
    return scene;
}

Result<void> GameRenderer::resetScene()
{
    Result<std::unique_ptr<Renderer::GpuScene>> fresh = makeScene();
    if (!fresh)
    {
        return Unexpected<Error>{fresh.error()};
    }
    return showScene(std::move(*fresh));
}

Result<void> GameRenderer::showScene(std::unique_ptr<Renderer::GpuScene> scene)
{
    m_copiedAhead = nullptr; // what's left is copied when it's drawn
    // The old scene's buffers may still be in use by frames in flight; its destructor hands them to the device's
    // deferred destruction. Views are per scene, so each viewport after the first gets a view in the new one.
    m_scene = std::move(scene);
    for (std::size_t i = 1; i < m_viewports.size(); ++i)
    {
        Result<Renderer::ViewId> view = m_scene->addView();
        if (!view)
        {
            return Unexpected<Error>{view.error()};
        }
        m_viewports[i].view = *view;
    }
    // Draw pipelines belong to their scene; a pick in flight named the old scene's instances.
    m_pickInFlight = {};
    m_pickResult.reset();
    for (Viewport& viewport : m_viewports)
    {
        if (viewport.autoExposure)
        {
            viewport.autoExposure->reset(); // another scene may be much brighter or darker: no slow fade into it
        }
        viewport.upscaler.reset(); // it holds pictures of the old scene
    }
    // The debug views' pipelines are the old scene's too: new tools, the same settings (frozen culling starts over).
    const Renderer::RenderDebugState debugState = m_debug->state();
    m_debug = std::make_unique<Renderer::RenderDebug>(*m_pipelines, m_toneMapShader, m_deps.log);
    m_debug->state() = debugState;
    return makeOverlayPipelines();
}

void GameRenderer::setEnvironment(const Scene::Environment& environment)
{
    m_environment = environment;
    const Scene::KeyLight key = Scene::keyLight(environment); // the sun, or the moon at night
    m_sunDirection = key.direction;
    m_sunColor = key.color;
    m_sunIntensity = key.intensity;
    m_sunAngle = Math::toRadians(key.sizeDegrees);
    m_exposure = environment.exposure;
    m_rayShadows = environment.rayTracedShadows;
    m_scene->setRayShadows(m_rayShadows);
    m_screenSpace = Renderer::screenSpaceSettings(environment);
    m_scene->setScreenSpace(m_screenSpace);
    m_fog = Renderer::fogSettings(environment);
    m_scene->setFog(m_fog);
    m_twoD = environment.mode == Scene::SceneMode::TwoD;
    m_bouncedLight = environment.bouncedLight && !m_twoD; // 2D scenes have their own (LightOccluders2D.h)
    m_bounceIntensity = std::isfinite(environment.bounceIntensity) ? std::max(environment.bounceIntensity, 0.0F) : 0.0F;
    m_scene->setBouncedLight(m_bouncedLight, m_bounceIntensity);
    m_bounceSettings = Renderer::bouncedLightSettings(environment.bounceQuality, environment.bounceTracing);
    m_scene->setBouncedLightSettings(m_bounceSettings);
    m_background = environment.background;
    const bool adapt = environment.autoExposure && !m_twoD; // a 2D scene's colours are shown as they are
    if (adapt && !m_autoExposure)
    {
        for (Viewport& viewport : m_viewports)
        {
            if (viewport.autoExposure)
            {
                viewport.autoExposure->reset(); // turned on: start from what's seen now
            }
        }
    }
    m_autoExposure = adapt ? std::optional{Renderer::autoExposureSettings(environment)} : std::nullopt;
    m_bloom = Renderer::bloomSettings(environment);
    m_effects = Renderer::cameraEffectsSettings(environment);
    m_scene->setLighting({.sunDirection = m_sunDirection,
                          .sunColor = m_sunColor,
                          .sunIntensity = m_sunIntensity,
                          .exposure = m_exposure,
                          .sunAngle = m_sunAngle});
}

GameRenderer::~GameRenderer()
{
    if (m_device && m_device->hasDevice())
    {
        m_device->device().waitIdle();
        m_positionView.reset(); // their GPU objects go while the device is still there
        m_capture.reset();
        m_grid.reset();
        for (Viewport& viewport : m_viewports)
        {
            m_device->device().destroy(viewport.color);
            m_device->device().destroy(viewport.depth);
            m_device->device().destroy(viewport.mask);
            viewport.swapchain.reset();
            viewport.offscreen.reset();
            viewport.debugLines.reset();
            viewport.screenLines.reset();
        }
        m_device->device().destroy(m_pickBuffer);
        for (std::optional<ShotInFlight>& shot : m_shotInFlight)
        {
            if (shot)
            {
                m_device->device().destroy(shot->buffer);
            }
        }
        for (const Rhi::BufferHandle readback : m_pickReadback)
        {
            m_device->device().destroy(readback);
        }
    }
    m_viewports.clear();
    m_toneMaps.clear();
    m_debug.reset();
    m_scene.reset();
    m_sky.reset();
    m_pipelines.reset();
}

Result<ViewportId> GameRenderer::addWindowViewport(const Platform::NativeWindowHandle& window, std::uint32_t width,
                                                   std::uint32_t height, std::string name)
{
    if (window.type == Platform::NativeWindowType::None)
    {
        return fail(ErrorCode::Unsupported, std::format("viewport '{}' has no native window to draw into", name));
    }
    Viewport viewport;
    viewport.name = std::move(name);
    viewport.window = window;
    viewport.width = width;
    viewport.height = height;
    Result<std::unique_ptr<Rhi::IRhiSwapchain>> swapchain =
        m_device->device().createSwapchain({.window = window,
                                            .width = std::max(width, 1U),
                                            .height = std::max(height, 1U),
                                            .vsync = true, // an editor shouldn't spin the GPU at hundreds of frames
                                            .name = viewport.name});
    if (!swapchain)
    {
        return Unexpected<Error>{swapchain.error()};
    }
    viewport.swapchain = std::move(*swapchain);
    if (!m_viewports.empty())
    {
        Result<Renderer::ViewId> view = m_scene->addView();
        if (!view)
        {
            return Unexpected<Error>{view.error()};
        }
        viewport.view = *view;
    }
    m_viewports.push_back(std::move(viewport));
    return static_cast<ViewportId>(m_viewports.size() - 1);
}

Result<ViewportId> GameRenderer::addOffscreenViewport(std::uint32_t width, std::uint32_t height, std::string name)
{
    Viewport viewport;
    viewport.name = std::move(name);
    viewport.width = width;
    viewport.height = height;
    Result<std::unique_ptr<Renderer::OffscreenTarget>> target =
        Renderer::OffscreenTarget::create(m_device->device(), width, height);
    if (!target)
    {
        return Unexpected<Error>{target.error()};
    }
    viewport.offscreen = std::move(*target);
    if (!m_viewports.empty())
    {
        Result<Renderer::ViewId> view = m_scene->addView();
        if (!view)
        {
            return Unexpected<Error>{view.error()};
        }
        viewport.view = *view;
    }
    m_viewports.push_back(std::move(viewport));
    return static_cast<ViewportId>(m_viewports.size() - 1);
}

void GameRenderer::resize(ViewportId viewport, std::uint32_t width, std::uint32_t height)
{
    m_viewports.at(viewport).width = width;
    m_viewports.at(viewport).height = height;
}

void GameRenderer::setVisible(ViewportId viewport, bool visible)
{
    m_viewports.at(viewport).visible = visible;
}

void GameRenderer::setRenderScale(ViewportId viewport, float scale)
{
    m_viewports.at(viewport).renderScale = std::clamp(scale, 0.25F, 1.0F);
}

float GameRenderer::renderScale(ViewportId viewport) const
{
    return m_viewports.at(viewport).renderScale;
}

void GameRenderer::setUpscaling(ViewportId viewport, const Renderer::UpscalingSettings& settings)
{
    m_viewports.at(viewport).upscaling = settings;
}

const Renderer::UpscalingSettings& GameRenderer::upscaling(ViewportId viewport) const
{
    return m_viewports.at(viewport).upscaling;
}

void GameRenderer::setAntiAliasing(ViewportId viewport, Renderer::AntiAliasing antiAliasing)
{
    m_viewports.at(viewport).antiAliasing = antiAliasing;
}

Renderer::AntiAliasing GameRenderer::antiAliasing(ViewportId viewport) const
{
    return m_viewports.at(viewport).antiAliasing;
}

std::string GameRenderer::upscalerRunning(ViewportId viewport) const
{
    const Viewport& found = m_viewports.at(viewport);
    return found.upscaled && found.upscaler ? found.upscaler->running() : std::string{};
}

bool GameRenderer::upscales(ViewportId id) const
{
    // Sprites have no motion vectors, which is all a 2D scene has. The outline and the debug tools work on the scene's
    // own pixels.
    const Viewport& viewport = m_viewports[id];
    return viewport.upscaling.method != Renderer::UpscalingMethod::Off && !m_twoD && m_debugViewport != id &&
           !viewport.outline && m_scene->drawsDeferred();
}

bool GameRenderer::wasDrawn(ViewportId viewport) const
{
    return m_viewports.at(viewport).drawn;
}

std::pair<std::uint32_t, std::uint32_t> GameRenderer::sceneSize(ViewportId viewport) const
{
    const Viewport& found = m_viewports.at(viewport);
    return {found.sceneWidth, found.sceneHeight};
}

Renderer::OffscreenTarget* GameRenderer::offscreenTarget(ViewportId viewport)
{
    return m_viewports.at(viewport).offscreen.get();
}

bool GameRenderer::ensureSceneTextures(Viewport& viewport, bool upscaling)
{
    // The scene is drawn at the render scale; the tone map scales it up to the output. Or an upscaler does.
    const auto scaled = [&viewport](std::uint32_t size)
    {
        return std::max(1U, static_cast<std::uint32_t>(std::lround(static_cast<float>(size) * viewport.renderScale)));
    };
    const auto [width, height] =
        upscaling ? Renderer::upscalingRenderSize(viewport.width, viewport.height, viewport.upscaling.quality)
                  : std::pair{scaled(viewport.width), scaled(viewport.height)};
    if (viewport.color.isSet() && viewport.sceneWidth == width && viewport.sceneHeight == height)
    {
        return true;
    }
    Rhi::IRhiDevice& device = m_device->device();
    device.destroy(viewport.color); // deferred until the GPU is done with them
    device.destroy(viewport.depth);
    viewport.color = {};
    viewport.depth = {};
    Result<Rhi::TextureHandle> color = device.createTexture({.width = width,
                                                             .height = height,
                                                             .format = c_sceneFormat,
                                                             .renderTarget = true,
                                                             .tag = Memory::MemTag::Renderer,
                                                             .name = viewport.name + " scene colour"});
    Result<Rhi::TextureHandle> depth = device.createTexture({.width = width,
                                                             .height = height,
                                                             .format = Rhi::RhiFormat::D32Float,
                                                             .renderTarget = true,
                                                             .tag = Memory::MemTag::Renderer,
                                                             .name = viewport.name + " depth"});
    if (!color || !depth)
    {
        if (color)
        {
            device.destroy(*color);
        }
        if (depth)
        {
            device.destroy(*depth);
        }
        MEOW2_LOG_WARN(m_deps.log, "Viewport '{}': no scene textures at {}x{}", viewport.name, width, height);
        return false;
    }
    viewport.color = *color;
    viewport.depth = *depth;
    viewport.sceneWidth = width;
    viewport.sceneHeight = height;
    return true;
}

Renderer::ToneMapPass* GameRenderer::toneMapFor(Rhi::RhiFormat format)
{
    if (const auto found = m_toneMaps.find(format); found != m_toneMaps.end())
    {
        return found->second.get();
    }
    Result<std::unique_ptr<Renderer::ToneMapPass>> pass =
        Renderer::ToneMapPass::create(*m_pipelines, m_toneMapShader, format);
    if (!pass)
    {
        MEOW2_LOG_ERROR(m_deps.log, "No tone map pass: {}", pass.error());
        return nullptr;
    }
    return m_toneMaps.emplace(format, std::move(*pass)).first->second.get();
}

Result<void> GameRenderer::renderFrame(std::span<const std::optional<ViewportCamera>> cameras)
{
    // Which viewports draw: visible, with a size and a camera. None: no frame at all.
    std::vector<ViewportId> drawing;
    for (ViewportId id = 0; id < m_viewports.size(); ++id)
    {
        Viewport& viewport = m_viewports[id];
        viewport.drawn = false;
        viewport.offscreenResource.reset();
        if (viewport.visible && viewport.width > 0 && viewport.height > 0 && id < cameras.size() && cameras[id])
        {
            drawing.push_back(id);
        }
    }
    // Swapchains are resized before the frame begins: the RHI forbids it while a frame records (the GPU may still be
    // using the old images, and the resize waits for it). A viewport that can't be resized sits this frame out.
    std::erase_if(drawing,
                  [this](ViewportId id)
                  {
                      Viewport& viewport = m_viewports[id];
                      if (!viewport.swapchain || (viewport.swapchain->width() == viewport.width &&
                                                  viewport.swapchain->height() == viewport.height))
                      {
                          return false;
                      }
                      if (Result<void> resized = viewport.swapchain->resize(viewport.width, viewport.height); !resized)
                      {
                          MEOW2_LOG_WARN(m_deps.log, "Viewport '{}': {}", viewport.name, resized.error());
                          return true;
                      }
                      return false;
                  });
    if (drawing.empty())
    {
        return {};
    }

    Rhi::IRhiDevice& device = m_device->device();
    Result<Rhi::IRhiCommandList*> first = device.beginFrame();
    if (!first)
    {
        return Unexpected<Error>{first.error()};
    }
    const std::uint32_t slot = device.frameSlot();
    // Clamped as the game clock is: after a stall the exposure goes on from where it was.
    const auto now = std::chrono::steady_clock::now();
    const float seconds = std::min(std::chrono::duration<float>(now - std::exchange(m_lastFrame, now)).count(), 0.25F);
    // Wrapped, so floats keep their precision in a long session; the flicker's jump once an hour isn't seen.
    m_skySeconds = std::fmod(m_skySeconds + static_cast<double>(seconds), 3600.0);
    if (std::isfinite(m_environment.starTurnSpeed))
    {
        m_skyTurn = std::fmod(
            m_skyTurn + static_cast<double>(seconds) * static_cast<double>(m_environment.starTurnSpeed), 360.0);
    }
    readPick(slot);              // beginFrame() waited for this slot's last frame, so its copy has landed
    readScreenshot(slot);        // and its screenshot
    m_capture->beginFrame(slot); // and so has a capture picture drawn in it
    if (m_spritePass)
    {
        m_spritePass->beginFrame(slot); // and its sprite buffers are free
    }
    if (!m_worldUi.empty() && !m_worldUiPass)
    {
        m_worldUiPass = std::make_unique<Renderer::WorldUiPass>(
            *m_device, *m_pipelines, shaderId("01a24c62-5a11-8000-80a8-ab5e98d7d173"), m_deps.log);
    }
    if (m_worldUiPass)
    {
        m_worldUiPass->beginFrame(slot);
    }
    if (m_uiPass)
    {
        m_uiPass->beginFrame(slot); // and its UI buffers
    }
    Renderer::RenderGraph graph;
    if (!m_effectPass && (!m_effectFrame.emitters.empty() || !m_effectFrame.ribbons.empty()))
    {
        m_effectPass = std::make_unique<Renderer::EffectPass>(
            *m_device, *m_pipelines, shaderId("01a1b5e2-3c2c-8000-80a4-7b19d2e6c06d"), c_sceneFormat, m_deps.log);
    }
    if (m_effectPass)
    {
        // Once, before the views that all show the same particles; with nothing left too, which frees their places.
        m_effectPass->beginFrame(slot);
        m_effectPass->simulate(graph, slot, m_effectFrame);
    }
    if (!m_computePass && !m_computeRuns.empty())
    {
        m_computePass = std::make_unique<Renderer::ComputePass>(*m_device, m_deps.log);
    }
    if (m_computePass)
    {
        // Before the scene, which draws from its buffers; with nothing left too, which frees them.
        m_computePass->beginFrame(slot);
        m_computePass->simulate(graph, slot, m_computeRuns);
    }
    m_scene->setSwarmSource(m_computePass.get());
    m_scene->setNebulas(m_nebulaPass.get());
    bool skyAdded = false;
    // Resources whose states carry over to the next frame, read back after compile().
    std::optional<Renderer::GraphResource> pickResource;
    std::vector<std::pair<ViewportId, Renderer::GraphResource>> masks;
    for (const ViewportId id : drawing)
    {
        Viewport& viewport = m_viewports[id];
        if (viewport.swapchain)
        {
            if (!device.acquire(*viewport.swapchain))
            {
                continue; // minimised or mid-resize: nothing to draw to this frame
            }
        }
        // The debug tools are for one viewport (the editor's); any other is set back to normal before it's drawn.
        const bool debugging = m_debugViewport == id;
        if (!debugging)
        {
            Renderer::RenderDebug::restore(*m_scene);
        }
        const bool upscaling = upscales(id);
        viewport.upscaled = false;
        // An upscaler smooths edges itself. A 2D scene has no surfaces to take samples of.
        const Renderer::AntiAliasing smoothing = upscaling ? Renderer::AntiAliasing::Off : viewport.antiAliasing;
        m_scene->setSamples(m_twoD ? 1U : Renderer::antiAliasingSamples(smoothing), viewport.view);
        if (!ensureSceneTextures(viewport, upscaling))
        {
            continue;
        }
        const ViewportCamera& camera = *cameras[id];
        const float aspect = static_cast<float>(viewport.sceneWidth) / static_cast<float>(viewport.sceneHeight);
        const Math::CameraMatrices matrices = Math::cameraMatrices(camera.transform, camera.lens, aspect);
        // An upscaled frame is shifted by a fraction of a pixel, another one each time. `drawnViewProjection` has the
        // shift; what's drawn after the upscaler, and what's worked out from the camera, uses the steady matrices.
        Math::Vec2 jitter{};
        Math::Vec2 jitterShift{};
        Math::Mat4 drawnViewProjection = matrices.viewProjection;
        if (upscaling)
        {
            jitter = Renderer::jitterOffset(viewport.jitterFrame++, Renderer::jitterPhases(viewport.upscaling.quality));
            jitterShift = Renderer::jitterClip(jitter, viewport.sceneWidth, viewport.sceneHeight);
            DirectX::XMStoreFloat4x4(
                &drawnViewProjection,
                DirectX::XMMatrixMultiply(DirectX::XMLoadFloat4x4(&matrices.viewProjection),
                                          DirectX::XMMatrixTranslation(jitterShift.x, jitterShift.y, 0.0F)));
        }
        if (!skyAdded)
        {
            // The sky's lookup tables depend only on the camera's altitude, so one update serves every view; each
            // view's own matrix turns them into its sky.
            m_sky->setStars(m_stars);
            m_sky->setView(slot,
                           Renderer::skySettings(m_environment,
                                                 0.05F + std::max(camera.transform.position.y, 0.0F) * 0.001F,
                                                 static_cast<float>(m_skyTurn), static_cast<float>(m_skySeconds)),
                           drawnViewProjection);
            m_sky->addPasses(graph, slot);
            skyAdded = true;
        }
        viewport.exposure = m_exposure;
        if (m_autoExposure)
        {
            if (!viewport.autoExposure)
            {
                viewport.autoExposure = std::make_unique<Renderer::AutoExposure>(
                    *m_device, *m_pipelines, shaderId("01a1b5e2-3c21-8000-80a4-7b19d2e6c062"), m_deps.log);
            }
            viewport.autoExposure->beginFrame(slot, *m_autoExposure, seconds);
            viewport.exposure *= viewport.autoExposure->exposure();
        }
        Shader::FrameConstants frame{};
        frame.view = matrices.view;
        frame.projection = matrices.projection;
        frame.viewProjection = matrices.viewProjection;
        frame.cameraPosition = {camera.transform.position.x, camera.transform.position.y, camera.transform.position.z,
                                0.0F};
        frame.viewport = {static_cast<float>(viewport.sceneWidth), static_cast<float>(viewport.sceneHeight),
                          1.0F / static_cast<float>(viewport.sceneWidth),
                          1.0F / static_cast<float>(viewport.sceneHeight)};
        if (upscaling)
        {
            frame.jitter = {jitterShift.x, jitterShift.y, Renderer::upscalingMipBias(viewport.upscaling), 0.0F};
        }
        const bool picking = m_pickRequest && m_pickRequest->viewport == id && !m_pickInFlight[slot];
        const bool outlining = viewport.outline && (m_hasSelection || !m_selectedSprites.empty());
        const bool overlays = (picking || outlining) && ensureMask(viewport);
        if (picking && overlays)
        {
            // The cursor in scene pixels: the scene may be drawn at a render scale.
            const auto toScene = [](std::uint32_t pixel, std::uint32_t size, std::uint32_t scene)
            {
                return std::min(scene - 1, static_cast<std::uint32_t>(std::uint64_t{pixel} * scene / size));
            };
            const std::uint32_t x = toScene(m_pickRequest->x, viewport.width, viewport.sceneWidth);
            const std::uint32_t y = toScene(m_pickRequest->y, viewport.height, viewport.sceneHeight);
            frame.pickBuffer = device.bindlessStorageIndex(m_pickBuffer);
            frame.pickPixel = (x & 0xFFFFU) | (y << 16U);
        }
        // The debug viewport gets the tools' pipelines, frozen frustum and clear colour.
        Math::Frustum frustum = Math::frustumFromCamera(matrices);
        Math::Color clear = c_clear;
        if (debugging)
        {
            m_debug->apply(*m_scene, frame);
            frustum = m_debug->cullingFrustum(frustum, frame);
            clear = m_debug->clearColor(c_clear);
        }
        if (m_twoD)
        {
            // A 2D scene: its background colour instead of the sky, as chosen. The exposure multiplies light, in the
            // shaders that compute it, so a plain colour has none to undo (debug views keep their own background).
            m_scene->setSkyPass(false);
            if (!debugging || !m_debug->active())
            {
                clear = Math::Color{m_background.r, m_background.g, m_background.b, 1.0F};
            }
        }
        // A 2D scene has nothing solid to hide behind.
        const Renderer::OcclusionCulling occlusion =
            debugging ? m_debug->occlusionCulling() : Renderer::OcclusionCulling::On;
        m_scene->setOcclusionCulling(m_twoD ? Renderer::OcclusionCulling::Off : occlusion, viewport.view);
        m_scene->setLevelError(debugging ? m_debug->levelError() : Renderer::c_levelErrorPixels, viewport.view);
        m_scene->setExposure(viewport.exposure);
        m_scene->setView(slot, frame, frustum, viewport.view);
        if (const std::uint32_t dropped = m_scene->lightsDropped(viewport.view); dropped > 0 && !m_warnedLights)
        {
            m_warnedLights = true; // once: it would be every frame
            MEOW2_LOG_WARN(m_deps.log, "{} lights in view are left out: at most {} are drawn, the nearest first",
                           dropped, MEOW2_MAX_LIGHTS);
        }
        if (const std::uint32_t dropped = m_scene->lightShadowStats(viewport.view).dropped;
            dropped > 0 && !m_warnedShadows)
        {
            m_warnedShadows = true; // once, likewise
            MEOW2_LOG_WARN(m_deps.log,
                           "{} lights in view cast no shadow: the shadow atlas is full. The largest on "
                           "screen keep theirs",
                           dropped);
        }
        const Renderer::GraphResource hdr =
            m_scene->addPasses(graph, slot, nullptr, viewport.color, viewport.depth, clear, viewport.view);
        if (m_scene->samplesError().empty())
        {
            m_warnedSamples = false;
        }
        else if (!std::exchange(m_warnedSamples, true))
        {
            MEOW2_LOG_WARN(m_deps.log, "No MSAA, the scene is drawn without: {}", m_scene->samplesError());
        }
        if (viewport.autoExposure && m_autoExposure && !(debugging && m_debug->active()))
        {
            // The scene alone: the grid, sprites and gizmos aren't lit by it. A debug view's colours aren't
            // brightness, so the exposure holds while one is shown.
            viewport.autoExposure->addPasses(graph, slot, hdr, viewport.color, viewport.sceneWidth,
                                             viewport.sceneHeight, viewport.exposure);
        }
        // The sprites: after the ground grid (they don't write depth, so a grid drawn after them would show through),
        // before the debug overlays.
        // The sprites this camera sees, back to front (m_sortedSprites), and the pass made on first use: the same
        // order for drawing and for picking, so the pick knows which sprite is on top. Culled with the meshes' frustum
        // (frozen with it in the debug tools) before sorting, so a big level costs what's on screen, not all of it;
        // done once per view however many passes use it.
        bool spritesSorted = false;
        const auto sortSpritesIn = [&](const Math::Frustum& seen, std::vector<Renderer::SpriteQuad>& out)
        {
            Math::Vec3 forward;
            DirectX::XMStoreFloat3(&forward,
                                   DirectX::XMVector3Rotate(DirectX::XMVectorSet(0.0F, 0.0F, 1.0F, 0.0F),
                                                            DirectX::XMLoadFloat4(&camera.transform.rotation)));
            Renderer::cullSprites(m_sprites, seen, out,
                                  viewport.parallax ? std::optional{camera.transform.position} : std::nullopt);
            Renderer::sortSprites(out, camera.transform.position, forward);
        };
        const auto sortSpritesForView = [&]
        {
            if (!m_spritePass)
            {
                m_spritePass = std::make_unique<Renderer::SpritePass>(
                    *m_device, *m_pipelines, shaderId("01a1b5e2-3c20-8000-80a4-7b19d2e6c061"), c_sceneFormat,
                    Rhi::RhiFormat::D32Float, m_deps.log, c_maskFormat);
                m_spritePass->beginFrame(slot);
            }
            if (spritesSorted)
            {
                return;
            }
            spritesSorted = true;
            sortSpritesIn(frustum, m_sortedSprites);
        };
        // A 2D scene's bounced light, worked out from the sprites around the view as well as those in it.
        std::optional<Renderer::BouncedLight2D> bounced;
        const auto addBounce = [&]
        {
            const std::optional<Renderer::Bounce2DArea> area =
                m_twoD && m_spriteLighting.bounce > 0.0F
                    ? Renderer::bounce2DArea(matrices.viewProjection, viewport.sceneWidth, viewport.sceneHeight)
                    : std::nullopt;
            if (!area || m_sortedSprites.empty())
            {
                return;
            }
            if (!viewport.bounce)
            {
                viewport.bounce = std::make_unique<Renderer::Bounce2D>(
                    *m_device, *m_pipelines, shaderId("01a1b5e2-3c25-8000-80a4-7b19d2e6c066"), m_deps.log);
            }
            const Math::Mat4 map = Renderer::bounce2DViewProjection(*area);
            sortSpritesIn(Math::frustumFromMatrix(DirectX::XMLoadFloat4x4(&map)), m_bounceSprites);
            bounced = viewport.bounce->addPasses(graph, *m_spritePass, slot, *area, m_bounceSprites, m_spriteLighting);
        };
        const bool anySprites = Renderer::spriteQuadCount(m_sprites) > 0;
        const auto spriteInputs = [&]
        {
            return Renderer::SpritePassInputs{.frameSlot = slot,
                                              .viewProjection = drawnViewProjection,
                                              .sprites = m_sortedSprites,
                                              .color = hdr,
                                              .colorTexture = viewport.color,
                                              .depth = m_scene->depthResource(viewport.view),
                                              .depthTexture = viewport.depth,
                                              .lighting = m_twoD ? &m_spriteLighting : nullptr,
                                              .bounced = bounced};
        };
        const auto drawSprites = [&]
        {
            if (!anySprites)
            {
                return;
            }
            // Tested against the scene's depth, so 3D in front hides them. The exposure doesn't touch them: they
            // show at their texture's colour, or in a 2D scene as its lights light that.
            sortSpritesForView();
            if (!debugging || m_debug->drawsSprites())
            {
                addBounce();
            }
            if (debugging)
            {
                m_debug->addSprites(*m_spritePass, graph, spriteInputs());
                return;
            }
            m_spritePass->addPass(graph, spriteInputs(), 1.0F);
        };
        // Particles, trails and beams over the sprites. Not in a debug view, which shows surfaces only.
        const auto drawEffects = [&]
        {
            if (!m_effectPass || (debugging && m_debug->active()))
            {
                return;
            }
            m_effectPass->addPass(graph, {.frameSlot = slot,
                                          .view = matrices.view,
                                          .projection = matrices.projection,
                                          .viewProjection = drawnViewProjection,
                                          .width = viewport.sceneWidth,
                                          .height = viewport.sceneHeight,
                                          .color = hdr,
                                          .colorTexture = viewport.color,
                                          .depth = m_scene->depthResource(viewport.view),
                                          .depthTexture = viewport.depth,
                                          .nebulas = m_scene->nebulaDepthsIndex(viewport.view),
                                          .nebulaDepths = m_scene->nebulaDepths(viewport.view)});
        };
        // The picture everything after the scene works on: the scene's own, or the upscaler's at full size.
        Renderer::GraphResource picture = hdr;
        Rhi::TextureHandle pictureTexture = viewport.color;
        std::uint32_t pictureWidth = viewport.sceneWidth;
        std::uint32_t pictureHeight = viewport.sceneHeight;
        const auto upscale = [&]
        {
            if (!upscaling || !m_scene->drewDeferred(viewport.view))
            {
                return;
            }
            if (!viewport.upscaler)
            {
                viewport.upscaler = std::make_unique<Renderer::Upscaler>(
                    *m_device, *m_pipelines, shaderId("01a1b5e2-3c28-8000-80a4-7b19d2e6c069"), m_deps.log,
                    viewport.name);
            }
            Renderer::UpscalingSettings settings = viewport.upscaling;
            if (camera.lens.type == Math::ProjectionType::Orthographic &&
                settings.method == Renderer::UpscalingMethod::Fsr)
            {
                settings.method = Renderer::UpscalingMethod::Taa; // FSR reads depth as a perspective camera's
            }
            const std::optional<Renderer::UpscaledPicture> rebuilt =
                viewport.upscaler->addPasses(graph, slot, settings,
                                             {.color = hdr,
                                              .colorTexture = viewport.color,
                                              .depth = m_scene->depthResource(viewport.view),
                                              .depthTexture = viewport.depth,
                                              .motion = m_scene->motionResource(viewport.view),
                                              .motionTexture = m_scene->gBuffer(viewport.view)[4],
                                              .renderWidth = viewport.sceneWidth,
                                              .renderHeight = viewport.sceneHeight,
                                              .outputWidth = viewport.width,
                                              .outputHeight = viewport.height,
                                              .jitter = jitter,
                                              .reprojection = m_scene->clipToPrevious(viewport.view),
                                              .seconds = seconds,
                                              .nearPlane = camera.lens.nearZ,
                                              .verticalFov = camera.lens.verticalFov});
            if (rebuilt)
            {
                viewport.upscaled = true;
                picture = rebuilt->resource;
                pictureTexture = rebuilt->texture;
                pictureWidth = viewport.width;
                pictureHeight = viewport.height;
            }
        };
        // Where the upscaler would be: everything after it works on smooth edges, and the UI's text stays sharp.
        const auto smoothEdges = [&]
        {
            if (smoothing != Renderer::AntiAliasing::Fxaa || (debugging && m_debug->active()))
            {
                return;
            }
            if (!viewport.fxaa)
            {
                viewport.fxaa = std::make_unique<Renderer::Fxaa>(
                    *m_device, *m_pipelines, shaderId("01a1b5e2-3c2f-8000-80a4-7b19d2e6c070"), m_deps.log);
            }
            if (const auto smooth = viewport.fxaa->addPass(graph, picture, pictureTexture, pictureWidth, pictureHeight))
            {
                picture = smooth->resource;
                pictureTexture = smooth->texture;
            }
        };
        // The scene's look: depth of field and motion blur before the glow, so blurred lights glow too, and the grading
        // after it. Not with a debug view, whose colours mean something.
        Renderer::CameraEffectsSettings look = m_effects;
        if (!viewport.cameraEffects)
        {
            look = {.grading = m_effects.grading};
        }
        if (debugging && m_debug->active())
        {
            look = {};
        }
        if ((look.grading || look.lens || look.focus || look.motionBlur) && !viewport.effects)
        {
            viewport.effects = std::make_unique<Renderer::CameraEffects>(
                *m_device, *m_pipelines, shaderId("01a1b5e2-3c2b-8000-80a4-7b19d2e6c06c"), m_deps.log);
        }
        const auto applyEffects = [&](const auto& effects)
        {
            const Renderer::CameraPicture result = effects(Renderer::CameraPicture{
                .resource = picture, .texture = pictureTexture, .width = pictureWidth, .height = pictureHeight});
            picture = result.resource;
            pictureTexture = result.texture;
        };
        const auto addCameraEffects = [&]
        {
            if (!look.focus && !look.motionBlur)
            {
                return;
            }
            Renderer::CameraEffectsView shown{.depth = m_scene->depthResource(viewport.view),
                                              .depthTexture = viewport.depth,
                                              .reprojection = m_scene->clipToPrevious(viewport.view),
                                              .nearPlane = camera.lens.nearZ,
                                              .seconds = seconds,
                                              .perspective = camera.lens.type != Math::ProjectionType::Orthographic};
            if (m_scene->drewDeferred(viewport.view))
            {
                shown.motion = m_scene->motionResource(viewport.view);
                shown.motionTexture = m_scene->gBuffer(viewport.view)[4];
            }
            applyEffects([&](const Renderer::CameraPicture& before)
                         { return viewport.effects->addCamera(graph, slot, before, look, shown); });
        };
        // Canvases in the world: at the picture's full size, so their text is sharp, and after the camera's blurs,
        // which have no depth of theirs to go by; before the glow, so bright ones glow.
        const auto drawWorldUi = [&]
        {
            if (!m_worldUiPass || m_worldUi.empty() || (debugging && m_debug->active()))
            {
                return;
            }
            m_worldUiPass->addPass(graph,
                                   {.frameSlot = slot,
                                    .camera = camera.transform,
                                    .projection = matrices.projection,
                                    .width = pictureWidth,
                                    .height = pictureHeight,
                                    .color = picture,
                                    .colorTexture = pictureTexture,
                                    .depth = m_scene->depthResource(viewport.view),
                                    .depthTexture = viewport.depth},
                                   m_worldUi);
        };
        // The glow of the scene and its sprites alone: what's drawn over them later (the grid, gizmos, outlines)
        // doesn't glow. Not with a debug view, whose colours aren't brightness.
        std::optional<Renderer::BloomInput> bloom;
        const auto addBloom = [&]
        {
            if (!m_bloom || (debugging && m_debug->active()))
            {
                return;
            }
            if (!viewport.bloom)
            {
                viewport.bloom = std::make_unique<Renderer::Bloom>(
                    *m_device, *m_pipelines, shaderId("01a1b5e2-3c24-8000-80a4-7b19d2e6c065"), m_deps.log);
            }
            bloom = viewport.bloom->addPasses(graph, picture, pictureTexture, pictureWidth, pictureHeight, *m_bloom);
        };
        // Right after the glow: what's drawn over the scene later (debug overlays, outlines, gizmos, the UI) keeps its
        // own colours.
        const auto addLook = [&]
        {
            if (look.grading || look.lens)
            {
                applyEffects([&](const Renderer::CameraPicture& before)
                             { return viewport.effects->addLook(graph, slot, before, look, bloom); });
            }
        };
        if (!debugging)
        {
            drawSprites();
            drawEffects();
            upscale();
            smoothEdges();
            addCameraEffects();
            drawWorldUi();
            addBloom();
            addLook();
        }
        std::optional<Renderer::GraphResource> position; // the Position view's texture, shown instead of the scene
        if (debugging)
        {
            // Not under the overdraw's heat map, which would count its lines as layers.
            if (m_gridOn && m_debug->state().view != static_cast<int>(MEOW2_DEBUG_VIEW_OVERDRAW))
            {
                // A 2D scene's grid is the XY plane it plays in (the ground would be edge-on from the front), with
                // cells following an orthographic view's height, which is what sets how much of it shows.
                const Renderer::GridPlane plane = m_twoD ? Renderer::GridPlane::Front : Renderer::GridPlane::Ground;
                const float scale =
                    camera.lens.type == Math::ProjectionType::Orthographic ? camera.lens.orthographicHeight : 0.0F;
                if (!m_grid)
                {
                    m_grid = std::make_unique<Renderer::InfiniteGrid>(*m_device, *m_pipelines,
                                                                      shaderId("01a1b5e2-3c1b-8000-80a4-7b19d2e6c05c"),
                                                                      c_sceneFormat, m_deps.log);
                }
                m_grid->addPasses(graph, slot, frame, hdr, viewport.color, m_scene->depthResource(viewport.view),
                                  viewport.depth, viewport.sceneWidth, viewport.sceneHeight, plane, scale);
            }
            drawSprites();
            drawEffects();
            smoothEdges();
            addCameraEffects();
            drawWorldUi();
            addBloom();
            addLook();
            m_debug->addOverlays(graph, *m_scene, picture, pictureTexture, viewport.depth, slot, viewport.view);
            if (anySprites)
            {
                Renderer::SpritePassInputs over = spriteInputs();
                over.color = picture;
                over.colorTexture = pictureTexture;
                m_debug->addSpriteOverlays(*m_spritePass, graph, over);
            }
            if (m_debug->state().view == static_cast<int>(MEOW2_DEBUG_VIEW_POSITION))
            {
                if (!m_positionView)
                {
                    m_positionView = std::make_unique<Renderer::DepthPositionView>(
                        *m_device, *m_pipelines, shaderId("01a1b5e2-3c1d-8000-80a4-7b19d2e6c05e"), m_deps.log);
                }
                position = m_positionView->addPass(graph, slot, frame, m_scene->depthResource(viewport.view),
                                                   viewport.depth, viewport.sceneWidth, viewport.sceneHeight);
            }
        }
        if (overlays)
        {
            const Renderer::GraphResource mask =
                graph.import(viewport.mask, viewport.maskState, viewport.name + " selection mask");
            masks.emplace_back(id, mask);
            if (picking)
            {
                pickResource = graph.import(m_pickBuffer, m_pickBufferState, "Pick");
                const Renderer::GraphResource readback =
                    graph.import(m_pickReadback[slot], Rhi::ResourceState::Undefined, "Pick readback");
                const Rhi::BufferHandle pickBuffer = m_pickBuffer;
                const Rhi::BufferHandle readbackBuffer = m_pickReadback[slot];
                graph.addPass({.name = "Pick clear",
                               .accesses = {{*pickResource, Rhi::ResourceState::CopyTarget}},
                               .record = [pickBuffer](Rhi::IRhiCommandList& list) { list.fillBuffer(pickBuffer, 0); },
                               .small = true,
                               .debug = true});
                // The mask is only the pass's target here (psPick writes no colour); the mask passes clear it after.
                const std::array<Renderer::GraphAccess, 1> writes{
                    Renderer::GraphAccess{*pickResource, Rhi::ResourceState::ShaderWrite}};
                m_scene->addOverlayPass(graph, "Pick", m_pickPipelines, mask, viewport.mask, viewport.depth, slot, true,
                                        viewport.view, writes);
                // The sprites into the same records, in the order they're drawn (Sprites.hlsl psPick).
                if (anySprites)
                {
                    sortSpritesForView();
                    m_spritePass->addPickPass(graph, slot, matrices.viewProjection, m_sortedSprites, mask,
                                              viewport.mask, frame.pickBuffer, frame.pickPixel, writes);
                }
                graph.addPass({.name = "Pick copy",
                               .accesses = {{*pickResource, Rhi::ResourceState::CopySource},
                                            {readback, Rhi::ResourceState::CopyTarget}},
                               .record = [pickBuffer, readbackBuffer](Rhi::IRhiCommandList& list)
                               { list.copyBuffer(pickBuffer, readbackBuffer, c_pickBytes); },
                               .small = true,
                               .debug = true});
                m_pickInFlight[slot] = m_pickRequest;
                m_pickRequest.reset();
            }
            if (outlining)
            {
                const Rhi::TextureHandle maskTexture = viewport.mask;
                graph.addPass({.name = "Selection mask clear",
                               .accesses = {{mask, Rhi::ResourceState::ColorTarget}},
                               .record =
                                   [maskTexture](Rhi::IRhiCommandList& list)
                               {
                                   list.beginRendering(Rhi::RenderTargets{
                                       .color = maskTexture,
                                       .clearColor = Math::Color{.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 0.0F}});
                                   list.endRendering();
                               },
                               .small = true,
                               .debug = true});
                m_scene->addOverlayPass(graph, "Selection mask", m_maskPipelines, mask, viewport.mask, viewport.depth,
                                        slot, true, viewport.view);
                // The selected sprites and Tilemaps into the same mask, so one outline goes round both kinds.
                if (!m_selectedSprites.empty() && anySprites)
                {
                    // From the quads this camera sees: a selected tile off screen has nothing to outline.
                    sortSpritesForView(); // makes the pass if no sprite was drawn yet (a debug view)
                    std::vector<Renderer::SpriteQuad> selected;
                    for (const Renderer::SpriteQuad& quad : m_sortedSprites)
                    {
                        if (std::ranges::binary_search(m_selectedSprites, quad.entity))
                        {
                            selected.push_back(quad);
                        }
                    }
                    if (!selected.empty())
                    {
                        m_spritePass->addMaskPass(graph, slot, matrices.viewProjection, selected, mask, viewport.mask);
                    }
                }
                Shader::PushConstants push{};
                push.instance = device.bindlessIndex(viewport.mask);
                const Rhi::PipelineHandle pipeline = m_pipelines->get(m_outlinePipeline);
                const Rhi::TextureHandle colorTexture = pictureTexture;
                graph.addPass(
                    {.name = "Selection outline",
                     .accesses = {{mask, Rhi::ResourceState::ShaderRead}, {picture, Rhi::ResourceState::ColorTarget}},
                     .record =
                         [pipeline, push, colorTexture](Rhi::IRhiCommandList& list)
                     {
                         list.beginRendering(Rhi::RenderTargets{.color = colorTexture});
                         list.setPipeline(pipeline);
                         list.setPushConstants(push);
                         list.draw(3);
                         list.endRendering();
                     },
                     .small = true,
                     .debug = true});
            }
        }
        // While culling is frozen, the frozen camera's view volume (yellow), so what was culled can be seen from
        // outside.
        std::vector<Renderer::DebugLine> frozenLines;
        if (debugging)
        {
            if (const std::optional<Shader::FrameConstants> frozen = m_debug->frozenCamera())
            {
                constexpr float c_frozenFrustumLength = 200.0F; // metres: the far plane is infinite
                constexpr Math::Color c_frustumColor{.r = 1.0F, .g = 0.85F, .b = 0.1F, .a = 1.0F};
                const std::array<Renderer::DebugLine, 12> edges =
                    Renderer::frustumLines(*frozen, c_frozenFrustumLength, c_frustumColor);
                frozenLines.assign(edges.begin(), edges.end());
            }
        }
        if (!viewport.overlay.lines.empty() || !viewport.overlay.triangles.empty() ||
            !viewport.overlay.screenLines.empty() || !viewport.overlay.screenTriangles.empty() || !frozenLines.empty())
        {
            const auto make = [this]
            {
                return std::make_unique<Renderer::DebugLines>(*m_device, *m_pipelines,
                                                              shaderId("01a1b5e2-3c1a-8000-80a4-7b19d2e6c05b"),
                                                              c_sceneFormat, m_deps.log);
            };
            if (!viewport.debugLines)
            {
                viewport.debugLines = make();
                viewport.screenLines = make();
            }
            // Their own colours, whatever the scene's exposure: only lit surfaces are multiplied by it.
            const auto fill = [](Renderer::DebugLines& target, const std::vector<Renderer::DebugLine>& lines,
                                 const std::vector<Renderer::DebugTriangle>& triangles)
            {
                target.clear();
                for (const Renderer::DebugLine& line : lines)
                {
                    target.add(line);
                }
                for (const Renderer::DebugTriangle& triangle : triangles)
                {
                    target.add(triangle);
                }
            };
            fill(*viewport.debugLines, viewport.overlay.lines, viewport.overlay.triangles);
            for (const Renderer::DebugLine& line : frozenLines)
            {
                viewport.debugLines->add(line);
            }
            viewport.debugLines->addPass(graph, slot, matrices.viewProjection, picture, pictureTexture);
            // Screen-space shapes (the view-axis gizmo) in the viewport's pixels: x right, y down, to clip space.
            fill(*viewport.screenLines, viewport.overlay.screenLines, viewport.overlay.screenTriangles);
            Math::Mat4 pixels;
            DirectX::XMStoreFloat4x4(&pixels,
                                     DirectX::XMMatrixSet(2.0F / static_cast<float>(viewport.width), 0.0F, 0.0F, 0.0F,
                                                          0.0F, -2.0F / static_cast<float>(viewport.height), 0.0F, 0.0F,
                                                          0.0F, 0.0F, 1.0F, 0.0F, -1.0F, 1.0F, 0.0F, 1.0F));
            viewport.screenLines->addPass(graph, slot, pixels, picture, pictureTexture);
        }
        // A debug view is shown as it is, without the tone curve (the Position view from its own texture).
        const Renderer::GraphResource shown = position.value_or(hdr);
        const Rhi::TextureHandle shownTexture = position ? m_positionView->texture() : viewport.color;
        if (viewport.swapchain)
        {
            const bool presented =
                debugging && m_debug->addPresent(graph, shown, shownTexture, *viewport.swapchain, device);
            Renderer::ToneMapPass* toneMap = presented ? nullptr : toneMapFor(viewport.swapchain->format());
            if (toneMap != nullptr)
            {
                toneMap->addPass(graph, picture, pictureTexture, *viewport.swapchain, device, bloom);
            }
            if (!viewport.ui.empty())
            {
                uiPass(slot).addPass(graph, slot, viewport.ui, *viewport.swapchain);
            }
        }
        else
        {
            const Renderer::GraphResource target =
                graph.import(viewport.offscreen->texture(), Rhi::ResourceState::Undefined, viewport.name);
            viewport.offscreenResource = target;
            const bool presented = debugging && m_debug->addPresent(graph, shown, shownTexture, target,
                                                                    viewport.offscreen->texture(), device);
            Renderer::ToneMapPass* toneMap = presented ? nullptr : toneMapFor(Renderer::OffscreenTarget::format());
            if (toneMap != nullptr)
            {
                toneMap->addPass(graph, picture, pictureTexture, target, viewport.offscreen->texture(), device, bloom);
            }
            if (!viewport.ui.empty())
            {
                uiPass(slot).addPass(graph, slot, viewport.ui, target, viewport.offscreen->texture());
            }
        }
        viewport.drawn = true;
    }

    if (m_copiedAhead != nullptr)
    {
        m_copiedAhead->addTextureCopies(graph, m_copyBudget);
    }
    m_capture->afterPasses(graph, slot); // after every viewport's passes: a capture sees the whole frame
    graph.compile();
    if (pickResource)
    {
        m_pickBufferState = graph.finalState(*pickResource);
    }
    for (const auto& [id, mask] : masks)
    {
        m_viewports[id].maskState = graph.finalState(mask);
    }
    Result<std::vector<Rhi::IRhiCommandList*>> lists = graph.execute(device, m_deps.jobs);
    m_scene->endFrame(graph);
    if (m_copiedAhead != nullptr)
    {
        m_copiedAhead->endTextureCopies();
    }
    if (m_computePass)
    {
        m_computePass->endFrame(graph);
    }
    m_capture->endFrame(graph);
    for (Viewport& viewport : m_viewports)
    {
        if (viewport.upscaler)
        {
            viewport.upscaler->endFrame(graph); // without passes in this frame, it starts over next time
        }
        if (viewport.effects)
        {
            viewport.effects->endFrame(graph);
        }
    }
    if (m_positionView)
    {
        m_positionView->endFrame(graph);
    }
    m_sky->endFrame();
    if (!lists)
    {
        return Unexpected<Error>{lists.error()};
    }
    if (m_desc.readBackOffscreen)
    {
        Result<Rhi::IRhiCommandList*> tail = device.commandList(0);
        if (!tail)
        {
            return Unexpected<Error>{tail.error()};
        }
        for (Viewport& viewport : m_viewports)
        {
            if (viewport.drawn && viewport.offscreen)
            {
                // From where the graph left it: usually a colour target, but a frame capture reads it after the tone
                // map (its copy pass), which leaves it shader-read.
                const Rhi::ResourceState after = viewport.offscreenResource
                                                     ? graph.finalState(*viewport.offscreenResource)
                                                     : Rhi::ResourceState::ColorTarget;
                (*tail)->barrier(viewport.offscreen->texture(), after, Rhi::ResourceState::CopySource);
                viewport.offscreen->copyToCpu(**tail);
            }
        }
        lists->push_back(*tail);
    }
    if (Result<void> shot = recordScreenshot(graph, slot, *lists); !shot)
    {
        MEOW2_LOG_ERROR(m_deps.log, "Screenshot not taken: {}", shot.error());
    }
    return device.endFrame(*lists);
}
} // namespace Meow2::Game
