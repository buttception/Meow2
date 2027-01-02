#pragma once

/// @file
/// @brief GameRenderer: the GPU device, the shared GPU scene, and one view per viewport (the editor's and game
///        viewports, the Player's window).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Core/Events/EventBus.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Game/ViewportCamera.h>
#include <Meow2/Graphics/Renderer/AntiAliasing.h>
#include <Meow2/Graphics/Renderer/AutoExposure.h>
#include <Meow2/Graphics/Renderer/Bloom.h>
#include <Meow2/Graphics/Renderer/Bounce2D.h>
#include <Meow2/Graphics/Renderer/CameraEffects.h>
#include <Meow2/Graphics/Renderer/ComputePass.h>
#include <Meow2/Graphics/Renderer/DebugLines.h>
#include <Meow2/Graphics/Renderer/DepthPositionView.h>
#include <Meow2/Graphics/Renderer/EffectPass.h>
#include <Meow2/Graphics/Renderer/FrameCapture.h>
#include <Meow2/Graphics/Renderer/FrameResources.h>
#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Graphics/Renderer/InfiniteGrid.h>
#include <Meow2/Graphics/Renderer/NebulaPass.h>
#include <Meow2/Graphics/Renderer/PerformanceOverlay.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDebug.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/SkyAtmosphere.h>
#include <Meow2/Graphics/Renderer/SpritePass.h>
#include <Meow2/Graphics/Renderer/ToneMapPass.h>
#include <Meow2/Graphics/Renderer/UiPass.h>
#include <Meow2/Graphics/Renderer/Upscaling.h>
#include <Meow2/Graphics/Renderer/WorldUiPass.h>
#include <Meow2/Math/Camera.h>
#include <Meow2/Math/Transform.h>
#include <Meow2/Platform/Window/Window.h>
#include <Meow2/Scene/Environment.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Meow2::Game
{
/// @brief Identifies a viewport of a GameRenderer, in the order they were added (0, 1, ...).
using ViewportId = std::uint32_t;

/// @brief The GPU and its scene, for the Stats dock. Plain data.
struct RenderStats
{
    std::string backend;                       ///< "Vulkan" or "D3D12".
    std::string gpu;                           ///< The adapter's name.
    Rhi::GpuMemoryStats gpuMemory{};           ///< GPU memory: used, budget, and live resources per MemTag.
    std::uint64_t validationErrors = 0;        ///< From the API's validation layer.
    std::uint32_t instances = 0;               ///< Instances in the GPU scene (before culling).
    std::uint32_t meshes = 0;                  ///< GPU meshes.
    std::uint32_t materials = 0;               ///< Materials.
    std::uint32_t textures = 0;                ///< Textures.
    std::uint32_t lights = 0;                  ///< Point and spot lights that are on (before culling).
    Renderer::LightShadowStats lightShadows{}; ///< The point and spot lights' shadows, of every viewport together.
    Renderer::OcclusionStats occlusion{};      ///< What occlusion culling skipped, of every viewport together.
    bool meshlets = false; ///< Drawn through the meshlet path (mesh shaders), else the indirect one.
};

/// @brief What a GameRenderer uses. Plain data (references); everything must outlive it.
struct GameRendererDeps
{
    Assets::AssetManager& assets; ///< Loads the cooked shaders (mount `cooked`).
    Events::EventBus& events;     ///< Shader reloads rebuild the pipelines.
    Jobs::JobSystem& jobs;        ///< Records the render graph's passes.
    Log::Logger& log;             ///< The RHI's messages and the renderer's.
};

/// @brief How a GameRenderer starts. Plain data.
struct GameRendererDesc
{
    Rhi::RhiBackend backend = Rhi::RhiBackend::Vulkan; ///< The graphics API (`rhi.backend`).
    bool validation = false;                           ///< The API's validation layer (`rhi.validation`).
    bool presentation = true;                          ///< False for tests: offscreen viewports only, no swapchains.
    std::uint32_t instanceCapacity = 65536;            ///< The GPU scene's most instances.
    bool readBackOffscreen = false;                    ///< Copy offscreen viewports to the CPU each frame (tests).
    std::string appName = "Meow2";                     ///< The app's name, as graphics debuggers and drivers see it.
};

/// @brief One surface under the cursor at a pick. Plain data.
struct PickHit
{
    std::uint32_t instance = 0; ///< The GpuScene instance slot; for a sprite, its entity (entt::entity's value).
    float depth = 0.0F;         ///< Its nearest depth at `distance` (reversed Z: larger is nearer).
    std::uint32_t distance = 0; ///< Squared distance in pixels from the picked pixel to its closest one (0: covers it).
    std::uint32_t sprite = 0;   ///< 0 for a mesh; for a sprite, its place in the draw order + 1 (later is on top).
};

/// @brief Whether hit `a` comes before `b`: the one closer to the cursor first; at the same distance, sprites by draw
///        order (the one drawn later is on top), meshes by depth (the nearer first), ties broken by `instance`.
/// @param a A hit.
/// @param b Another of the same kind (both meshes or both sprites).
/// @return True if `a` is picked first.
[[nodiscard]] bool pickedBefore(const PickHit& a, const PickHit& b);

/// @brief A pick's records (one per pixel near the cursor) as its hits: each mesh instance and each sprite entity
///        once, at its best record (pickedBefore()); then meshes and sprites, each sorted by pickedBefore(),
///        interleaved by distance from the cursor and then depth, so a mesh in front of a sprite comes first and
///        sprites on one plane keep their draw order.
/// @param records What the pick pass appended, in any order.
/// @return The hits, the one to select first first.
[[nodiscard]] std::vector<PickHit> orderPickHits(std::span<const PickHit> records);

/// @brief What a pick found. Plain data.
struct PickResult
{
    ViewportId viewport = 0;     ///< Where it was asked for.
    std::uint32_t x = 0;         ///< The pixel asked for, in the viewport's pixels.
    std::uint32_t y = 0;         ///< The pixel asked for.
    std::vector<PickHit> hits{}; ///< Each instance under the cursor once, closest to the cursor, then nearest, first;
                                 ///< empty: nothing there.
};

/// @brief A viewport's picture as its window shows it (requestScreenshot()). Plain data.
struct ViewportImage
{
    ViewportId viewport = 0;       ///< Which viewport.
    std::uint32_t width = 0;       ///< In pixels.
    std::uint32_t height = 0;      ///< In pixels.
    std::vector<std::byte> rgba{}; ///< RGBA8 (sRGB), top row first, tightly packed; alpha 255.
};

/// @brief Shapes drawn over a viewport: the gizmos. Plain data.
struct ViewportOverlay
{
    std::vector<Renderer::DebugLine> lines{};               ///< In world space.
    std::vector<Renderer::DebugTriangle> triangles{};       ///< In world space (the transform gizmo).
    std::vector<Renderer::DebugLine> screenLines{};         ///< In viewport pixels: x right, y down.
    std::vector<Renderer::DebugTriangle> screenTriangles{}; ///< In viewport pixels (the view-axis gizmo).
};

/// @brief The renderer of the editor and the Player: one device, one GpuScene shared by every viewport, and a view per
/// viewport.
///
/// Each viewport has a target (a swapchain on a Qt widget's native window, or an offscreen texture in tests), a
/// GpuScene view (its own culling, G-buffer and shadow maps, `GpuScene::addView()`), and an HDR colour and depth
/// texture at its **render scale**: the scene can be drawn smaller than the viewport, and the tone-map pass scales it
/// up, which lowers the GPU's load (the game viewport's 100/75/50/25 % drop-down). A viewport that's hidden, empty
/// or has no camera this frame isn't drawn at all: no culling, no passes, no swapchain image taken.
///
/// renderFrame() runs one frame for every visible viewport: the sky's passes once, then each viewport's scene
/// passes and tone map, in one render graph.
///
/// **Picking:** requestPick() adds, to the viewport's next frame, a pass that draws its culled instances with
/// GpuDriven.hlsl's psPick, which appends `{instance, depth}` for every fragment within MEOW2_PICK_RADIUS pixels of the
/// cursor into a buffer; the buffer is copied to a readback buffer of that frame slot and read when the slot comes
/// round again (the GPU is done with it then), so takePickResult() has it a frame or two later.
/// **Outline:** in a viewport with setOutline(), instances marked InstanceDesc::selected are drawn into a mask
/// (psSelectionMask, no depth test), and SelectionOutline.hlsl draws an orange edge around the mask over the HDR
/// colour, before the tone map.
/// @par Thread safety
/// Not thread-safe; the GUI thread. The graph's passes record on jobs.
/// @par Lifetime
/// Everything in GameRendererDeps must outlive it; native windows must outlive their viewports.
class GameRenderer
{
public:
    /// @brief Creates the device, the pipelines, the sky, the tone map and the GPU scene.
    /// @param deps What it uses.
    /// @param desc How it starts.
    /// @return The renderer, or the first error (no GPU, no cooked shaders).
    [[nodiscard]] static Result<std::unique_ptr<GameRenderer>> create(const GameRendererDeps& deps,
                                                                      const GameRendererDesc& desc);

    /// @brief Use create().
    /// @param deps What it uses.
    /// @param desc How it starts.
    GameRenderer(const GameRendererDeps& deps, const GameRendererDesc& desc);

    /// @brief Waits for the GPU, then destroys every viewport before the device.
    ~GameRenderer();

    GameRenderer(const GameRenderer&) = delete;            ///< Not copyable: owns the device.
    GameRenderer& operator=(const GameRenderer&) = delete; ///< Not copyable: owns the device.

    /// @brief Adds a viewport drawn into a native window (a swapchain on it).
    /// @param window The window; NativeWindowType::None isn't accepted.
    /// @param width  Its size in pixels; 0 while it has none.
    /// @param height Its size in pixels.
    /// @param name   For debugging tools, e.g. "Game".
    /// @return Its id, or the swapchain's error.
    [[nodiscard]] Result<ViewportId> addWindowViewport(const Platform::NativeWindowHandle& window, std::uint32_t width,
                                                       std::uint32_t height, std::string name);

    /// @brief Adds a viewport drawn into an offscreen RGBA8 texture (tests, headless).
    /// @param width  Its size in pixels; > 0.
    /// @param height Its size in pixels; > 0.
    /// @param name   For debugging tools.
    /// @return Its id, or the error from creating the texture or the view.
    [[nodiscard]] Result<ViewportId> addOffscreenViewport(std::uint32_t width, std::uint32_t height, std::string name);

    /// @brief Changes a viewport's size (its widget was resized). The swapchain follows at the next frame.
    /// @param viewport The viewport.
    /// @param width    New size in pixels; 0 draws nothing.
    /// @param height   New size in pixels.
    void resize(ViewportId viewport, std::uint32_t width, std::uint32_t height);

    /// @brief Shows or hides a viewport: a hidden one isn't drawn.
    /// @param viewport The viewport.
    /// @param visible  Whether its widget can be seen.
    void setVisible(ViewportId viewport, bool visible);

    /// @brief Sets the fraction of the viewport's size the scene is drawn at; the tone map scales it up.
    /// @param viewport The viewport.
    /// @param scale    0.25 to 1 (clamped).
    void setRenderScale(ViewportId viewport, float scale);

    /// @brief A viewport's render scale.
    /// @param viewport The viewport.
    /// @return 0.25 to 1.
    [[nodiscard]] float renderScale(ViewportId viewport) const;

    /// @brief Sets how a viewport's edges are smoothed within each frame. Off until this is called; ignored while the
    ///        viewport is upscaled (setUpscaling()), which smooths them too.
    ///
    /// MSAA shades the viewport forward, without what needs a G-buffer (GpuScene::setSamples()), and does nothing for
    /// 2D scenes, which FXAA does smooth.
    /// @param viewport     The viewport.
    /// @param antiAliasing The setting.
    void setAntiAliasing(ViewportId viewport, Renderer::AntiAliasing antiAliasing);

    /// @brief How a viewport's edges are smoothed, as set.
    /// @param viewport The viewport.
    /// @return The setting.
    [[nodiscard]] Renderer::AntiAliasing antiAliasing(ViewportId viewport) const;

    /// @brief Sets a viewport's temporal anti-aliasing and upscaling. While it's on, its quality decides the scene's
    /// size
    ///        instead of the render scale; the UI, bloom and overlay shapes are drawn at full size. It needs motion
    ///        vectors, so 2D scenes, the debug viewport and one with a selection outline are drawn as without it.
    /// @param viewport The viewport.
    /// @param settings The method, quality and sharpness.
    void setUpscaling(ViewportId viewport, const Renderer::UpscalingSettings& settings);

    /// @brief A viewport's upscaling, as set.
    /// @param viewport The viewport.
    /// @return The settings.
    [[nodiscard]] const Renderer::UpscalingSettings& upscaling(ViewportId viewport) const;

    /// @brief What rebuilt a viewport's last frame: FSR gives way to our own filter where it can't run.
    /// @param viewport The viewport.
    /// @return `TAA`, FSR with its version, or empty when the last frame wasn't upscaled.
    [[nodiscard]] std::string upscalerRunning(ViewportId viewport) const;

    /// @brief Draws one frame of every visible viewport that has a camera.
    /// @param cameras One entry per viewport id: its camera, or nothing to skip it this frame.
    /// @return Nothing, or an error if the device was lost.
    Result<void> renderFrame(std::span<const std::optional<ViewportCamera>> cameras);

    /// @brief Asks for what's under a pixel of a viewport, found by its next drawn frame (see the class comment).
    ///        A new request replaces one that hasn't been drawn yet.
    /// @param viewport The viewport.
    /// @param x        The pixel, in the viewport's pixels (not the render scale's).
    /// @param y        The pixel.
    void requestPick(ViewportId viewport, std::uint32_t x, std::uint32_t y);

    /// @brief The result of the last pick, once its frame has come back from the GPU; it's handed out once.
    /// @return The result, or nothing yet.
    [[nodiscard]] std::optional<PickResult> takePickResult();

    /// @brief Whether a pick is waiting to be drawn or to come back.
    /// @return True while one is.
    [[nodiscard]] bool pickPending() const;

    /// @brief Asks for a picture of a viewport as its next drawn frame leaves it (after the tone map and overlays).
    ///        It's copied into a readback buffer of that frame slot and read when the slot comes round again, like a
    ///        pick: nothing waits on the GPU, and takeScreenshot() has it a frame or two later. A new request replaces
    ///        one that hasn't been drawn yet.
    /// @param viewport The viewport.
    void requestScreenshot(ViewportId viewport);

    /// @brief The last screenshot, once it has come back from the GPU; it's handed out once.
    /// @return The picture, or nothing yet.
    [[nodiscard]] std::optional<ViewportImage> takeScreenshot();

    /// @brief Whether a screenshot is waiting to be drawn or to come back.
    /// @return True while one is.
    [[nodiscard]] bool screenshotPending() const;

    /// @brief Draws the selection outline in a viewport (the editor viewport; not the game view).
    /// @param viewport The viewport.
    /// @param outline  Whether to draw it; with nothing selected the passes are skipped anyway.
    void setOutline(ViewportId viewport, bool outline);

    /// @brief Moves parallax layers (Parallax2D) for a viewport's camera: on in the game viewport, off in the editor's,
    ///        which shows layers where they were placed so they can be edited.
    /// @param viewport The viewport.
    /// @param parallax Whether to apply it.
    void setParallax(ViewportId viewport, bool parallax);

    /// @brief Whether a viewport shows the scene's camera effects (depth of field, motion blur, vignette, grain, colour
    ///        fringing): on unless switched off. The editor's own view is without, since they belong to the game's
    ///        camera and would blur what's being worked on. Colour grading shows either way.
    /// @param viewport The viewport.
    /// @param effects  Whether to show them.
    void setCameraEffects(ViewportId viewport, bool effects);

    /// @brief Shapes to draw over a viewport's scene each frame until changed (the gizmos), on top of everything,
    ///        before the tone map. The exposure doesn't change them.
    /// @param viewport The viewport.
    /// @param overlay  The shapes; empty draws none.
    void setOverlay(ViewportId viewport, ViewportOverlay overlay);

    /// @brief The game UI to draw over a viewport each frame until changed (GameWorld::buildUi()), after the tone
    ///        map, in the viewport's pixels.
    /// @param viewport The viewport.
    /// @param quads    The quads; empty draws none.
    void setUi(ViewportId viewport, std::vector<GameUi::UiQuad> quads);

    /// @brief The canvases in the world to draw in every viewport until changed (GameWorld::buildWorldUi()): after the
    ///        effects and the camera's blurs, before the bloom; not in a debug view.
    /// @param panels The panels; empty draws none.
    void setWorldUi(std::vector<GameUi::UiPanelPicture> panels);

    /// @brief Tells the renderer whether any instance is marked selected, so the outline passes can be skipped.
    /// @param any True if some InstanceDesc has `selected`.
    void setHasSelection(bool any);

    /// @brief The sprites to draw (GameWorld::sprites()), copied; each viewport culls and sorts them for its own
    /// camera and
    ///        draws them after the scene, tested against its depth.
    /// @param sprites The sprites and tilemaps.
    void setSprites(const Renderer::SpriteList& sprites);

    /// @brief The particles, trails and beams to draw (GameWorld::effects()), copied; drawn after the sprites, hidden
    /// by
    ///        the scene and fading where they go into it. Their particles move once a frame, whatever is drawn.
    /// @param effects What there is, with its textures.
    void setEffects(const Effects::EffectFrame& effects);

    /// @brief The project's compute shaders to run (GameWorld::compute()), copied. They run once a frame, whatever is
    ///        drawn.
    /// @param runs Them.
    void setCompute(std::span<const Effects::ComputeRun> runs);

    /// @brief What they wrote for scripts to read since the last call, for Effects::ComputeScene::setResults().
    /// @return The results, oldest first.
    [[nodiscard]] std::vector<Effects::ComputeResult> takeComputeResults();

    /// @brief The nebulas to draw (GameWorld::nebulas()), copied; none in a debug view.
    /// @param volumes The nebulas.
    /// @param noise   What they're made of (NebulaScene::noise()); may be null without nebulas.
    void setNebulas(std::span<const Effects::NebulaVolume> volumes, const Effects::NebulaNoise* noise);

    /// @brief The stars to draw and light the scene with (GameWorld::stars()), copied. Each viewport's camera has its
    ///        own main light among them (Renderer::chooseSuns()).
    /// @param stars The stars; none in a 2D scene.
    void setStars(std::span<const Renderer::StarDesc> stars);

    /// @brief What lights the `lit` ones in a 2D scene (GameWorld::spriteLighting()), copied; in a 3D one they're drawn
    ///        as they are.
    /// @param lighting The lights, what blocks them, and the ambient light.
    void setSpriteLighting(const Renderer::SpriteLighting& lighting);

    /// @brief The selected sprites and Tilemaps (GameWorld::selectedSprites()): drawn into the outline's mask, so
    ///        they get the orange edge too, around their quads.
    /// @param entities Their entities (entt::entity's values); empty for none.
    void setSelectedSprites(std::span<const std::uint32_t> entities);

    /// @brief Which viewport the debug tools (debug views, wireframes, frozen culling, the grid) apply to; the others
    ///        draw as usual. The editor viewport; none until set.
    /// @param viewport The viewport, or nothing for none.
    void setDebugViewport(std::optional<ViewportId> viewport);

    /// @brief The debug tools' settings, to change; they apply from the next renderFrame().
    /// @return Them.
    [[nodiscard]] Renderer::RenderDebugState& debugState();

    /// @brief Turns the ground grid on or off in the debug viewport.
    /// @param on True to draw it.
    void setGrid(bool on);

    /// @brief Whether the ground grid is on.
    /// @return True if it's drawn.
    [[nodiscard]] bool grid() const
    {
        return m_gridOn;
    }

    /// @brief Whether a debug-view pipeline couldn't be built (logged); the views stay off until the next scene.
    /// @return True after a failure.
    [[nodiscard]] bool debugFailed() const;

    /// @brief The frame capture: request() captures the next frame drawn (every viewport's passes).
    /// @return It.
    [[nodiscard]] Renderer::FrameCapture& frameCapture()
    {
        return *m_capture;
    }

    /// @brief Feeds a performance overlay the frame, once each frame before its quads go into setUi().
    /// @param overlay           The overlay.
    /// @param viewport          The viewport whose size it tells.
    /// @param frameMilliseconds From the frame before to this one.
    /// @param workMilliseconds  What the app's last turn of its loop took, waiting included.
    void updateOverlay(Renderer::PerformanceOverlay& overlay, ViewportId viewport, float frameMilliseconds,
                       float workMilliseconds) const;

    /// @brief What the Stats dock shows about the GPU and the scene on it.
    /// @return The figures, as of the last frame.
    [[nodiscard]] RenderStats stats() const;

    /// @brief Whether a viewport was drawn by the last renderFrame().
    /// @param viewport The viewport.
    /// @return True if its passes ran.
    [[nodiscard]] bool wasDrawn(ViewportId viewport) const;

    /// @brief The size the scene was last drawn at in a viewport: its size times the render scale.
    /// @param viewport The viewport.
    /// @return Width and height in pixels; 0 × 0 before the first frame.
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> sceneSize(ViewportId viewport) const;

    /// @brief An offscreen viewport's target, for tests (its pixels after a frame with `readBackOffscreen`).
    /// @param viewport The viewport.
    /// @return The target, or null for a window viewport.
    [[nodiscard]] Renderer::OffscreenTarget* offscreenTarget(ViewportId viewport);

    /// @brief Replaces the GPU scene with an empty one (its meshes, materials, textures and instances gone), keeping
    ///        every viewport and its view: for opening another scene.
    /// @return Nothing, or the error from creating the new scene (the old one is kept then).
    [[nodiscard]] Result<void> resetScene();

    /// @brief A new, empty GPU scene with this renderer's settings, which isn't drawn: another thread may fill it
    ///        before showScene() takes it.
    /// @return It, or the error.
    [[nodiscard]] Result<std::unique_ptr<Renderer::GpuScene>> makeScene() const;

    /// @brief Draws another GPU scene from now on, as resetScene() does with an empty one.
    /// @param scene From makeScene(); nothing else may be using it any more.
    /// @return Nothing, or why some of what's drawn over the scene can't be (it's the drawn one all the same).
    [[nodiscard]] Result<void> showScene(std::unique_ptr<Renderer::GpuScene> scene);

    /// @brief Copies some of a scene's textures to the GPU in every frame, so that its own first frame needn't copy
    ///        them all at once.
    /// @param scene From makeScene(), filled, and alive until it's shown or this is called again; null stops it.
    /// @param bytes About how much in each frame.
    void copyAhead(Renderer::GpuScene* scene, std::uint64_t bytes = c_copiedPerFrame)
    {
        m_copiedAhead = scene;
        m_copyBudget = bytes;
    }

    /// @brief The scene's light from its Environment: the sun for shading, shadows and the sky, and the exposure.
    /// @param environment The scene's Environment.
    void setEnvironment(const Scene::Environment& environment);

    /// @brief The GPU scene every viewport draws: the world's instances, meshes and materials go into it.
    /// @return It; resetScene() replaces it, so don't keep the reference across that call.
    [[nodiscard]] Renderer::GpuScene& scene()
    {
        return *m_scene;
    }

    /// @brief The device's owner.
    /// @return It.
    [[nodiscard]] Renderer::RenderDevice& device()
    {
        return *m_device;
    }

private:
    /// @brief One viewport: its target, its GpuScene view, and its scene textures.
    struct Viewport
    {
        std::string name;                                     ///< For debugging tools.
        Platform::NativeWindowHandle window{};                ///< A window viewport's window; None for offscreen.
        std::unique_ptr<Rhi::IRhiSwapchain> swapchain;        ///< A window viewport's swapchain.
        std::unique_ptr<Renderer::OffscreenTarget> offscreen; ///< An offscreen viewport's target.
        std::uint32_t width = 0;                              ///< The output's size in pixels.
        std::uint32_t height = 0;
        float renderScale = 1.0F;                                          ///< setRenderScale().
        Renderer::UpscalingSettings upscaling{};                           ///< setUpscaling().
        std::unique_ptr<Renderer::Upscaler> upscaler;                      ///< Made when it's first upscaled.
        Renderer::AntiAliasing antiAliasing = Renderer::AntiAliasing::Off; ///< setAntiAliasing().
        std::unique_ptr<Renderer::Fxaa> fxaa;                              ///< Made when it's first used.
        std::uint32_t jitterFrame = 0;                ///< Counts its upscaled frames, each shifted differently.
        bool upscaled = false;                        ///< The last frame was rebuilt by `upscaler`.
        bool visible = true;                          ///< setVisible().
        bool drawn = false;                           ///< Drawn by the last frame.
        Renderer::ViewId view = Renderer::c_mainView; ///< Its GpuScene view.
        Rhi::TextureHandle color;                     ///< HDR scene colour at the render scale.
        Rhi::TextureHandle depth;                     ///< Depth at the render scale.
        std::uint32_t sceneWidth = 0;                 ///< The scene textures' size.
        std::uint32_t sceneHeight = 0;
        bool outline = false;                                         ///< setOutline().
        bool cameraEffects = true;                                    ///< setCameraEffects().
        bool parallax = false;                                        ///< setParallax().
        Rhi::TextureHandle mask;                                      ///< Selection mask (and pick target), scene size.
        Rhi::ResourceState maskState = Rhi::ResourceState::Undefined; ///< The mask's state after the last frame.
        std::uint32_t maskWidth = 0;                                  ///< The mask's size.
        std::uint32_t maskHeight = 0;
        ViewportOverlay overlay;                                  ///< setOverlay().
        std::unique_ptr<Renderer::AutoExposure> autoExposure;     ///< Made when the scene first asks for it.
        std::unique_ptr<Renderer::Bloom> bloom;                   ///< Made when the scene first asks for it.
        std::unique_ptr<Renderer::CameraEffects> effects;         ///< Likewise: grading and camera effects.
        std::unique_ptr<Renderer::Bounce2D> bounce;               ///< Likewise: a 2D scene's bounced light.
        float exposure = 1.0F;                                    ///< What its frame is drawn with, all included.
        std::vector<GameUi::UiQuad> ui;                           ///< setUi().
        std::unique_ptr<Renderer::DebugLines> debugLines;         ///< Draws its world shapes; made on first use.
        std::unique_ptr<Renderer::DebugLines> screenLines;        ///< Draws its screen shapes; made with debugLines.
        std::optional<Renderer::GraphResource> offscreenResource; ///< Its offscreen target in this frame's graph.
    };

    /// @brief A pick asked for. Plain data.
    struct PickRequest
    {
        ViewportId viewport = 0; ///< Where.
        std::uint32_t x = 0;     ///< The viewport's pixel.
        std::uint32_t y = 0;
    };

    /// @brief The UI pass, made the first time a viewport has UI to draw.
    /// @param slot This frame's slot.
    /// @return It.
    [[nodiscard]] Renderer::UiPass& uiPass(std::uint32_t slot);

    /// @brief Makes the pick and selection-mask draw pipelines in the current GPU scene.
    /// @return Nothing, or the error.
    [[nodiscard]] Result<void> makeOverlayPipelines();

    /// @brief Makes a viewport's mask at its scene size, if it isn't already.
    /// @return False if it couldn't be made.
    bool ensureMask(Viewport& viewport);

    /// @brief Reads a pick's records from this frame slot's readback buffer into m_pickResult.
    /// @param slot The frame slot, whose GPU work has finished.
    void readPick(std::uint32_t slot);

    /// @brief Whether a viewport's next frame can be upscaled (setUpscaling()).
    [[nodiscard]] bool upscales(ViewportId id) const;

    /// @brief Makes a viewport's scene textures, if they aren't already: at its size times its render scale, or at the
    ///        size its upscaling asks for.
    /// @return False if a texture couldn't be made (the viewport is skipped this frame).
    bool ensureSceneTextures(Viewport& viewport, bool upscaling);

    /// @brief The tone-map pass for a target format, made on first use (a swapchain's format and RGBA8 differ).
    /// @return The pass, or null if its pipeline couldn't be built.
    Renderer::ToneMapPass* toneMapFor(Rhi::RhiFormat format);

    GameRendererDeps m_deps;
    GameRendererDesc m_desc;
    std::unique_ptr<Renderer::RenderDevice> m_device;
    std::unique_ptr<Renderer::PipelineLibrary> m_pipelines;
    std::unique_ptr<Renderer::SkyAtmosphere> m_sky;
    std::unique_ptr<Renderer::GpuScene> m_scene;
    /// @brief About 5 ms over PCI Express 4: what's drawn stays smooth, and a gigabyte takes a quarter of a second.
    static constexpr std::uint64_t c_copiedPerFrame = 64ULL * 1024 * 1024;
    Renderer::GpuScene* m_copiedAhead = nullptr; ///< copyAhead()'s; not owned.
    std::uint64_t m_copyBudget = c_copiedPerFrame;
    std::map<Rhi::RhiFormat, std::unique_ptr<Renderer::ToneMapPass>> m_toneMaps; ///< By target format.
    AssetId m_toneMapShader{};
    Math::Vec3 m_sunDirection{0.4F, 0.8F, -0.6F};       ///< Towards the sun or, at night, the moon.
    Math::Color m_sunColor{1.0F, 1.0F, 1.0F, 1.0F};     ///< Its colour.
    float m_sunIntensity = 3.0F;                        ///< The sun's illuminance.
    Scene::Environment m_environment{};                 ///< The last setEnvironment(): the sky is drawn from it.
    double m_skySeconds = 0.0;                          ///< Time for the stars' flicker.
    double m_skyTurn = 0.0;                             ///< Degrees the stars have turned by themselves.
    float m_sunAngle = 0.0F;                            ///< Radians across the sun's disc.
    Renderer::ScreenSpaceSettings m_screenSpace{};      ///< The environment's ambient occlusion and reflections.
    Renderer::FogSettings m_fog{};                      ///< Its fog.
    bool m_rayShadows = false;                          ///< The environment's rayTracedShadows.
    bool m_bouncedLight = false;                        ///< Its bouncedLight, in a 3D scene.
    float m_bounceIntensity = 1.0F;                     ///< Its bounceIntensity.
    Renderer::BouncedLightSettings m_bounceSettings{};  ///< From its bounceQuality.
    bool m_twoD = false;                                ///< A 2D scene (setEnvironment()): no sky, the background.
    Math::Color m_background{0.19F, 0.3F, 0.47F, 1.0F}; ///< A 2D scene's background (setEnvironment()).
    float m_exposure = 1.0F;                            ///< Before the tone curve.
    std::optional<Renderer::AutoExposureSettings> m_autoExposure; ///< Set: each viewport adapts (3D scenes).
    Renderer::CameraEffectsSettings m_effects{};                  ///< The scene's grading and camera effects.
    std::optional<Renderer::BloomSettings> m_bloom;               ///< Set: each viewport's bright parts glow.
    std::chrono::steady_clock::time_point m_lastFrame = std::chrono::steady_clock::now(); ///< renderFrame()'s last run.
    std::vector<Viewport> m_viewports;                                                    ///< By ViewportId.

    Renderer::DrawPipelines m_pickPipelines{}; ///< psPick, in the current GPU scene.
    Renderer::DrawPipelines m_maskPipelines{}; ///< psSelectionMask, in the current GPU scene.
    Renderer::PipelineId m_outlinePipeline{};  ///< SelectionOutline.hlsl.
    Rhi::BufferHandle m_pickBuffer;            ///< The records psPick appends to (GPU only).
    Rhi::ResourceState m_pickBufferState = Rhi::ResourceState::Undefined;              ///< After the last frame.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_pickReadback{};          ///< A copy per frame slot.
    std::array<std::optional<PickRequest>, Rhi::c_maxFramesInFlight> m_pickInFlight{}; ///< What each slot picked.
    std::optional<PickRequest> m_pickRequest;                                          ///< Asked for, not drawn yet.
    std::optional<PickResult> m_pickResult;                                            ///< Come back, not taken yet.
    bool m_hasSelection = false;                                                       ///< setHasSelection().

    /// @brief Debug views, wireframes and frozen culling; remade with the scene (its pipelines are the scene's).
    std::unique_ptr<Renderer::RenderDebug> m_debug;
    std::unique_ptr<Renderer::InfiniteGrid> m_grid;              ///< The ground grid; made on first use.
    std::unique_ptr<Renderer::DepthPositionView> m_positionView; ///< The Position view's pass; made on first use.
    std::unique_ptr<Renderer::SpritePass> m_spritePass;          ///< Draws the sprites; made on first use.
    std::unique_ptr<Renderer::EffectPass> m_effectPass;          ///< Draws the effects; made on first use.
    std::unique_ptr<Renderer::ComputePass> m_computePass;        ///< Runs setCompute(); made on first use.
    std::vector<Effects::ComputeRun> m_computeRuns;              ///< setCompute().
    std::unique_ptr<Renderer::NebulaPass> m_nebulaPass;          ///< Draws the nebulas; made on first use.
    Effects::EffectFrame m_effectFrame;                          ///< setEffects().
    std::vector<Renderer::StarDesc> m_stars;                     ///< setStars().
    std::unique_ptr<Renderer::UiPass> m_uiPass;                  ///< Draws the game UI; made on first use.
    std::unique_ptr<Renderer::WorldUiPass> m_worldUiPass;        ///< Draws canvases in the world; made on first use.
    std::vector<GameUi::UiPanelPicture> m_worldUi;               ///< setWorldUi().
    Renderer::SpriteList m_sprites;                              ///< setSprites().
    Renderer::SpriteLighting m_spriteLighting;                   ///< setSpriteLighting().
    std::vector<std::uint32_t> m_selectedSprites;                ///< setSelectedSprites(), sorted.
    std::vector<Renderer::SpriteQuad> m_bounceSprites; ///< What's around a view, for its bounced light (reused).
    std::vector<Renderer::SpriteQuad> m_sortedSprites; ///< What a view sees, sorted for its camera (reused).
    std::optional<ViewportId> m_debugViewport;         ///< setDebugViewport().
    bool m_warnedLights = false;                       ///< Said that a view has too many lights.
    bool m_warnedSamples = false;                      ///< Said that MSAA couldn't be used.
    bool m_warnedShadows = false;                      ///< Said that a view has too many shadows.
    bool m_gridOn = false;                             ///< setGrid().
    std::unique_ptr<Renderer::FrameCapture> m_capture; ///< The frame capture (F9).

    /// @brief A screenshot copied in a frame slot, waiting for the slot to come round. Plain data.
    struct ShotInFlight
    {
        ViewportId viewport = 0; ///< Which viewport.
        std::uint32_t width = 0; ///< Its size when copied.
        std::uint32_t height = 0;
        Rhi::RhiFormat format = Rhi::RhiFormat::Rgba8Srgb; ///< The copied image's format (a swapchain's may be BGRA).
        Rhi::BufferHandle buffer;                          ///< The readback buffer, made for it.
    };

    /// @brief Adds the copy of a requested screenshot's viewport to the end of the frame, if it was drawn.
    /// @param graph The compiled graph (where it left an offscreen target).
    /// @param slot  This frame's slot.
    /// @param lists The frame's lists; a list with the copy is appended.
    /// @return Nothing, or the error from getting a command list.
    [[nodiscard]] Result<void> recordScreenshot(const Renderer::RenderGraph& graph, std::uint32_t slot,
                                                std::vector<Rhi::IRhiCommandList*>& lists);

    /// @brief Reads a screenshot copied in this frame slot into m_shotResult.
    /// @param slot The frame slot, whose GPU work has finished.
    void readScreenshot(std::uint32_t slot);

    std::optional<ViewportId> m_shotRequest;                                            ///< Asked for, not drawn yet.
    std::array<std::optional<ShotInFlight>, Rhi::c_maxFramesInFlight> m_shotInFlight{}; ///< Copied per slot.
    std::optional<ViewportImage> m_shotResult;                                          ///< Come back, not taken yet.
};
} // namespace Meow2::Game
