/// @file
/// @brief GpuScene: meshes and instances in GPU buffers, culled in compute and drawn indirectly.

#pragma once

#include <Meow2/Assets/Texture/CookedTexture.h>
#include <Meow2/Assets/Texture/Image.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Graphics/Renderer/ComputePass.h>
#include <Meow2/Graphics/Renderer/LightGrid.h>
#include <Meow2/Graphics/Renderer/NebulaPass.h>
#include <Meow2/Graphics/Renderer/PipelineLibrary.h>
#include <Meow2/Graphics/Renderer/RenderDevice.h>
#include <Meow2/Graphics/Renderer/RenderGraph.h>
#include <Meow2/Graphics/Renderer/ShadowAtlas.h>
#include <Meow2/Graphics/Renderer/ShadowCascades.h>
#include <Meow2/Graphics/Renderer/SkyAtmosphere.h>
#include <Meow2/Graphics/Renderer/Suns.h>
#include <Meow2/Graphics/Rhi/IRhiDevice.h>
#include <Meow2/Graphics/Shader/BindlessLayout.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Scene/Environment.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <queue>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
/// @brief How to build a variant set of a GpuScene's draw pipelines (makeDrawPipelines()). Plain data.
struct DrawPipelineOptions
{
    std::vector<Assets::ShaderOptionChoice> options{}; ///< The shader variant, e.g. a debug view.
    Rhi::FillMode fill = Rhi::FillMode::Solid;         ///< Filled, or only edges.
    Rhi::BlendMode blend = Rhi::BlendMode::None; ///< How the draw lists combine with the target (blended surfaces keep
                                                 ///< alpha blending unless this is Additive).
    bool depthTest = true;                       ///< Whether depth is tested.
    bool depthWrite = true;                      ///< Whether the draw lists write depth.
    bool meshlets = true; ///< Also build the meshlet path's pipelines, where the GPU has mesh shaders. False keeps
                          ///< frames drawn with this set on the indirect path.
    /// @brief The (first) colour target's format; empty: the scene's (GpuSceneDesc::colorFormat).
    std::optional<Rhi::RhiFormat> colorFormat{};
    std::array<Rhi::RhiFormat, Rhi::c_maxColorTargets - 1> extraColorFormats{}; ///< More targets, e.g. a G-buffer's.
    bool blended = true;               ///< Also build the pipeline for blended surfaces (DrawPipelines::blend).
    std::string pixelEntry = "psMain"; ///< The pixel shader (`psShadow` for the sun's shadow casters).
    std::string name = "Variant";      ///< Prefix of the pipelines' names.
};

/// @brief A GpuScene's draw pipelines: one per draw list for each path, and one for blended surfaces. Plain data.
struct DrawPipelines
{
    std::array<PipelineId, MEOW2_DRAW_LIST_COUNT> lists{};     ///< Indirect path: one per MEOW2_DRAW_LIST_*.
    PipelineId blend{};                                        ///< For blended surfaces (both paths).
    std::array<PipelineId, MEOW2_DRAW_LIST_COUNT> meshLists{}; ///< Meshlet path: one per MEOW2_DRAW_LIST_*.
    bool hasMeshLists = false;                                 ///< Whether `meshLists` were built.
};

/// @brief Consecutive draw lists (MEOW2_DRAW_LIST_*, with MEOW2_DRAW_LIST_COATED added for coated materials). Plain
/// data.
struct DrawListRange
{
    std::uint32_t first = 0;                     ///< The first.
    std::uint32_t count = MEOW2_DRAW_LIST_COUNT; ///< How many.
};

/// @brief What the meshlet path drew, for statistics. Plain data.
struct MeshletStats
{
    std::uint32_t meshlets = 0;       ///< Meshlets of every opaque instance (before any culling).
    std::uint64_t triangles = 0;      ///< Their triangles.
    std::uint32_t meshletsDrawn = 0;  ///< Meshlets left after culling instances and then meshlets, a few frames ago.
    std::uint32_t trianglesDrawn = 0; ///< Their triangles.
    bool valid = false;               ///< False until a meshlet-path frame has come back from the GPU.
};

/// @brief Whether a view skips what's hidden behind other things (GpuScene::setOcclusionCulling()).
enum class OcclusionCulling : std::uint8_t
{
    Off,   ///< Everything in the frustum is drawn.
    On,    ///< Hidden instances and meshlets are skipped.
    Frozen ///< As On, but what's hidden stays as it was in the last frame before: for looking at it from elsewhere.
};

/// @brief What occlusion culling skipped in a view, for statistics. Plain data.
struct OcclusionStats
{
    std::uint32_t instances = 0;        ///< Opaque instances in the frustum, a few frames ago.
    std::uint32_t instancesHidden = 0;  ///< Of those, how many were hidden as a whole.
    std::uint32_t instancesSimpler = 0; ///< Of those in view, how many a simpler level was good enough for.
    std::uint32_t meshletsHidden = 0;   ///< Meshlets of the others that were hidden (meshlet path only).
    bool valid = false;                 ///< False until a frame with occlusion culling has come back from the GPU.
};

/// @brief What to create a GpuScene with. Plain data.
struct GpuSceneDesc
{
    AssetId shader{};          ///< `shaders/GpuDriven.hlsl`.
    AssetId deferredShader{};  ///< `shaders/Deferred.hlsl`, for the deferred path (setDeferred()); unset: forward only.
    AssetId shadowShader{};    ///< `shaders/Shadows.hlsl`: the sun's shadow (setShadows()); unset: no shadows.
    AssetId rayShadowShader{}; ///< `shaders/RayShadows.hlsl`: ray-traced shadows (setRayShadows()); unset: none.
    AssetId probeShader{};     ///< `shaders/Probes.hlsl`: bounced light (setBouncedLight()); unset: none. Needs
                               ///< rayShadowShader too, which prepares what its rays hit.
    AssetId occlusionShader{}; ///< `shaders/DepthPyramid.hlsl`: occlusion culling (setOcclusionCulling()); unset: none.
    AssetId screenSpaceShader{}; ///< `shaders/ScreenSpace.hlsl`: ambient occlusion and reflections of the picture
                                 ///< (setScreenSpace()); unset: none.
    AssetId fogShader{};         ///< `shaders/Fog.hlsl`: fog and light shafts (setFog()); unset: none.
    AssetId resolveShader{};     ///< `shaders/Resolve.hlsl`: multi-sampling (setSamples()); unset: none.
    std::uint32_t instanceCapacity = 1;                   ///< Most instances; > 0.
    Rhi::RhiFormat colorFormat = Rhi::RhiFormat::Unknown; ///< Format of the colour target.
};

/// @brief What's worked out from the picture itself: ambient occlusion and reflections. Plain data.
struct ScreenSpaceSettings
{
    bool occlusion = false;           ///< Corners, creases and what stands close to something get less ambient light.
    float occlusionRadius = 1.0F;     ///< How far away something may be to darken a surface, in metres; above 0.
    float occlusionStrength = 1.0F;   ///< 1 is realistic, more is darker, 0 none.
    bool reflections = false;         ///< Polished surfaces reflect what's in the picture, not only the sky.
    float reflectionRoughness = 0.5F; ///< Roughness from which they don't; they fade out before it. 0..1.
};

/// @brief A scene's screen-space settings, with values that make no sense brought into range.
/// @param environment The scene's environment.
/// @return The settings; everything off for a 2D scene.
[[nodiscard]] ScreenSpaceSettings screenSpaceSettings(const Scene::Environment& environment);

/// @brief Fog and the light that shows in it. Plain data.
struct FogSettings
{
    bool enabled = false;                ///< Whether there's any.
    Math::Color color{1.0F, 1.0F, 1.0F}; ///< How much of the light that hits it goes on, linear.
    Math::Color glow{0.0F, 0.0F, 0.0F};  ///< Light of its own, linear.
    float density = 0.02F;               ///< How thick it is, per metre.
    float height = 0.0F;                 ///< The height (Y) up to which it's that thick.
    float falloff = 0.0F;                ///< How fast it thins out above that, per metre.
    float anisotropy = 0.5F;             ///< How much brighter it is when looking towards a light, -0.9..0.9.
    float sky = 1.0F;                    ///< How much of it covers the empty sky, 0..1.
    bool shafts = true;                  ///< Lamps light it and shadows show in it; without, it's evenly lit.
    float distance = 64.0F;              ///< How far away they do, in metres of view depth.
};

/// @brief A scene's fog, with values that make no sense brought into range.
/// @param environment The scene's environment.
/// @return The settings; off for a 2D scene.
[[nodiscard]] FogSettings fogSettings(const Scene::Environment& environment);

/// @brief How the sun's shadow is drawn. Plain data.
struct SunShadowSettings
{
    bool enabled = true;        ///< Whether the sun casts shadows.
    CascadeSettings cascades{}; ///< Cascades and resolution; `distance` is worked out by the scene (see setShadows()).
    float maxDistance = 200.0F; ///< The farthest shadows reach, in metres.
};

/// @brief How bounced light trades steadiness against how quickly it follows changes and what it costs. Plain data.
struct BouncedLightSettings
{
    std::uint32_t rays = 128; ///< Rays each probe sends per update: a multiple of 64, up to 256. More: less noise, more
                              ///< GPU time.
    float newest = 0.02F;     ///< How much an update counts once a probe has had many, 0..1: smaller is steadier. Where
                          ///< the scene changes, probes start over, so this doesn't slow down following changes there.
    bool software = false; ///< Trace through the scene as voxels even on a GPU with ray queries (GPUs without always
                           ///< do): coarser, walls thinner than a voxel may leak, but no ray-tracing structure.
};

/// @brief The bounced-light settings of a scene's quality and tracing (Scene::Environment::bounceQuality and
///        bounceTracing).
/// @param quality The quality.
/// @param tracing How rays are traced.
/// @return Its settings. Measured on a small glowing box in a closed room, the hardest case: the light's frame-to-frame
///         change is about 1.5 % of it at Low, 1.1 % at Medium and 0.7 % at High.
[[nodiscard]] inline BouncedLightSettings
bouncedLightSettings(Scene::BounceQuality quality, Scene::BounceTracing tracing = Scene::BounceTracing::Auto)
{
    const bool software = tracing == Scene::BounceTracing::Software;
    switch (quality)
    {
        case Scene::BounceQuality::Low:
            return {.rays = 64, .newest = 0.02F, .software = software};
        case Scene::BounceQuality::High:
            return {.rays = 256, .newest = 0.012F, .software = software};
        case Scene::BounceQuality::Medium:
            break;
    }
    return {.rays = 128, .newest = 0.02F, .software = software};
}

/// @brief A simpler version of a mesh, drawn when nobody can tell (levels of detail). Plain data.
/// @see MeshProcessing.h: buildLevels().
struct MeshLevel
{
    std::vector<std::uint32_t> indices{}; ///< Three per triangle, into the mesh's own vertices.
    float error = 0.0F;             ///< How far its surface strays from the full mesh's, in the mesh's units; > 0.
    std::uint32_t firstMeshlet = 0; ///< Where its meshlets start in MeshData::meshlets.
    std::uint32_t meshletCount = 0; ///< How many.
};

/// @brief A mesh ready to upload: quantised positions, octahedral normals and tangents, half-float UVs, RGBA8 colours,
///        32-bit indices, and its meshlets. Plain data.
/// @see MeshProcessing.h: optimizeMesh() and buildMeshlets().
struct MeshData
{
    std::vector<Shader::PackedVertex> vertices{};  ///< Made by makeMesh() or packVertex().
    std::vector<std::uint32_t> indices{};          ///< Three per triangle; clockwise faces the viewer.
    Math::Aabb bounds{};                           ///< The box the positions are quantised in.
    std::vector<Shader::Meshlet> meshlets{};       ///< From buildMeshlets(); GpuScene::addMesh() builds them if empty.
    std::vector<std::uint32_t> meshletVertices{};  ///< Each meshlet's vertices: indices into `vertices`.
    std::vector<std::uint32_t> meshletTriangles{}; ///< Each meshlet's triangles: three 8-bit indices into its
                                                   ///< vertices, low byte first.
    std::vector<Shader::VertexInfluences> influences{}; ///< Which joints move each vertex; empty without a skin.
    /// @brief Each morph target's deltas, one per vertex; empty without any.
    std::vector<std::vector<Shader::MorphDelta>> morphs{};
    /// @brief Simpler versions, each with fewer triangles than the one before; at most MEOW2_MESH_LEVELS. Their
    /// meshlets
    ///        follow the full mesh's in `meshlets`.
    std::vector<MeshLevel> levels{};
};

/// @brief One vertex before packing. Plain data.
struct VertexAttributes
{
    Math::Vec3 position{};                      ///< Inside the mesh's bounds.
    Math::Vec3 normal{0.0F, 1.0F, 0.0F};        ///< Unit normal.
    Math::Vec4 tangent{1.0F, 0.0F, 0.0F, 1.0F}; ///< xyz along +U, unit; w the bitangent's sign (±1).
    Math::Vec2 uv{};                            ///< Texture coordinates.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F};  ///< Linear vertex colour.
};

/// @brief Encodes one vertex: position quantised within `bounds`, octahedral normal and tangent, half-float UVs, RGBA8
///        colour.
/// @param vertex The vertex.
/// @param bounds The mesh's box.
/// @return The packed vertex.
[[nodiscard]] Shader::PackedVertex packVertex(const VertexAttributes& vertex, const Math::Aabb& bounds);

/// @brief The vertex arrays of a mesh, for makeMesh(). Plain data.
struct MeshArrays
{
    std::span<const Math::Vec3> positions{};  ///< Positions.
    std::span<const Math::Vec3> normals{};    ///< Unit normals; as many as positions.
    std::span<const Math::Vec4> tangents{};   ///< As many as positions, or empty (tangents along +X).
    std::span<const Math::Vec2> uvs{};        ///< As many as positions.
    std::span<const Math::Color> colors{};    ///< As many as positions, or empty (white).
    std::span<const std::uint32_t> indices{}; ///< Three per triangle, clockwise.
};

/// @brief Packs a mesh for upload.
/// @param arrays Its vertex arrays and indices.
/// @param bounds A box around the positions.
/// @return The mesh.
/// @pre The vertex arrays that are given have as many elements as `positions` (asserted).
[[nodiscard]] MeshData makeMesh(const MeshArrays& arrays, const Math::Aabb& bounds);

/// @brief A unit cube, for test scenes.
/// @return Its 24 vertices and 36 indices, with UVs 0..1 on each face.
[[nodiscard]] MeshData makeCube();

/// @brief One texture slot of a material. Plain data.
struct MaterialTexture
{
    std::int32_t texture = -1;       ///< From GpuScene::addTexture(), or -1 for none.
    std::int32_t sampler = -1;       ///< From GpuScene::addSampler(), or -1 for linear, repeating, mipmapped.
    Math::Vec2 uvOffset{0.0F, 0.0F}; ///< KHR_texture_transform: added to the UV last.
    float uvRotation = 0.0F;         ///< KHR_texture_transform: radians, counter-clockwise in UV space.
    Math::Vec2 uvScale{1.0F, 1.0F};  ///< KHR_texture_transform: multiplies the UV first.
};

/// @brief A metallic-roughness material to add to a GpuScene (glTF's model). Plain data.
struct MaterialDesc
{
    Math::Color baseColorFactor{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear RGBA; multiplies the texture and vertex colour.
    MaterialTexture baseColor{};                         ///< sRGB texture.
    float metallic = 1.0F;                               ///< 0..1; multiplies the texture's B.
    float roughness = 1.0F;                              ///< 0..1; multiplies the texture's G.
    MaterialTexture metallicRoughness{};                 ///< Linear texture.
    MaterialTexture normal{};                            ///< Linear tangent-space normal map, +Y up.
    float normalScale = 1.0F;                            ///< Scales the normal map's X and Y.
    MaterialTexture occlusion{};                         ///< Linear texture, occlusion in R.
    float occlusionStrength = 1.0F;                      ///< 0..1.
    Math::Color emissiveFactor{0.0F, 0.0F, 0.0F, 1.0F};  ///< Linear RGB; multiplies the texture.
    MaterialTexture emissive{};                          ///< sRGB texture.
    bool alphaMask = false;                              ///< Discard pixels whose alpha is below `alphaCutoff`.
    float alphaCutoff = 0.5F;                            ///< For `alphaMask`.
    bool blend = false;                                  ///< Blended over what's behind, sorted, no depth writes.
    bool doubleSided = false;                            ///< Both sides drawn, each lit from its own side.
    // Coatings (glTF's KHR_materials_clearcoat, _sheen, _specular, _ior). The defaults draw, and cost, as without them.
    float clearCoat = 0.0F;                            ///< 0..1: a clear layer on top; multiplies the texture's R.
    MaterialTexture clearCoatTexture{};                ///< Linear texture.
    float clearCoatRoughness = 0.0F;                   ///< 0..1; multiplies the texture's G.
    MaterialTexture clearCoatRoughnessTexture{};       ///< Linear texture.
    MaterialTexture clearCoatNormal{};                 ///< The coat's own normal map; none: the mesh's normal.
    float clearCoatNormalScale = 1.0F;                 ///< Scales the coat's normal map's X and Y.
    Math::Color sheenColor{0.0F, 0.0F, 0.0F, 1.0F};    ///< Linear RGB; multiplies the texture; black: no sheen.
    MaterialTexture sheenColorTexture{};               ///< sRGB texture.
    float sheenRoughness = 0.0F;                       ///< 0..1; multiplies the texture's A.
    MaterialTexture sheenRoughnessTexture{};           ///< Any texture with alpha.
    float specular = 1.0F;                             ///< 0..1: non-metals' reflections; multiplies the texture's A.
    MaterialTexture specularTexture{};                 ///< Any texture with alpha.
    Math::Color specularColor{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear RGB: tints them; multiplies the texture.
    MaterialTexture specularColorTexture{};            ///< sRGB texture.
    float ior = 1.5F;                                  ///< Index of refraction, 1 or more.
    // Glass and liquids (KHR_materials_transmission, _volume). Above 0, `transmission` draws the surface after
    // everything opaque, showing what's behind it; `blend` then only says whether alpha counts as well.
    float transmission = 0.0F;             ///< 0..1: how much light passes through; multiplies the texture's R.
    MaterialTexture transmissionTexture{}; ///< Linear texture.
    float thickness = 0.0F;                ///< In the mesh's units; multiplies the texture's G; 0: a thin sheet.
    MaterialTexture thicknessTexture{};    ///< Linear texture.
    Math::Color attenuationColor{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear RGB: white light after `attenuationDistance`.
    float attenuationDistance = 0.0F;                     ///< World units; 0: the inside stays clear.
    // Glow the shader works out itself (see Assets::MaterialParameters): at the outline, and as a grid of lines.
    Math::Color edgeColor{0.0F, 0.0F, 0.0F, 1.0F}; ///< Linear RGB; black: none.
    float edgeWidth = 0.3F;                        ///< 0..1: how far it reaches in from the outline.
    Math::Color gridColor{0.0F, 0.0F, 0.0F, 1.0F}; ///< Linear RGB; black: none.
    float gridSize = 1.0F;                         ///< Metres from line to line, above 0.
    float gridWidth = 0.03F;                       ///< Metres.
    bool missingTexture = false;                   ///< Draws a pink and black checker (missingTextureMaterial()).
};

/// @brief The material drawn instead of one whose texture can't be found or read: a pink and black checker the shader
///        works out itself, matte and opaque, so the mistake is easy to see.
/// @param doubleSided As the material it stands in for, so no side goes missing.
/// @return The material.
[[nodiscard]] MaterialDesc missingTextureMaterial(bool doubleSided);

/// @brief One instance to draw: a mesh with a material at a place in the world. Plain data.
struct InstanceDesc
{
    Math::Mat4 world{};         ///< Local → world, row vectors (Math conventions); any scale, mirroring included.
    std::uint32_t mesh = 0;     ///< From GpuScene::addMesh().
    std::uint32_t material = 0; ///< From GpuScene::addMaterial(); a higher index gets a colour from its index.
    bool movable = false;       ///< Moves at runtime: casts into the sun's shadow every frame, not into its cache.
    bool selected =
        false; ///< Selected in the editor: drawn into the selection outline's mask (MEOW2_INSTANCE_SELECTED).
    std::uint32_t pose = 0; ///< DeformedPose::version of a deformed mesh, so a new shape counts as a change; else 0.
};

/// @brief A mesh drawn once per element of a compute program's buffer. Plain data.
struct SwarmDesc
{
    std::uint64_t key = 0;      ///< Effects::ComputeRun::key, for ComputePass::drawn().
    std::uint32_t count = 0;    ///< The buffer's elements.
    std::uint32_t mesh = 0;     ///< InstanceDesc::mesh.
    std::uint32_t material = 0; ///< InstanceDesc::material. A see-through one isn't drawn.
    Math::Mat4 local{};         ///< Turns and scales the mesh before its element does; its translation is ignored.
    Math::Sphere bounds{};      ///< Holds everything drawn, in the world: shadows reach this far.
    bool selected = false;      ///< InstanceDesc::selected.
};

/// @brief Most swarms in a scene: each part of a model drawn by a compute program is one.
inline constexpr std::uint32_t c_maxSwarms = 64;

/// @brief How to draw a deformed mesh as it was last posed, from GpuScene::setPose(). Plain data.
struct DeformedPose
{
    Math::Mat4 world{};        ///< For InstanceDesc::world: the pose is already in world space, except for a scale and
                               ///< a move.
    std::uint32_t version = 0; ///< For InstanceDesc::pose: another number whenever the shape is another.
};

/// @brief GpuScene::setLevelError() for a picture nobody can tell from full meshes: a surface moves less than a pixel.
inline constexpr float c_levelErrorPixels = 1.0F;

/// @brief Identifies one of a GpuScene's views (cameras drawn each frame), from GpuScene::addView().
using ViewId = std::uint32_t;

/// @brief The view every GpuScene starts with: the one the overloads without a ViewId use.
inline constexpr ViewId c_mainView = 0;

/// @brief The scene's light until lights are entities: one sun and a sky/ground ambient. Plain data.
struct SceneLighting
{
    Math::Vec3 sunDirection{0.4F, 0.8F, 0.6F};          ///< Towards the sun; normalised. In front of glTF models (+Z).
    Math::Color sunColor{1.0F, 1.0F, 1.0F, 1.0F};       ///< Linear colour; with a sky, the atmosphere tints it.
    float sunIntensity = 3.0F;                          ///< Multiplies sunColor.
    Math::Color skyColor{0.45F, 0.55F, 0.7F, 1.0F};     ///< Ambient light from above, linear.
    Math::Color groundColor{0.15F, 0.13F, 0.11F, 1.0F}; ///< Ambient light from below, linear.
    float exposure = 1.0F;                              ///< Scales the final colour before the tone curve.
    float sunAngle = 0.0F; ///< Radians across the sun's disc, which softens its shadows with distance; 0: sharp edges.
};

/// @brief What the point and spot lights' shadows cost in a view's last frame. Plain data.
struct LightShadowStats
{
    std::uint32_t lights = 0;      ///< Lights in view with a shadow.
    std::uint32_t dropped = 0;     ///< Lights in view that should have one, but there was no room.
    std::uint32_t maps = 0;        ///< Shadow maps those lights have (a point light has six).
    std::uint32_t staticDrawn = 0; ///< Maps whose static casters were drawn (their light or a caster changed).
    std::uint32_t mapsDrawn = 0;   ///< Maps put together again: those, and the ones a movable caster moved in.
};

/// @brief The GPU-driven path: one compute pass culls every instance and sorts the survivors into draw lists, and one
///        GPU-driven call per list draws them with metallic-roughness PBR.
///
/// There's no per-object work on the CPU for opaque and alpha-masked surfaces, so the cost of a frame doesn't grow with
/// the instance count. Instances and meshes live in buffers the shaders read by heap index, and vertices are pulled by
/// the vertex or mesh shader.
///
/// - **Draw lists** (MEOW2_DRAW_LIST_*): back faces culled (most meshes), mirrored instances (negative scale reverses
///   the winding, so front faces are culled instead), and double-sided materials (nothing culled).
/// - **Two paths** for the lists. The *indirect path* draws each surviving instance whole (an indirect draw each). The
///   *meshlet path*, on GPUs with mesh shaders, culls each instance's meshlets too: a task shader tests 32 at a time
///   against the frustum and by their normal cones, and a mesh shader draws the ones left. It's on by default where it
///   can run (setMeshlets()); both draw the same image.
/// - **Occlusion culling** (setOcclusionCulling()): the lists are drawn in two phases, so what's hidden behind other
///   things costs next to nothing and nothing visible is ever missing. Needs GpuSceneDesc::occlusionShader.
/// - **Blended materials** are left out of the lists. They're drawn after them, one direct draw per instance, sorted
///   back to front on the CPU, without writing depth.
/// - **Light:** one sun and a sky/ground ambient (SceneLighting), then exposure and a tone curve.
/// - **Instances** live in a persistent GPU buffer with stable slots, Unreal's "GPU Scene" model: a 3 × 4 transform
///   and last frame's (InstanceTransform), and what's drawn (InstanceInfo) apart from it. Each frame only the changed
///   slots are uploaded, and a compute pass (`csScatter`) copies them into place before anything culls, so the cost of
///   a frame follows what moved, not the scene's size. setInstances() finds the changes itself; addInstance(),
///   updateInstance() and removeInstance() work slot by slot.
/// - **Views:** each camera drawn in a frame is a view (addView()) with its own culling lists, G-buffer, shadow
///   cascades and caches; the scene's meshes, materials, textures and instances are shared. The overloads without a
///   ViewId draw the main view.
///
/// It's a RenderDevice user: it keeps a CPU copy of its meshes and instances, and makes its buffers again from them
/// when the backend changes.
/// @par Thread safety
/// Not thread-safe. The passes it adds run on jobs, which only read it. One that isn't drawn yet may be filled (meshes,
/// textures, samplers, materials) on another thread, as long as only that thread uses it; it's made, drawn and
/// destroyed on the main thread.
class GpuScene
{
public:
    /// @brief Creates the buffers and pipelines.
    /// @param device    The device. Must outlive the scene.
    /// @param pipelines Builds the pipelines; uses the same `device`. Must outlive the scene.
    /// @param desc      Capacity and formats.
    /// @return The scene, or an error from creating them.
    [[nodiscard]] static Result<std::unique_ptr<GpuScene>> create(RenderDevice& device, PipelineLibrary& pipelines,
                                                                  const GpuSceneDesc& desc);

    /// @brief Use create().
    /// @param device    The device.
    /// @param pipelines Builds the pipelines.
    /// @param desc      Capacity and formats.
    GpuScene(RenderDevice& device, PipelineLibrary& pipelines, const GpuSceneDesc& desc);

    /// @brief Destroys the buffers.
    ~GpuScene();

    GpuScene(const GpuScene&) = delete;            ///< Not copyable: owns buffers.
    GpuScene& operator=(const GpuScene&) = delete; ///< Not copyable: owns buffers.

    /// @brief Uploads a mesh, and keeps a copy for the next device.
    /// @param mesh The mesh. Without meshlets, buildMeshlets() makes them (optimizeMesh() is the caller's choice: it
    ///             reorders the triangles).
    /// @return Its index, for Shader::InstanceData::mesh, or an error.
    [[nodiscard]] Result<std::uint32_t> addMesh(const MeshData& mesh);

    /// @brief Gives one instance its own copy of a mesh's vertices, for setPose() to bend.
    ///
    /// Everything else (indices, meshlets, materials) is shared with the mesh. Copies given back are used again, so
    /// spawning and removing the same model costs no new memory.
    /// @param mesh A mesh from addMesh() with MeshData::influences or morphs.
    /// @return The copy's index, for InstanceDesc::mesh, or an error (not such a mesh, too many, out of memory).
    /// @post setPose() must be called before the next frame.
    [[nodiscard]] Result<std::uint32_t> acquireDeformedMesh(std::uint32_t mesh);

    /// @brief Gives a copy back. No instance may use it any more.
    /// @param mesh From acquireDeformedMesh(); any other index is ignored.
    void releaseDeformedMesh(std::uint32_t mesh);

    /// @brief Poses a deformed mesh; the GPU bends its vertices at the next frame, and only when the pose is new.
    /// @param mesh    From acquireDeformedMesh().
    /// @param joints  One matrix per joint: rest position → world (row vectors; inverse bind matrix × the joint's world
    ///                transform). For a mesh without influences, one: the entity's world transform.
    /// @param weights Each morph target's weight; missing ones are 0.
    /// @return What to draw it with. A pose with a value that isn't finite is ignored.
    /// @pre `joints` isn't empty (asserted).
    DeformedPose setPose(std::uint32_t mesh, std::span<const Math::Mat4> joints, std::span<const float> weights);

    /// @brief Whether a mesh can be bent: it has influences or morph targets.
    /// @param mesh From addMesh().
    /// @return True if acquireDeformedMesh() takes it.
    [[nodiscard]] bool deformable(std::uint32_t mesh) const
    {
        return m_deformSources.contains(mesh);
    }

    /// @brief How many meshes the last frame bent, for statistics and tests: 0 while every pose stands still.
    /// @return The count.
    [[nodiscard]] std::uint32_t deformedLastFrame() const
    {
        return m_lastDeformed;
    }

    /// @brief Chooses the meshlet path or the indirect path for the next frames.
    /// @param on True for the meshlet path where the GPU has mesh shaders (the default); false for the indirect path.
    void setMeshlets(bool on)
    {
        m_meshletsWanted = on;
    }

    /// @brief Whether the meshlet path can run: the GPU has mesh shaders and its pipelines are built.
    /// @return True if setMeshlets(true) draws with meshlets.
    [[nodiscard]] bool meshletsAvailable() const;

    /// @brief Whether the next frame draws with meshlets: asked for, available, and the pipeline override (if any) has
    ///        meshlet pipelines.
    /// @return True for the meshlet path.
    [[nodiscard]] bool usesMeshlets() const;

    /// @brief Chooses whether a view skips what's hidden behind other things, for the next frames.
    ///
    /// The first phase draws what last frame's depth doesn't hide; the second what it skipped but this frame's depth
    /// shows. So the image is the same as without. Off until this is called.
    /// @param mode How. Ignored (Off) without GpuSceneDesc::occlusionShader.
    /// @param view Which view.
    void setOcclusionCulling(OcclusionCulling mode, ViewId view = c_mainView);

    /// @brief What occlusion culling skipped. The GPU's counts arrive a few frames late.
    /// @param view Which view.
    /// @return The counts.
    [[nodiscard]] OcclusionStats occlusionStats(ViewId view = c_mainView) const;

    /// @brief Lets a view draw simpler versions of meshes (MeshData::levels) where the difference is too small to see.
    ///
    /// The camera's passes allow this many pixels, its sun shadows as many texels of the shadow map. Blended surfaces
    /// and ray tracing keep the full mesh. Off (0) until this is called.
    /// @param pixels How far a simpler surface may stray on screen; 1 is hard to see, 0 draws full meshes only.
    /// @param view   Which view.
    void setLevelError(float pixels, ViewId view = c_mainView);

    /// @brief Adds a view: a camera drawn each frame with its own culling lists, G-buffer and shadow maps (an editor's
    ///        second viewport). Its buffers are made at once; its textures at its first frame.
    /// @return Its id, for the ViewId overloads; or an error from creating its buffers.
    [[nodiscard]] Result<ViewId> addView();

    /// @brief Removes a view added with addView() and frees its GPU objects (once the GPU is done with them).
    /// @param view The view; not c_mainView.
    void removeView(ViewId view);

    /// @brief How many views draw (the main view included).
    /// @return The count.
    [[nodiscard]] std::uint32_t viewCount() const;

    /// @brief What the meshlet path drew. The GPU's counts arrive a few frames late (they're read back without
    ///        waiting).
    /// @param view Which view.
    /// @return The counts.
    [[nodiscard]] MeshletStats meshletStats(ViewId view = c_mainView) const;

    /// @brief Where the meshlet path's counters land, for tests: MEOW2_TASK_COUNT_SIZE `uint`s, laid out as
    ///        MEOW2_TASK_COUNT_*.
    /// @param view Which view.
    /// @return The buffer; changes when the backend does.
    [[nodiscard]] Rhi::BufferHandle meshletCountBuffer(ViewId view = c_mainView) const;

    /// @brief Uploads a texture at the start of the next frame, and keeps a copy for the next device.
    ///
    /// The image is cooked uncompressed (RGBA8 with mips); cook it with Assets::cookTexture() for BC7 or BC5.
    /// @param image The pixels, RGBA8.
    /// @param srgb  True for colour (base colour, emissive), false for data (normals, roughness).
    /// @param name  Shown in debugging tools.
    /// @return Its index, for MaterialDesc, or an error (an empty image, or the device refused).
    [[nodiscard]] Result<std::uint32_t> addTexture(const Assets::Image& image, bool srgb, std::string name = "Texture");

    /// @brief Uploads a cooked texture (BC7, BC5 or RGBA8, every level) at the start of the next frame, and keeps it
    ///        for the next device.
    /// @param texture The texture, from Assets::cookTexture() or a `.m2texture` file.
    /// @param name    Shown in debugging tools.
    /// @return Its index, for MaterialDesc, or an error (no levels, or the device refused).
    [[nodiscard]] Result<std::uint32_t> addTexture(Assets::CookedTexture texture, std::string name = "Texture");

    /// @brief Adds a sampler, or finds an identical one already added; kept for the next device.
    /// @param desc How it filters and wraps.
    /// @return Its index, for MaterialTexture::sampler, or an error from the device.
    [[nodiscard]] Result<std::uint32_t> addSampler(const Rhi::SamplerDesc& desc);

    /// @brief Sets the sun and ambient light, from the next setView().
    /// @param lighting The light.
    void setLighting(const SceneLighting& lighting)
    {
        m_lighting = lighting;
    }

    /// @brief Changes only SceneLighting::exposure, from the next setView(): with automatic exposure each view has its
    ///        own.
    /// @param exposure Scales the final colour before the tone curve.
    void setExposure(float exposure)
    {
        m_lighting.exposure = exposure;
    }

    /// @brief Sets the point and spot lights, from the next setView(). Each view keeps the ones it sees, the nearest
    ///        MEOW2_MAX_LIGHTS of them, and works out which touch each tile of the screen on the GPU; forward,
    ///        deferred and blended surfaces are all lit from those tiles.
    /// @param lights The lights; copied.
    void setLights(std::span<const LightDesc> lights);

    /// @brief How many point and spot lights a view drew with, as of its last setView().
    /// @param viewId The view.
    /// @return The lights in view.
    [[nodiscard]] std::uint32_t lightsInView(ViewId viewId = c_mainView) const;

    /// @brief How many lights a view saw but left out, being past MEOW2_MAX_LIGHTS, as of its last setView().
    /// @param viewId The view.
    /// @return The lights left out (the farthest ones).
    [[nodiscard]] std::uint32_t lightsDropped(ViewId viewId = c_mainView) const;

    /// @brief Turns the point and spot lights' shadows on or off (LightDesc::castShadows says which lights cast them).
    ///        They need GpuSceneDesc::shadowShader.
    /// @param enabled False: no point or spot light casts a shadow.
    void setLightShadows(bool enabled);

    /// @brief Turns ray-traced shadows on or off: the sun and the four local lights largest on screen then get their
    ///        shadows from rays against the real triangles, one per pixel and light, smoothed over time and space by
    ///        AMD's FidelityFX denoiser. The other lights keep their shadow maps, as do blended surfaces and forward
    ///        shading, so the maps are still drawn.
    ///
    /// Needs rayShadowsSupported() and setDeferred(); otherwise every shadow comes from the maps. Off by default.
    /// @param enabled True to trace.
    void setRayShadows(bool enabled)
    {
        m_rayShadowsWanted = enabled;
    }

    /// @brief Whether ray-traced shadows can be drawn: the GPU has ray queries and GpuSceneDesc::rayShadowShader was
    ///        given.
    /// @return True if setRayShadows() has an effect in deferred shading.
    [[nodiscard]] bool rayShadowsSupported() const;

    /// @brief How many lights, the sun included, got ray-traced shadows in a view's last addPasses().
    /// @param viewId The view.
    /// @return The lights; 0 when every shadow came from the maps.
    [[nodiscard]] std::uint32_t rayShadowLights(ViewId viewId = c_mainView) const;

    /// @brief Turns bounced light on or off: light probes on grids around each view's camera trace rays, so surfaces
    ///        are lit by what the sun, the lamps and glowing materials light around them, and by the sky only as far as
    ///        it can be seen from there. Without it the whole sky lights everything, indoors too.
    ///
    /// Works in deferred and forward shading. Needs bouncedLightSupported(). Off by default. After it's switched on,
    /// or the light changes, it takes some dozens of frames to settle.
    /// @param enabled  True for bounced light.
    /// @param strength Multiplies the light that surfaces pass on and glow with; 1 is realistic, 0 leaves the sky.
    void setBouncedLight(bool enabled, float strength = 1.0F)
    {
        m_bouncedLightWanted = enabled;
        m_bounceStrength = strength;
    }

    /// @brief Whether bounced light can be drawn: the GPU can read storage textures and GpuSceneDesc::probeShader was
    ///        given. With ray queries (and rayShadowShader) rays are traced against the triangles; without, through
    ///        the scene as voxels.
    /// @return True if setBouncedLight() has an effect.
    [[nodiscard]] bool bouncedLightSupported() const;

    /// @brief Whether bounced light traces through voxels: the GPU has no ray queries, or
    /// BouncedLightSettings::software.
    /// @return True for voxels, false for ray queries.
    [[nodiscard]] bool bouncedLightTracesVoxels() const;

    /// @brief Sets how bounced light trades steadiness against speed and cost.
    /// @param settings The settings; rays is rounded down to a multiple of 64 and kept in 64..256.
    void setBouncedLightSettings(const BouncedLightSettings& settings)
    {
        m_bounceSettings = settings;
        m_bounceSettings.rays = std::clamp(settings.rays / 64U * 64U, 64U, 256U);
        m_bounceSettings.newest = std::isfinite(settings.newest) ? std::clamp(settings.newest, 0.005F, 1.0F) : 0.02F;
    }

    /// @brief Sets the ambient occlusion and the reflections worked out from the picture. Both off by default.
    ///
    /// Only in deferred shading, with GpuSceneDesc::screenSpaceShader. Reflections show the last frame's picture, so a
    /// view's first frame has none, and need screenReflectionsSupported(). Blended surfaces get neither.
    /// @param settings What to work out, and how.
    void setScreenSpace(const ScreenSpaceSettings& settings)
    {
        m_screenSpaceSettings = settings;
    }

    /// @brief Sets the fog between the camera and what it sees. Off by default.
    ///
    /// In deferred and forward shading, on blended surfaces too, with GpuSceneDesc::fogShader. Views drawn straight to
    /// a swapchain and debug views have none.
    /// @param settings The fog.
    void setFog(const FogSettings& settings)
    {
        m_fogSettings = settings;
    }

    /// @brief Whether reflections of the picture can be traced: the GPU's shaders can read storage textures and
    ///        GpuSceneDesc::screenSpaceShader was given.
    /// @return True if ScreenSpaceSettings::reflections has an effect in deferred shading.
    [[nodiscard]] bool screenReflectionsSupported() const;

    /// @brief What a view's point and spot shadows cost, as of its last setView() and addPasses().
    /// @param viewId The view.
    /// @return The counts.
    [[nodiscard]] LightShadowStats lightShadowStats(ViewId viewId = c_mainView) const;

    /// @brief How many point and spot lights setLights() gave.
    /// @return The lights, before culling.
    [[nodiscard]] std::uint32_t lightCount() const
    {
        return static_cast<std::uint32_t>(m_lights.size());
    }

    /// @brief Lights the scene with a sky and draws it behind the scene, or goes back to the flat sky and ground
    ///        colours of SceneLighting.
    /// @param sky The sky, or null for none. Must outlive the scene, or be unset first; its addPasses() goes before
    ///            this scene's each frame. Its stars (SkyAtmosphere::setStars()) light the scene too: for each view
    ///            the brightest sun there takes the place of SceneLighting's.
    void setSky(const SkyAtmosphere* sky)
    {
        m_sky = sky;
    }

    /// @brief Draws nebulas over the opaque scene and dims the see-through surfaces inside and behind them.
    /// @param nebulas What draws them, or null for none. Must outlive the scene, or be unset first.
    void setNebulas(NebulaPass* nebulas)
    {
        m_nebulas = nebulas;
    }

    /// @brief Where a view's nebulas lie, for passes that draw into its picture after addPasses().
    /// @param viewId The view.
    /// @return A resource of this frame's graph; std::nullopt without nebulas in view.
    [[nodiscard]] std::optional<GraphResource> nebulaDepths(ViewId viewId) const
    {
        return m_nebulas != nullptr ? m_nebulas->depths(viewId) : std::nullopt;
    }

    /// @brief Heap index of nebulaDepths(), for NebulaSeen.hlsli.
    /// @param viewId The view.
    /// @return It; 0 without nebulas in view.
    [[nodiscard]] std::uint32_t nebulaDepthsIndex(ViewId viewId) const
    {
        return m_nebulas != nullptr ? m_nebulas->depthsIndex(viewId) : 0;
    }

    /// @brief Whether the sky is drawn behind the scene (it still lights it). Debugging views turn it off, so their
    ///        background is plain and an overdraw count isn't raised by it.
    /// @param draw True to draw it (the default).
    void setSkyPass(bool draw)
    {
        m_skyPass = draw;
    }

    /// @brief How the sun's shadow is drawn: cascaded shadow maps, needing GpuSceneDesc::shadowShader.
    ///
    /// Each cascade has a cached map of the static casters, drawn again only when the cascade moved, the sun turned or
    /// a static instance changed, and a map drawn every frame: a copy of the cached one, with the movable casters
    /// (MEOW2_INSTANCE_MOVABLE) drawn over it. Lighting (forward and deferred) reads that map.
    /// How far shadows reach is worked out from the instances' bounds and the camera, in powers of two (so it rarely
    /// changes), at most `maxDistance`.
    /// @param settings The settings; a change of cascades or resolution draws every static map again.
    void setShadows(const SunShadowSettings& settings);

    /// @brief How the sun's shadow is drawn.
    /// @return The settings.
    [[nodiscard]] const SunShadowSettings& shadows() const
    {
        return m_shadowSettings;
    }

    /// @brief How many times a cascade's cached map of static casters has been drawn since the scene was made: for
    ///        statistics and tests (it should rise only when the camera moves far, the sun turns or the scene changes).
    /// @param view Which view.
    /// @return The count.
    [[nodiscard]] std::uint32_t staticShadowRedraws(ViewId view = c_mainView) const;

    /// @brief The cascades of the last setView() with shadows.
    /// @param view Which view.
    /// @return Them; empty without shadows.
    [[nodiscard]] std::span<const ShadowCascade> shadowCascades(ViewId view = c_mainView) const;

    /// @brief Each cascade's shadow map (static and movable casters), as lighting reads it.
    /// @param view Which view.
    /// @return The maps; unset handles before the first frame with shadows.
    [[nodiscard]] const std::array<Rhi::TextureHandle, c_maxShadowCascades>& shadowMaps(ViewId view = c_mainView) const;

    /// @brief Draws opaque surfaces deferred: a **G-buffer** pass writes each surface's properties (the textures
    ///        gBuffer() lists), then a **Lighting** pass shades every pixel once from them, rebuilding its position
    ///        from depth. Off: one **Opaque** pass shades as it draws (forward). Both give the same image.
    ///
    /// Only when the scene was made with GpuSceneDesc::deferredShader and draws into its own colour texture (not a
    /// swapchain); a pipeline override (debug views) always draws forward. Blended surfaces are always forward.
    /// @param deferred True for the deferred path.
    void setDeferred(bool deferred)
    {
        m_deferred = deferred;
    }

    /// @brief Smooths the edges of a view's surfaces: several samples of depth and coverage per pixel (MSAA), averaged
    ///        once everything is drawn. 1 (none) until this is called.
    ///
    /// The view is then shaded forward, whatever setDeferred() says: a G-buffer with several samples would cost as many
    /// times its memory and lighting. So it has no ray-traced shadows, ambient occlusion, screen reflections or motion
    /// vectors. Edges drawn inside a surface (textures, cut-out materials) stay as they are. The first use of a count
    /// builds its pipelines, which takes a moment. Ignored without GpuSceneDesc::resolveShader, for a swapchain, and
    /// with a pipeline override.
    /// @param samples 1, 2, 4 or 8; lowered to what the GPU has.
    /// @param view    Which view.
    void setSamples(std::uint32_t samples, ViewId view = c_mainView);

    /// @brief How many samples per pixel this frame was drawn with (after addPasses()).
    /// @param view Which view.
    /// @return 1, 2, 4 or 8.
    [[nodiscard]] std::uint32_t drawnSamples(ViewId view = c_mainView) const;

    /// @brief Why multi-sampling that was asked for isn't used, e.g. too little GPU memory.
    /// @return The message; empty if nothing failed. Another sample count or backend tries again.
    [[nodiscard]] const std::string& samplesError() const
    {
        return m_samplesError;
    }

    /// @brief Whether this frame drew deferred (after addPasses()).
    /// @param view Which view.
    /// @return True if the G-buffer and Lighting passes were added.
    [[nodiscard]] bool drewDeferred(ViewId view = c_mainView) const;

    /// @brief Whether the next frame into a texture will be drawn deferred, as far as can be told beforehand.
    /// @return True unless it's switched off, a pipeline override is set or its pipelines weren't built.
    [[nodiscard]] bool drawsDeferred() const;

    /// @brief This frame's motion vectors in the graph (gBuffer()[4]): how far each drawn pixel moved since the last
    ///        frame, now minus before, in clip space, without the frame's jitter. Zero where nothing was drawn.
    /// @param view Which view.
    /// @return The resource.
    /// @pre drewDeferred() (asserted).
    [[nodiscard]] GraphResource motionResource(ViewId view = c_mainView) const;

    /// @brief This frame's clip space → last frame's, for what stands still, without either frame's jitter.
    /// @param view Which view, after setView() and before endFrame().
    /// @return The matrix; the identity on a view's first frame.
    [[nodiscard]] Math::Mat4 clipToPrevious(ViewId view = c_mainView) const;

    /// @brief The G-buffer textures (created on the first deferred frame, at the colour target's size): albedo
    ///        (RGBA8 sRGB), normal (RGBA16F), material (RGBA8: metallic, roughness, occlusion), emissive (RGBA16F).
    /// @param view Which view.
    /// @return Them; unset handles before the first deferred frame.
    [[nodiscard]] const std::array<Rhi::TextureHandle, 5>& gBuffer(ViewId view = c_mainView) const;

    /// @brief Adds a material, and keeps a copy for the next device.
    /// @param material Its parameters.
    /// @return Its index, for InstanceDesc::material, or an error when the scene has too many.
    [[nodiscard]] Result<std::uint32_t> addMaterial(const MaterialDesc& material);

    /// @brief Replaces a material's parameters in place (an edited material file): every instance drawn with it
    ///        changes at the next frame, and cached shadows are drawn again.
    /// @param index    From addMaterial().
    /// @param material Its new parameters.
    /// @return Nothing, or ErrorCode::InvalidArgument for an index that was never added.
    [[nodiscard]] Result<void> setMaterial(std::uint32_t index, const MaterialDesc& material);

    /// @brief Sets every instance: instance i goes in slot i, and slots past the end are freed. Only what differs from
    ///        the slots' current contents is uploaded at the next frame, so calling it every frame with a scene where
    ///        one object moved uploads one record. Any time between frames; the GPU never has to be idle.
    /// @param instances The instances; at most GpuSceneDesc::instanceCapacity.
    void setInstances(std::span<const InstanceDesc> instances);

    /// @brief Adds one instance in a free slot (the lowest), uploaded at the next frame.
    /// @param instance What to draw where.
    /// @return Its slot, which stays its own until removeInstance(); or ErrorCode::OutOfMemory when
    ///         GpuSceneDesc::instanceCapacity slots are in use.
    [[nodiscard]] Result<std::uint32_t> addInstance(const InstanceDesc& instance);

    /// @brief Changes one instance, uploaded at the next frame (nothing is uploaded if it didn't change).
    /// @param slot     From addInstance(), or an index given to setInstances().
    /// @param instance Its new description.
    /// @pre The slot is in use (asserted).
    void updateInstance(std::uint32_t slot, const InstanceDesc& instance);

    /// @brief Frees a slot: the instance isn't drawn from the next frame, and the slot can be reused.
    /// @param slot The slot; an unused one is ignored.
    void removeInstance(std::uint32_t slot);

    /// @brief Sets what's drawn from compute programs' buffers. Their instances are placed on the GPU each frame, in
    ///        slots after the others, and then culled, drawn, traced and given shadows like movable instances. The
    ///        voxels of bounced light without ray tracing leave them out. Call every frame, before setView().
    /// @param swarms Them. Those past c_maxSwarms or GpuSceneDesc::instanceCapacity are left out and logged once.
    void setSwarms(std::span<const SwarmDesc> swarms);

    /// @brief Where the swarms' buffers are.
    /// @param source Its simulate() comes before this scene's passes in each graph. Null for none; must outlive the
    ///               scene, or be unset first.
    void setSwarmSource(const ComputePass* source)
    {
        m_swarmSource = source;
    }

    /// @brief Which swarm a slot belongs to, for picking.
    /// @param slot A slot, e.g. from a pick.
    /// @return Index into what setSwarms() was given; std::nullopt for an ordinary instance.
    [[nodiscard]] std::optional<std::size_t> swarmAt(std::uint32_t slot) const;

    /// @brief How many instance records the last frame uploaded (changed slots plus the ones settling: a slot that
    ///        moved is sent once more the frame after, so its previous transform catches up). For statistics and tests.
    /// @return The count.
    [[nodiscard]] std::uint32_t instanceUploads() const
    {
        return m_lastUploads;
    }

    /// @brief The GPU's instance records, for tests: InstanceTransform per slot.
    /// @return The buffer; changes when the backend does.
    [[nodiscard]] Rhi::BufferHandle instanceTransformBuffer() const
    {
        return m_transformBuffer;
    }

    /// @brief Sets a view's camera for this frame. FrameConstants::viewProjectionRelative is worked out here from
    ///        `viewProjection` and `cameraPosition`.
    /// @param frameSlot IRhiDevice::frameSlot().
    /// @param frame     What shaders see. Its `jitter` is applied here, on top of its matrices.
    /// @param frustum   What's visible, in world space like the instances.
    /// @param view      Which view.
    void setView(std::uint32_t frameSlot, const Shader::FrameConstants& frame, const Math::Frustum& frustum,
                 ViewId view = c_mainView);

    /// @brief Builds a set of the scene's draw pipelines from another variant of its shader, or with other states.
    ///
    /// The pipelines live in the PipelineLibrary, so they survive backend switches and shader reloads. Debugging tools
    /// use it for view modes and wireframes; an editor could use it for selection outlines.
    /// @param options The variant and states.
    /// @return The pipelines, or the error from building one.
    [[nodiscard]] Result<DrawPipelines> makeDrawPipelines(const DrawPipelineOptions& options);

    /// @brief Draws with other pipelines instead of the scene's own, until cleared.
    /// @param pipelines From makeDrawPipelines(); std::nullopt for the scene's own.
    void setPipelineOverride(std::optional<DrawPipelines> pipelines)
    {
        m_override = pipelines;
    }

    /// @brief Adds a pass that draws this frame's culled instances again with other pipelines, over what's in the
    ///        targets (e.g. a wireframe on top of the shaded scene). Blended surfaces are drawn too.
    /// @param graph     The frame's graph, after addPasses().
    /// @param name      The pass's name.
    /// @param pipelines From makeDrawPipelines(). On a meshlet-path frame they need meshlet pipelines
    ///                  (DrawPipelineOptions::meshlets), or only the blended surfaces are drawn again.
    /// @param color     The colour target in the graph (addPasses()' result).
    /// @param colorTexture The same texture.
    /// @param depth     The depth target given to addPasses().
    /// @param frameSlot IRhiDevice::frameSlot().
    /// @param debug     Marks the pass as a debugging tool's (GraphPass::debug), e.g. a wireframe.
    /// @param view      Which view's lists.
    /// @param extra     More resources the pipelines' shaders touch (the editor's pick buffer, written by the pixel
    ///                  shader), so the graph places their barriers too.
    void addOverlayPass(RenderGraph& graph, std::string name, const DrawPipelines& pipelines, GraphResource color,
                        Rhi::TextureHandle colorTexture, Rhi::TextureHandle depth, std::uint32_t frameSlot,
                        bool debug = false, ViewId view = c_mainView, std::span<const GraphAccess> extra = {});

    /// @brief Adds a view's culling and drawing passes. The first call of a frame also adds the passes every view
    ///        shares: new textures copied, and the changed instances uploaded and scattered into place.
    /// @param graph     The frame's graph; the same one for every view drawn this frame.
    /// @param frameSlot IRhiDevice::frameSlot().
    /// @param swapchain Draws to this swapchain; null to use `color`.
    /// @param color     The colour target when `swapchain` is null.
    /// @param depth     The depth target, D32Float.
    /// @param clear     The colour to clear to.
    /// @param view      Which view; setView() for it came first this frame.
    /// @return The colour target in the graph, for passes after these (tone mapping, debugging); an unset resource
    ///         when drawing to a swapchain.
    GraphResource addPasses(RenderGraph& graph, std::uint32_t frameSlot, Rhi::IRhiSwapchain* swapchain,
                            Rhi::TextureHandle color, Rhi::TextureHandle depth, const Math::Color& clear,
                            ViewId view = c_mainView);

    /// @brief How much of its textures the GPU hasn't copied yet.
    /// @return Bytes; 0 once every texture added so far has been in a frame.
    [[nodiscard]] std::uint64_t pendingTextureBytes() const;

    /// @brief Copies some of the textures added, in the frame of another scene: a scene that isn't drawn yet gets ready
    ///        over several frames this way. Drawn, a scene copies all that's left in its first one.
    /// @param graph The frame's graph. Call endTextureCopies() once it has been executed.
    /// @param bytes About how much; one texture at least, however large.
    void addTextureCopies(RenderGraph& graph, std::uint64_t bytes);

    /// @brief Lets go of what addTextureCopies() copied from. Call after the graph has been executed (endFrame() does
    ///        it for a scene that's drawn).
    void endTextureCopies();

    /// @brief Records the state of the graph's resources (every view drawn in it), once it's compiled. Call once per
    ///        frame, before the next addPasses().
    /// @param graph The graph.
    void endFrame(const RenderGraph& graph);

    /// @brief The depth target in this frame's graph, for passes after addPasses() that read or test it (an infinite
    ///        grid hidden behind the scene). Importing the texture again would track its state twice.
    /// @param view Which view.
    /// @return The resource the view's last addPasses() imported.
    [[nodiscard]] GraphResource depthResource(ViewId view = c_mainView) const;

    /// @brief A view's light tiles, for tests: a bit per light in view, in (lights + 31) / 32 uints per tile of
    ///        MEOW2_LIGHT_TILE_SIZE pixels, row after row. Left readable by shaders after a frame.
    /// @param view Which view.
    /// @return The buffer; unset before a frame with lights. Changes as it grows and with the backend.
    [[nodiscard]] Rhi::BufferHandle lightTileBuffer(ViewId view = c_mainView) const;

    /// @brief Where the surviving draw counts land, for tests and statistics.
    /// @return A buffer holding one `uint` per draw list (MEOW2_DRAW_LIST_*), the back-culled list first. Changes when
    ///         the backend does.
    /// @param view Which view.
    [[nodiscard]] Rhi::BufferHandle countBuffer(ViewId view = c_mainView) const;

    /// @brief How many instances are drawn, for statistics.
    /// @return Slots in use.
    [[nodiscard]] std::uint32_t instanceCount() const
    {
        return m_liveInstances;
    }

    /// @brief How many meshes were added, for statistics.
    /// @return The count.
    [[nodiscard]] std::uint32_t meshCount() const
    {
        return static_cast<std::uint32_t>(m_meshes.size());
    }

    /// @brief How many materials were added, for statistics.
    /// @return The count.
    [[nodiscard]] std::uint32_t materialCount() const
    {
        return static_cast<std::uint32_t>(m_materials.size());
    }

    /// @brief A texture added with addTexture(), on the current device: what passes outside the scene (sprites) sample
    ///        through its bindless index. Its pixels are uploaded by the next addPasses(), before any later pass.
    /// @param index From addTexture().
    /// @return Its handle; unset for an index out of range.
    [[nodiscard]] Rhi::TextureHandle texture(std::uint32_t index) const
    {
        return index < m_textures.size() ? m_textures[index].texture : Rhi::TextureHandle{};
    }

    /// @brief A texture's bindless index on the current device, for shaders outside the scene (sprites).
    /// @param index From addTexture().
    /// @return Its heap index; Rhi::c_invalidBindlessIndex for an index out of range.
    [[nodiscard]] std::uint32_t textureHeapIndex(std::uint32_t index) const;

    /// @brief A texture's full-size width and height.
    /// @param index From addTexture().
    /// @return Pixels; zero for an index out of range.
    [[nodiscard]] std::array<std::uint32_t, 2> textureSize(std::uint32_t index) const
    {
        if (index >= m_textures.size() || m_textures[index].cooked.mips.empty())
        {
            return {0, 0};
        }
        const auto& top = m_textures[index].cooked.mips.front();
        return {top.width, top.height};
    }

    /// @brief How many textures were added, for statistics.
    /// @return The count.
    [[nodiscard]] std::uint32_t textureCount() const
    {
        return static_cast<std::uint32_t>(m_textures.size());
    }

private:
    /// @brief An instance that can cast a shadow, for finding the maps it's in.
    struct ShadowCaster
    {
        Math::Sphere bounds{};  ///< Around it, in the instances' space.
        std::uint64_t hash = 0; ///< Of its slot, placement, mesh and material.
    };

    /// @brief What a shadow map of a point or spot light was last drawn with, to see when it must be drawn again.
    struct LightShadowMap
    {
        ShadowTile tile{};              ///< Its square of the atlas.
        std::uint64_t light = 0;        ///< A fingerprint of what the light's maps depend on; 0: never drawn.
        std::uint64_t statics = 0;      ///< Of the static casters it sees.
        std::uint64_t movables = 0;     ///< Of the movable ones.
        std::uint64_t seenStatics = 0;  ///< m_staticHash when `statics` was worked out.
        std::uint64_t seenMovables = 0; ///< m_movableHash, likewise.
        bool staticStale = true;        ///< Its static casters must be drawn.
        bool stale = true;              ///< It must be put together again: the static ones copied, the movable drawn.
    };

    /// @brief One map to draw this frame.
    struct LightShadowDraw
    {
        std::uint64_t key = 0;    ///< Its light.
        std::uint32_t face = 0;   ///< Which of the light's maps.
        std::uint32_t record = 0; ///< Its FrameConstants, and half its first CullConstants, in this frame's buffers.
        ShadowTile tile{};        ///< Where it's drawn.
        bool statics = false;     ///< Draw the static casters too (else only copy them and draw the movable ones).
        bool movables = false;    ///< It sees movable casters.
    };

    /// @brief One view's point and spot shadows: an atlas of static casters kept from frame to frame, and the one
    ///        lighting reads, put together from it and the movable casters. Made when a light in view first needs it.
    struct LightShadows
    {
        ShadowAtlas atlas{};            ///< Who has which square, in both textures.
        Rhi::TextureHandle staticMap{}; ///< Static casters.
        Rhi::TextureHandle shadowMap{}; ///< Static and movable ones.
        Rhi::ResourceState staticState = Rhi::ResourceState::Undefined;
        Rhi::ResourceState shadowState = Rhi::ResourceState::Undefined;
        GraphResource staticResource{};
        GraphResource shadowResource{};
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> faceBuffers{};  ///< LightShadowHeader and faces.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> frameBuffers{}; ///< A FrameConstants per map drawn.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> cullBuffers{};  ///< Two CullConstants per map drawn.
        std::unordered_map<std::uint64_t, std::array<LightShadowMap, c_maxShadowFaces>> maps; ///< By light.
        std::vector<LightShadowDraw> draws;                                                   ///< This frame's.
        LightShadowStats stats{};                                                             ///< lightShadowStats().
        bool frame = false; ///< Whether the last setView() found lights with shadows.
    };

    /// @brief A texture whose state is carried from frame to frame, with its place in the current graph.
    struct TrackedTexture
    {
        Rhi::TextureHandle texture{};
        Rhi::ResourceState state = Rhi::ResourceState::Undefined;
        GraphResource resource{};
    };

    /// @brief Likewise a buffer.
    struct TrackedBuffer
    {
        Rhi::BufferHandle buffer{};
        Rhi::ResourceState state = Rhi::ResourceState::Undefined;
        GraphResource resource{};
    };

    /// @brief One ray-traced light of a view, and what its denoiser keeps.
    struct RaySlot
    {
        std::uint64_t key = 0;          ///< Which light has it; 0: none yet.
        bool active = false;            ///< It's traced this frame.
        bool history = false;           ///< Its textures hold this light's last frame.
        Shader::RayShadowLight light{}; ///< The light itself; heap indices are filled in by addRayShadowPasses().
        TrackedBuffer mask{};           ///< The rays' results, a bit per pixel.
        TrackedBuffer tiles{};          ///< The denoiser's note per 8 × 8 pixels.
        TrackedTexture scratch{};       ///< Mean and variance, between passes.
        TrackedTexture past{};          ///< The first filter pass's output, for the next frame.
        std::array<TrackedTexture, 2> moments{}; ///< Mean, variance and sample count: last frame's and this one's.
        TrackedTexture result{};                 ///< What lighting reads.
    };

    /// @brief One view's ray-traced shadows. Its textures are made when a light first needs them.
    struct RayShadows
    {
        std::array<RaySlot, MEOW2_RAY_SHADOW_SLOTS> tracedLights{};          ///< [0] is the sun.
        TrackedTexture previousDepth{};                                      ///< Last frame's depth.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> constants{}; ///< RayShadowConstants and the lights.
        std::uint32_t width = 0;                                             ///< Size its textures were made for.
        std::uint32_t height = 0;                                            ///< Ditto.
        std::uint32_t frameNumber = 0;                                       ///< Frames traced.
        bool frame = false;       ///< addPasses() traced in the frame being built.
        std::uint32_t lights = 0; ///< rayShadowLights().
    };

    /// @brief One view's ambient occlusion and reflections. Its textures are made when a setting needs them and
    ///        released when it doesn't.
    struct ScreenSpace
    {
        TrackedTexture roughOcclusion{}; ///< At half size, before smoothing.
        TrackedTexture occlusion{};      ///< What lighting reads.
        TrackedTexture depthPyramid{};   ///< The nearest depths.
        TrackedTexture traced{};         ///< What the mirror rays found, before the blur, with mips.
        TrackedTexture widths{};         ///< 1 / how far to blur it, with mips.
        TrackedTexture reflections{};    ///< What lighting reads.
        TrackedTexture picture{};        ///< The last frame's lit picture, before exposure, with mips.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> constants{}; ///< ScreenSpaceConstants.
        std::uint32_t width = 0;                                             ///< Size its textures were made for.
        std::uint32_t height = 0;                                            ///< Ditto.
        std::uint32_t frameNumber = 0; ///< Counts frames with a shifted camera: turns the occlusion's pattern.
        bool history = false;          ///< `picture` holds a frame.
        bool frameOcclusion = false;   ///< The frame being built works out occlusion.
        bool frameReflections = false; ///< Ditto, reflections.
    };

    /// @brief What one view's glass shows behind it (GpuSceneGlass.cpp). Made when a view first sees glass, released
    ///        once the scene has none.
    struct Glass
    {
        TrackedTexture picture{}; ///< The picture so far and its depth, with ever blurrier smaller levels.
        std::uint32_t width = 0;  ///< Its size.
        std::uint32_t height = 0; ///< Ditto.
        bool visible = false;     ///< The last setView() found glass in the frustum.
        bool frame = false;       ///< The frame being built copies the picture.
    };

    /// @brief One view's fog (GpuSceneFog.cpp). Made when a view first draws fog, released once it's off.
    struct Fog
    {
        std::array<TrackedTexture, 2> cells{}; ///< The light and density of each cell, this frame's and the last's.
        TrackedTexture integrated{};           ///< Summed up from the camera outwards.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> constants{}; ///< FogConstants.
        std::uint32_t width = 0;                                             ///< Cells across.
        std::uint32_t height = 0;                                            ///< Cells down.
        std::uint32_t current = 0;                                           ///< Which of `cells` this frame fills.
        std::uint32_t frameNumber = 0; ///< Frames since the average started: moves the samples within the cells.
        bool history = false;          ///< The other one of `cells` holds the last frame.
        bool frameGrid = false;        ///< The frame being built fills the grid.
        float distance = 0.0F;         ///< How far the grid reached in the last frame.
        Math::Mat4 view{};             ///< The last setView()'s view matrix.
        Math::Vec3 lastForward{};      ///< The way the camera looked in the last frame.
    };

    /// @brief One blended or glass instance to draw. Plain data.
    struct BlendDraw
    {
        std::uint32_t slot = 0;       ///< The instance.
        std::uint32_t indexCount = 0; ///< Its mesh's indices.
        PipelineId pipeline{};        ///< What draws it.
        bool motion = false;          ///< Writes motion vectors too.
        bool glass = false;           ///< Shows the picture behind it.
    };

    /// @brief How glass is drawn, by MEOW2_DRAW_LIST_* (the sides culled).
    struct GlassPipelines
    {
        std::array<PipelineId, MEOW2_DRAW_LIST_COUNT> forward{}; ///< Colour only.
        std::array<PipelineId, MEOW2_DRAW_LIST_COUNT> motion{};  ///< Over deferred lighting: motion vectors too.
        PipelineId blendMotion{}; ///< Every other blended surface over deferred lighting: motion vectors too.
    };

    /// @brief One view's light probes. Made when bounced light is first on, released when it's off.
    struct Probes
    {
        TrackedTexture light{};        ///< Light arriving, per probe and direction.
        TrackedTexture distance{};     ///< Distance to what's there, and its square.
        TrackedBuffer states{};        ///< ProbeState per probe.
        TrackedBuffer rays{};          ///< The frame's rays.
        std::uint32_t rayCapacity = 0; ///< Rays per probe `rays` was made for.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> constants{}; ///< ProbeConstants and the lamps.
        std::array<Shader::ProbeCascade, MEOW2_PROBE_CASCADES> cascades{};   ///< Where each grid was last updated.
        std::array<std::uint32_t, 2> updated{};                              ///< The grids this frame updates.
        std::uint32_t updates = 0;                                           ///< Frames traced.
        std::uint64_t changesSeen = 0; ///< The last of the scene's ProbeChangeRecords taken into `pending`.
        std::array<std::vector<Shader::ProbeChange>, MEOW2_PROBE_CASCADES> pending{}; ///< Changes each grid hasn't had.
        std::vector<SunLight> suns{};                        ///< ViewSuns::seen when their light was last gathered.
        std::array<bool, MEOW2_PROBE_CASCADES> restartAll{}; ///< Grids all of whose probes start over at their update.
        bool cleared = false;                                ///< `states` holds something sensible.
        bool wanted = false;                                 ///< The last setView() wrote `constants`.
        bool frame = false;                                  ///< addPasses() traced in the frame being built.
        // The scene as voxels, for tracing without ray queries; made only then.
        TrackedBuffer voxels{};    ///< MEOW2_VOXEL_WORDS words per voxel per level (Voxels.hlsli).
        TrackedBuffer distances{}; ///< A byte per voxel per level.
        TrackedBuffer scratch{};   ///< The distance passes' halfway results.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> voxelBuild{}; ///< VoxelBuildConstants per frame.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> voxelWork{};  ///< VoxelWork lists per frame.
        std::array<std::uint64_t, Rhi::c_maxFramesInFlight> voxelWorkBytes{}; ///< Their sizes.
        std::array<Shader::VoxelLevel, MEOW2_PROBE_CASCADES> levels{};        ///< Where each level was made.
        std::uint32_t levelsReady = 0;                                        ///< Bit per level made.
        std::uint32_t levelsStale = 0;                                        ///< Bit per level whose surfaces changed.
        std::uint32_t nextLevel = 0;             ///< Where the search for one to make starts.
        std::optional<std::uint32_t> building{}; ///< The level this frame makes.
        std::uint32_t workCount = 0;             ///< VoxelWork items for it.
        bool traced = false;                     ///< This frame traces through voxels (else with ray queries).
    };

    /// @brief The most meshes a scene holds: the size of the buffers with a record per mesh.
    static constexpr std::uint32_t c_maxMeshes = 4096;

    /// @brief What bending copies of a mesh needs.
    struct DeformSource
    {
        std::vector<Math::Aabb> jointBounds{};   ///< Around the rest vertices each joint moves; empty extents below
                                                 ///< zero: none.
        std::vector<Math::Vec3> morphReach{};    ///< The furthest each target moves any vertex, per axis.
        std::uint32_t influences = 0;            ///< Heap index of the influences, or 0.
        std::uint32_t morphs = 0;                ///< Heap index of the morph deltas, or 0.
        std::vector<std::uint32_t> freeCopies{}; ///< Given back by releaseDeformedMesh().
    };

    /// @brief One instance's copy of a mesh's vertices.
    struct Deformed
    {
        std::uint32_t source = 0;      ///< The mesh it's a copy of.
        Rhi::BufferHandle vertices{};  ///< This frame's vertices, then last frame's.
        Rhi::BufferHandle positions{}; ///< Its positions for ray tracing; made when rays are first wanted.
        Rhi::ResourceState state = Rhi::ResourceState::Undefined;          ///< Of `vertices`.
        Rhi::ResourceState positionsState = Rhi::ResourceState::Undefined; ///< Of `positions`.
        std::vector<Math::Mat4> joints{};                                  ///< The pose.
        std::vector<float> weights{};                                      ///< Its morph weights.
        DeformedPose pose{};                                               ///< What setPose() returned.
        Math::Vec3 center{};                                               ///< The pose's box: its centre in the world.
        float scale = 1.0F;                                                ///< DeformConstants::scale.
        std::uint32_t framesLeft = 0;       ///< Frames that must still run csDeform: a new pose takes two, so that last
                                            ///< frame's vertices catch up.
        std::uint32_t positionsVersion = 0; ///< The pose `positions` holds.
        std::uint32_t rayVersion = 0;       ///< The pose its acceleration structure was built from.
        bool fresh = true;                  ///< Nothing posed yet: there's no last frame.
        bool used = false;                  ///< Not given back.
    };

    /// @brief A mesh's acceleration structure.
    struct RayMesh
    {
        Rhi::AccelerationStructureHandle structure{};
        bool tried = false; ///< Made, or found impossible (no triangles, or out of memory).
    };

    /// @brief Everything one camera needs that another doesn't: its constants, culling lists, meshlet task lists,
    ///        G-buffer, shadow cascades and caches, and this frame's blended order. One per view.
    /// @brief A view's occlusion culling: the depth pyramid and what the first phase skipped. Plain data.
    struct Occlusion
    {
        OcclusionCulling mode = OcclusionCulling::Off;
        Rhi::BufferHandle pyramid; ///< Every level (shaders/Occlusion.hlsli).
        Rhi::BufferHandle hidden;  ///< A uint per instance slot: the first phase found it hidden.
        Rhi::ResourceState pyramidState = Rhi::ResourceState::Undefined;
        Rhi::ResourceState hiddenState = Rhi::ResourceState::Undefined;
        GraphResource pyramidResource;
        GraphResource hiddenResource;
        std::uint32_t depthWidth = 0; ///< The depth target it was made for.
        std::uint32_t depthHeight = 0;
        std::uint32_t width = 0; ///< Level 0.
        std::uint32_t height = 0;
        std::uint32_t levels = 0;
        bool filled = false;      ///< The pyramid holds a frame's depth.
        Math::Mat4 relative{};    ///< That frame's viewProjectionRelative.
        Math::Vec4 camera{};      ///< And its cameraPosition.
        bool frame = false;       ///< On in the frame being built.
        bool second = false;      ///< And that frame has the second phase (not frozen).
        bool listsForAll = false; ///< An overlay had the lists filled again, with hidden things too.
        OcclusionStats stats{};   ///< occlusionStats().
    };

    /// @brief One view's multi-sampled targets (GpuSceneSamples.cpp). Made when a view first asks for several samples,
    ///        released once it's back to one.
    struct Multisampled
    {
        std::uint32_t wanted = 1;    ///< setSamples().
        std::uint32_t frame = 1;     ///< What this frame draws with.
        std::uint32_t samples = 1;   ///< The textures'.
        std::uint32_t width = 0;     ///< Their size.
        std::uint32_t height = 0;    ///< Ditto.
        Rhi::TextureHandle color;    ///< Drawn to instead of the view's colour.
        Rhi::TextureHandle depth;    ///< And of its depth.
        GraphResource colorResource; ///< In the frame being built.
        GraphResource depthResource; ///< Ditto.
    };

    struct View
    {
        Multisampled multisampled; ///< Its targets with several samples per pixel.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> frameBuffers{};   ///< FrameConstants per frame slot.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> cullBuffers{};    ///< CullConstants per frame slot.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> countReadback{};  ///< Meshlet counters, for the CPU.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> deferredInputs{}; ///< DeferredInputs per frame slot.
        std::array<bool, Rhi::c_maxFramesInFlight> slotReadsBack{}; ///< A slot's last frame copied meshlet counts.
        std::array<bool, Rhi::c_maxFramesInFlight> slotOccluded{};  ///< And occlusion culling's.
        Occlusion occlusion;                                        ///< Its occlusion culling.
        Shader::CullConstants cull{};                               ///< Of its last setView(), before flags.
        Rhi::BufferHandle drawBuffer;                               ///< IndirectDraw lists.
        Rhi::BufferHandle countBuffer;                              ///< One count per list.
        Rhi::BufferHandle taskBuffer;                               ///< TaskItem lists, one per draw list.
        Rhi::BufferHandle taskCountBuffer;                          ///< MEOW2_TASK_COUNT_* counters.
        Rhi::BufferHandle taskArgsBuffer;                           ///< Mesh dispatch group counts, per draw list.
        std::uint32_t taskCapacity = 0;                             ///< TaskItems each list has room for.
        Rhi::ResourceState drawState = Rhi::ResourceState::Undefined;
        Rhi::ResourceState countState = Rhi::ResourceState::Undefined;
        Rhi::ResourceState depthState = Rhi::ResourceState::Undefined;
        Rhi::ResourceState taskState = Rhi::ResourceState::Undefined;
        Rhi::ResourceState taskCountState = Rhi::ResourceState::Undefined;
        Rhi::ResourceState taskArgsState = Rhi::ResourceState::Undefined;
        Rhi::TextureHandle lastDepth; ///< The depth target of the last frame.
        GraphResource drawResource;
        GraphResource countResource;
        GraphResource depthResource;
        GraphResource taskResource;
        GraphResource taskCountResource;
        GraphResource taskArgsResource;
        bool drawn = false;                    ///< addPasses() ran for it in the frame being built (endFrame() resets).
        bool frameUsesMeshlets = false;        ///< The path its last addPasses() chose, for overlay passes.
        bool frameDeferred = false;            ///< Whether its last addPasses() drew deferred.
        DrawListRange frameLists{};            ///< The lists its last addPasses() filled.
        bool frameShadows = false;             ///< Whether its last setView() set up the sun's shadow.
        MeshletStats meshletStats{};           ///< What it drew on the meshlet path.
        std::vector<std::uint32_t> blendOrder; ///< Blended slots, farthest first.
        std::vector<std::pair<std::uint32_t, std::uint32_t>> blendDraws; ///< This frame's: slot, index count.
        std::array<Rhi::TextureHandle, 5> gBuffer{}; ///< Albedo, normal, material, emissive, motion.
        std::uint32_t gBufferWidth = 0;              ///< Their size.
        std::uint32_t gBufferHeight = 0;
        std::array<Rhi::ResourceState, 5> gBufferStates{}; ///< Undefined until drawn.
        std::array<GraphResource, 5> gBufferResources{};
        ShadowCascades cascades;                                          ///< Fitted to this view's camera.
        std::array<Rhi::TextureHandle, c_maxShadowCascades> staticMaps{}; ///< Cached static casters, per cascade.
        std::array<Rhi::TextureHandle, c_maxShadowCascades> shadowMaps{}; ///< Static + movable, per cascade.
        std::array<Rhi::ResourceState, c_maxShadowCascades> staticStates{};
        std::array<Rhi::ResourceState, c_maxShadowCascades> shadowStates{};
        std::array<GraphResource, c_maxShadowCascades> staticResources{};
        std::array<GraphResource, c_maxShadowCascades> shadowResources{};
        std::uint32_t shadowMapResolution = 0; ///< The maps' size; 0 before they're made.
        std::uint32_t shadowMapCount = 0;      ///< How many cascades have maps.
        Rhi::BufferHandle shadowDrawBuffer;    ///< The shadow passes' culled draws (reused cascade after cascade).
        Rhi::BufferHandle shadowCountBuffer;
        Rhi::ResourceState shadowDrawState = Rhi::ResourceState::Undefined;
        Rhi::ResourceState shadowCountState = Rhi::ResourceState::Undefined;
        GraphResource shadowDrawResource;
        GraphResource shadowCountResource;
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> shadowCullBuffers{};     ///< 2 CullConstants a cascade.
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> shadowConstantBuffers{}; ///< ShadowConstants.
        /// The casters' FrameConstants (the camera's, with the cascade's view-projection), per frame slot and cascade.
        std::array<std::array<Rhi::BufferHandle, c_maxShadowCascades>, Rhi::c_maxFramesInFlight> shadowFrameBuffers{};
        float levelError = 0.0F;               ///< setLevelError().
        std::uint32_t staticShadowDirty = ~0U; ///< A bit per cascade whose cached map must be drawn again.
        std::uint32_t staticShadowRedraws = 0; ///< staticShadowRedraws().
        ViewSuns suns;                         ///< The suns that light it, as of the last setView().
        std::vector<LightDesc> lights;         ///< With suns among the lamps: those, then setLights()' lights.
        LightGrid lightGrid;                   ///< Its point and spot lights, from the last setView().
        std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> lightBuffers{}; ///< LightData, then the depth bins.
        Rhi::BufferHandle lightTileBuffer;                                      ///< A bit per light, per tile.
        std::uint64_t lightTileBytes = 0;                                       ///< Its size.
        Rhi::ResourceState lightTileState = Rhi::ResourceState::Undefined;
        GraphResource lightTileResource;
        std::uint32_t lightGroupsX = 0; ///< Compute groups that cover the tiles.
        std::uint32_t lightGroupsY = 0; ///< Ditto, down.
        bool frameLights = false;       ///< Whether its last setView() found lights (and the buffers for them).
        LightShadows lightShadows;      ///< Its point and spot lights' shadow maps.
        RayShadows rays;                ///< Its ray-traced shadows.
        Glass glass;                    ///< What its glass shows.
        ScreenSpace screen;             ///< Its ambient occlusion and reflections.
        Fog fog;                        ///< Its fog.
        bool jittered = false;          ///< Its last setView() shifted the camera within a pixel.
        Probes probes;                  ///< Its bounced light.
        bool showProbes = false;        ///< The debug view that draws them is on.
        Math::Mat4 relative{};          ///< viewProjectionRelative of its last setView(), without the jitter.
        Math::Mat4 drawnRelative{};     ///< The same with it: what the depth was drawn with.
        Math::Mat4 projection{};        ///< Ditto, the projection.
        Math::Vec4 camera{};            ///< Ditto, cameraPosition.
        Math::Mat4 previousRelative{};  ///< Those of the last frame drawn, for motion vectors.
        Math::Vec4 previousCamera{};    ///< Ditto.
        bool hasPrevious = false;       ///< Whether a frame was drawn before.
    };

    /// @brief clipToPrevious() of a view.
    [[nodiscard]] static Math::Mat4 clipToPrevious(const View& view);

    /// @brief One slot of the instance buffers, as the CPU keeps it.
    struct InstanceRecord
    {
        InstanceDesc desc{};                       ///< What's drawn; meaningless while free.
        Math::Mat4 previous{};                     ///< The transform the GPU has as "previous" after the next upload.
        std::uint32_t flags = MEOW2_INSTANCE_FREE; ///< MEOW2_INSTANCE_* as uploaded: mirrored, movable or free.
        bool dirty = false;                        ///< Uploaded at the next frame.
        bool settling = false; ///< Moved last upload: sent once more so its previous transform catches up.
    };

    /// @brief Uploads a view's lights and bins and fills in where shaders find them; none leave the light fields 0.
    void writeLights(View& view, std::uint32_t frameSlot, const Math::Frustum& frustum,
                     Shader::FrameConstants& constants);
    /// @brief Adds the pass that marks each tile's lights, before anything that shades.
    void addLightCullingPass(View& view, RenderGraph& graph, std::uint32_t frameSlot);

    /// @brief Makes a view's shadow atlases and their buffers, if they aren't already.
    /// @return False if one couldn't be made (its point and spot lights then cast no shadows this frame).
    bool ensureLightShadows(Rhi::IRhiDevice& device, LightShadows& shadows);
    /// @brief Destroys a view's shadow atlases and forgets every map in them.
    static void destroyLightShadows(Rhi::IRhiDevice& device, LightShadows& shadows);
    /// @brief Places the shadow maps of a view's lights, works out which must be drawn, and writes what their passes
    /// and
    ///        lighting read; sets the lights' LightData::shadow and `constants.lightShadows`.
    void writeLightShadows(View& view, std::uint32_t frameSlot, Shader::FrameConstants& constants);
    /// @brief Adds the passes that draw them: one for the static casters, one for the maps lighting reads. Always both
    ///        (skipped with nothing to draw), so the graph keeps its shape.
    void addLightShadowPasses(View& view, RenderGraph& graph, std::uint32_t frameSlot,
                              const Shader::PushConstants& push);
    /// @brief Writes the frame constants and cull records of one map to draw.
    /// @param relative (World - the light) → the map's clip space.
    void writeLightShadowDraw(const View& view, std::uint32_t frameSlot, const Shader::FrameConstants& constants,
                              const LightShadowDraw& draw, const Math::Vec3& lightPosition, const Math::Mat4& relative,
                              const Math::Frustum& frustum);
    /// @brief Makes the ray-traced shadows' pipelines, if the shader was given and the GPU has ray queries.
    [[nodiscard]] Result<void> createRayPipelines();
    /// @brief Whether this frame traces: supported, wanted, deferred, and something to trace against.
    [[nodiscard]] bool raysWanted() const;
    /// @brief Adds the passes that bring the scene's acceleration structure up to date: meshes without one, then the
    ///        instances. Skipped, but in the graph, when nothing changed.
    /// @param changed Whether instances were uploaded this frame.
    void addRayScenePasses(RenderGraph& graph, std::uint32_t frameSlot, bool changed);
    /// @brief Makes the structures of the meshes that have none, and the buffers their builds read.
    /// @return The builds to record.
    [[nodiscard]] std::vector<std::function<void(Rhi::IRhiCommandList&)>> makeRayMeshes(Rhi::IRhiDevice& device);
    /// @brief Makes a deformed copy's structure if it has none.
    /// @return Its build when its pose is new, else an empty function.
    [[nodiscard]] std::function<void(Rhi::IRhiCommandList&)>
    makeDeformedRayMesh(Rhi::IRhiDevice& device, RayMesh& record, std::uint32_t mesh, Deformed& deformed);
    /// @brief Makes room for every instance in the scene's structure, per power of two.
    /// @return False when out of GPU memory.
    [[nodiscard]] bool ensureRayScene(Rhi::IRhiDevice& device);
    /// @brief Destroys the acceleration structures and their buffers.
    void destroyRayScene(Rhi::IRhiDevice& device);
    /// @brief Gives the view's ray slots to the sun and the local lights largest on screen, and notes the slot in their
    ///        LightData::shadow. A light keeps its slot while it stays among them.
    void chooseRayLights(View& view, const Shader::FrameConstants& constants);
    /// @brief Makes a view's textures and buffers for the active slots, at the G-buffer's size.
    /// @return False when out of GPU memory.
    [[nodiscard]] bool ensureRayShadows(Rhi::IRhiDevice& device, View& view);
    /// @brief Destroys them.
    static void destroyRayShadows(Rhi::IRhiDevice& device, RayShadows& rays);
    /// @brief Adds the passes that trace and denoise, after the G-buffer's.
    /// @param results [in,out] Gets what the lighting pass must wait for.
    /// @return The heap index of the view's RayShadowConstants; 0 when nothing is traced.
    [[nodiscard]] std::uint32_t addRayShadowPasses(View& view, RenderGraph& graph, std::uint32_t frameSlot,
                                                   const Shader::PushConstants& push, Rhi::TextureHandle depth,
                                                   std::vector<GraphAccess>& results);
    /// @brief Takes over the states the frame left a view's ray textures in.
    static void endRayShadows(RayShadows& rays, const RenderGraph& graph);

    /// @brief Makes the screen-space passes' pipelines, if the shader was given.
    [[nodiscard]] Result<void> createScreenSpacePipelines();
    /// @brief Makes what a view's settings need at the G-buffer's size, and releases what they don't.
    /// @return False when out of GPU memory: the frame then goes without.
    [[nodiscard]] bool ensureScreenSpace(Rhi::IRhiDevice& device, View& view, bool occlusion, bool reflections);
    /// @brief Destroys a view's screen-space textures and buffers.
    static void destroyScreenSpace(Rhi::IRhiDevice& device, ScreenSpace& screen);
    /// @brief Adds the occlusion's and the reflections' passes, after the G-buffer's.
    /// @param inputs  [in,out] Gets the results' heap indices.
    /// @param results [in,out] Gets what the lighting pass must wait for.
    void addScreenSpacePasses(View& view, RenderGraph& graph, std::uint32_t frameSlot, Shader::DeferredInputs& inputs,
                              std::vector<GraphAccess>& results);
    /// @brief Adds the pass that keeps the lit picture for the next frame's reflections; none if they're off.
    void addKeepPicturePass(View& view, RenderGraph& graph, std::uint32_t frameSlot, Rhi::TextureHandle color,
                            GraphResource colorResource);
    /// @brief Makes m_screenSampler if it isn't there.
    /// @return Whether it's there now.
    [[nodiscard]] bool ensureScreenSampler();
    /// @brief Takes over the states the frame left them in.
    static void endScreenSpace(ScreenSpace& screen, const RenderGraph& graph);

    /// @brief Makes the fog's pipelines, if the shader was given.
    [[nodiscard]] Result<void> createFogPipelines();
    /// @brief Makes a view's fog buffers and, with a grid, its textures; releases them without.
    /// @return False when out of GPU memory: the frame then has no fog.
    [[nodiscard]] bool ensureFog(Rhi::IRhiDevice& device, View& view, bool grid, std::uint32_t width);
    /// @brief Destroys a view's fog textures and buffers.
    static void destroyFog(Rhi::IRhiDevice& device, Fog& fog);
    /// @brief Adds the passes that light the fog and put it over the picture, after everything opaque and the sky, and
    ///        tells the view's shaders where to find it for what's drawn later. Nothing if fog is off.
    /// @param push    The view's push constants: its frame and instance buffers.
    /// @param reads   What shading reads: shadow maps, light tiles, probes.
    void addFogPasses(View& view, RenderGraph& graph, std::uint32_t frameSlot, Rhi::TextureHandle color,
                      GraphResource colorResource, Rhi::TextureHandle depth, const Shader::PushConstants& push,
                      std::vector<GraphAccess> reads);
    /// @brief Lets a pass that's added later read the frame's fog.
    static void addFogReads(const View& view, std::vector<GraphAccess>& accesses);
    /// @brief Takes over the states the frame left the fog's textures in, and keeps this frame's for the next.
    static void endFog(Fog& fog, const RenderGraph& graph);

    /// @brief Makes the pipelines glass is drawn with.
    [[nodiscard]] Result<void> createGlassPipelines();
    /// @brief Builds the pipelines that average multi-sampled targets (GpuSceneDesc::resolveShader).
    [[nodiscard]] Result<void> createResolvePipelines();
    /// @brief Decides how many samples a view draws with this frame (Multisampled::frame), and makes the targets and
    ///        pipelines for it; 1 if they can't be made.
    void beginSamples(Rhi::IRhiDevice& device, View& view, Rhi::TextureHandle color, bool possible);
    /// @brief Releases a view's multi-sampled targets.
    static void destroySamples(Rhi::IRhiDevice& device, Multisampled& samples);
    /// @brief Adds the pass that averages the samples drawn so far into the view's colour.
    void addColorResolvePass(View& view, RenderGraph& graph, Rhi::TextureHandle color, GraphResource colorResource);
    /// @brief Adds the pass that writes the farthest of each pixel's depths into the view's depth, for everything that
    ///        reads or tests one depth per pixel.
    void addDepthResolvePass(View& view, RenderGraph& graph, Rhi::TextureHandle depth);
    /// @brief Releases a view's picture behind glass.
    static void destroyGlass(Rhi::IRhiDevice& device, Glass& glass);
    /// @brief Adds the pass that copies the picture drawn so far, and tells the view's shaders where it is; nothing if
    ///        it can't be made, and glass then shows the surroundings.
    void addPictureBehindPass(View& view, RenderGraph& graph, std::uint32_t frameSlot, Rhi::TextureHandle color,
                              GraphResource colorResource, Rhi::TextureHandle depth);
    /// @brief The view's blended and glass instances of this frame, farthest first.
    [[nodiscard]] std::vector<BlendDraw> blendDraws(const View& view) const;

    /// @brief Makes the light probes' pipelines, if the shader was given and the GPU can run them.
    [[nodiscard]] Result<void> createProbePipelines();
    /// @brief Whether this frame's surfaces are lit by probes: supported, wanted, and something to trace against.
    [[nodiscard]] bool probesWanted() const;
    /// @brief Makes a view's probe textures and buffers, if they aren't already.
    /// @return False when out of GPU memory.
    [[nodiscard]] bool ensureProbes(Rhi::IRhiDevice& device, Probes& probes);
    /// @brief Destroys them and forgets what they held.
    static void destroyProbes(Rhi::IRhiDevice& device, Probes& probes);
    /// @brief Destroys a view's voxels and forgets which levels were made.
    static void destroyVoxels(Rhi::IRhiDevice& device, Probes& probes);
    /// @brief Moves the grids along with the camera, picks the lamps whose light bounces, and writes the view's
    ///        ProbeConstants; sets `constants.probes`.
    void writeProbes(View& view, std::uint32_t frameSlot, Shader::FrameConstants& constants);

    /// @brief Notes that the light may have changed in a box, so the probes around it start over (ProbeChange).
    /// @param box     Where, in the instances' space.
    /// @param restart For how many updates the probes there take in new light quickly.
    /// @param geometry Whether surfaces changed there too, so the voxels there are made again.
    void noteProbeChange(const Math::Aabb& box, float restart, bool geometry = false);

    /// @brief Picks the voxel level to make this frame, if any, and fills in the voxel fields of a view's
    ///        ProbeConstants; writes the build's constants and triangle list.
    void planVoxels(View& view, std::uint32_t frameSlot, Shader::ProbeConstants& out);
    /// @brief Adds the passes that make the level planVoxels() picked: clear, voxelize, then distances.
    void addVoxelPasses(View& view, RenderGraph& graph, std::uint32_t frameSlot);

    /// @brief Notes that an instance came, went or changed (noteProbeChange()): around it, or everywhere for one that
    ///        glows, whose light reaches far.
    /// @param desc The instance as it was or is.
    void noteInstanceChange(const InstanceDesc& desc);

    /// @brief Notes changes of the sun, the sky, the lamps and the materials since the last call (noteProbeChange()).
    void noteLightingChanges();

    /// @brief The lights a view draws with, which LightGrid::sources counts in: setLights()' and the suns that are
    ///        lamps to it.
    /// @param view The view.
    /// @return The lights, until the next setView() or setLights().
    [[nodiscard]] std::span<const LightDesc> lightsOf(const View& view) const
    {
        return view.suns.lamps.empty() ? m_lights : view.lights;
    }

    /// @brief The box an instance takes up, in the instances' space.
    /// @param desc The instance.
    /// @return Its mesh's box after its transform; an empty box at the origin for a mesh that doesn't exist.
    [[nodiscard]] Math::Aabb instanceBox(const InstanceDesc& desc) const;
    /// @brief Adds the passes that trace the probes' rays and store their light, before anything that shades.
    void addProbePasses(View& view, RenderGraph& graph, std::uint32_t frameSlot);
    /// @brief Adds what a pass that shades reads of the probes.
    static void addProbeReads(const View& view, std::vector<GraphAccess>& accesses);
    /// @brief Takes over the states the frame left a view's probes in.
    static void endProbes(Probes& probes, const RenderGraph& graph);

    /// @brief Records filling one square of an atlas: with the same square of the map at heap index `source`, or with
    ///        nothing in the way (0). `clear`: the whole atlas is cleared first.
    void fillLightShadow(Rhi::IRhiCommandList& list, Rhi::TextureHandle target, const ShadowTile& tile,
                         std::uint32_t source, bool clear) const;
    /// @brief Records one set of casters into one square: cull against the map's frustum, then draw.
    void recordLightShadow(const View& view, Rhi::IRhiCommandList& list, const LightShadowDraw& draw, bool movables,
                           std::uint32_t cullIndex, const Shader::PushConstants& push) const;
    /// @brief A fingerprint of the casters a map sees: its light's reach and its frustum.
    /// @return 0 for none.
    [[nodiscard]] static std::uint64_t castersSeen(std::span<const ShadowCaster> casters, const Math::Sphere& reach,
                                                   const Math::Frustum& frustum);

    /// @brief The view with that id. @pre It exists (asserted).
    [[nodiscard]] View& view(ViewId id);
    /// @brief The view with that id. @pre It exists (asserted).
    [[nodiscard]] const View& view(ViewId id) const;

    /// @brief Creates the buffers every view shares (not the meshes').
    /// @param device The device to create them on.
    /// @return The first error; what was made is destroyed by destroyBuffers().
    [[nodiscard]] Result<void> createBuffers(Rhi::IRhiDevice& device);
    /// @brief Creates a view's buffers (its textures come with its first frame).
    /// @return The first error; what was made is destroyed by destroyViewBuffers().
    [[nodiscard]] Result<void> createViewBuffers(Rhi::IRhiDevice& device, View& view);
    /// @brief Destroys a view's buffers and textures, and forgets their handles and states.
    void destroyViewBuffers(Rhi::IRhiDevice& device, View& view);

    /// @brief Writes one slot's record and marks it for upload; works out its flags (mirrored, movable).
    void storeInstance(std::uint32_t slot, const InstanceDesc& desc);
    /// @brief After a change of instances or meshes (at the next setView()): the blended list, the casters' bounds, the
    ///        static fingerprint (a changed static caster marks every view's cached shadow maps stale) and the meshlet
    ///        path's needs.
    void refreshDerived();

    /// Slots passes go through: the instances', then the swarms'.
    [[nodiscard]] std::uint32_t slotCount() const
    {
        return std::max(static_cast<std::uint32_t>(m_instances.size()), m_swarmEnd);
    }

    /// Whether there's anything to draw.
    [[nodiscard]] bool hasInstances() const
    {
        return m_liveInstances > 0 || m_swarmEnd > 0;
    }

    void addSwarmPass(RenderGraph& graph, std::uint32_t frameSlot);
    void addDerivedSwarms(std::optional<Math::Aabb>& bounds, std::uint64_t& taskItems);
    /// @brief Notes an opaque instance as a caster for the point and spot lights' shadow maps.
    void addShadowCaster(std::uint32_t slot, const InstanceDesc& instance);
    /// @brief Adds the passes every view shares, once per frame: new textures copied, changed instances uploaded and
    ///        scattered into place.
    void addSharedPasses(RenderGraph& graph, std::uint32_t frameSlot);
    /// @brief Makes the per-frame-slot upload buffer big enough for `records` InstanceUpdates.
    /// @return False if it couldn't be made (the uploads wait for the next frame).
    bool ensureUpdateBuffer(Rhi::IRhiDevice& device, std::uint32_t frameSlot, std::uint32_t records);
    /// @brief Makes a view's TaskItem lists big enough for the instances' meshlets.
    /// @return False if they couldn't be made (the view draws through the indirect path).
    bool ensureTaskBuffer(Rhi::IRhiDevice& device, View& view);

    /// @brief Whether the sun's shadow can be drawn (enabled, its pipelines built, instances to cast).
    [[nodiscard]] bool shadowsReady() const;
    /// @brief Makes each cascade's two maps at the settings' resolution, if they aren't already.
    /// @return False if a texture couldn't be made (the frame then has no shadows).
    bool ensureShadowMaps(Rhi::IRhiDevice& device, View& view);
    /// @brief Fits the view's cascades to its camera and writes the shadow constants, the casters' frame constants and
    ///        cull records for this frame slot; sets `constants.shadowBuffer`.
    void writeShadows(View& view, std::uint32_t frameSlot, const Math::Vec3& sunDirection,
                      Shader::FrameConstants& constants);
    /// @brief The cull record of one set of casters in one shadow map.
    /// @param view      Whose lists they're culled into.
    /// @param constants Its frame constants (the materials).
    /// @param frustum   What the map sees.
    /// @param relative  (World - `eye`) → the map's clip space.
    /// @param eye       The light, or the camera for the sun's.
    /// @param texels    The map's height.
    /// @param movable   The movable casters, or the static ones.
    /// @return The record, for csCull.
    [[nodiscard]] Shader::CullConstants casterCull(const View& view, const Shader::FrameConstants& constants,
                                                   const Math::Frustum& frustum, const Math::Mat4& relative,
                                                   const Math::Vec3& eye, float texels, bool movable) const;
    /// @brief Fills in how far a simpler mesh may stray (CullConstants::levelError and levelOrigin).
    /// @param cull     [in,out] The record.
    /// @param relative (World - `eye`) → clip space.
    /// @param eye      The point the projection starts from; any for a parallel one.
    /// @param height   The target's height in pixels.
    /// @param pixels   How many pixels are allowed; 0 for full meshes only.
    static void allowLevels(Shader::CullConstants& cull, const Math::Mat4& relative, const Math::Vec3& eye,
                            float height, float pixels);
    /// @brief Adds, per cascade, the static casters (if its cache is stale), the copy and the movable casters.
    void addShadowPasses(View& view, RenderGraph& graph, std::uint32_t frameSlot, const Shader::PushConstants& push);
    /// @brief The accesses every pass that reads instances needs: both instance buffers.
    [[nodiscard]] std::vector<GraphAccess> instanceReads() const;

    /// @brief Makes a view's G-buffer at a colour target's size, if it isn't already.
    /// @param device The device.
    /// @param view   The view.
    /// @param color  The scene's colour target; the G-buffer matches its size.
    /// @return False if a texture couldn't be made (the frame then draws forward).
    bool ensureGBuffer(Rhi::IRhiDevice& device, View& view, Rhi::TextureHandle color);

    /// @brief Destroys every buffer, the meshes' and the views' too, and forgets their handles.
    /// @param device The device they were made on.
    void destroyBuffers(Rhi::IRhiDevice& device);

    /// @brief Makes every buffer again on a new device, from the CPU copies; every instance is uploaded again.
    /// @param device The new device.
    /// @return The first error.
    [[nodiscard]] Result<void> restoreBuffers(Rhi::IRhiDevice& device);

    /// @brief Creates a texture and its staging buffer, to be copied by the next frame.
    /// @param device The device.
    /// @param index  Its place in m_textures.
    /// @return An error from creating them.
    [[nodiscard]] Result<void> createTexture(Rhi::IRhiDevice& device, std::uint32_t index);

    /// @brief Writes a material's record, with the current heap index of its texture.
    /// @param device The device.
    /// @param index  Its place in the material buffer.
    void writeMaterial(Rhi::IRhiDevice& device, std::uint32_t index);

    /// @brief The mesh whose triangles a mesh draws: itself, or a deformed copy's source.
    [[nodiscard]] const MeshData& drawnMesh(std::uint32_t mesh) const
    {
        const auto deformed = m_deformed.find(mesh);
        return m_meshes[deformed == m_deformed.end() ? mesh : deformed->second.source];
    }

    /// @brief Works out what a mesh that can bend needs (all but its heap indices).
    static DeformSource makeDeformSource(const MeshData& mesh);

    /// @brief Makes a deformed copy's vertex buffer and record on a device. Its source must be there already.
    [[nodiscard]] Result<void> uploadDeformed(Rhi::IRhiDevice& device, std::uint32_t mesh, Deformed& deformed);

    /// @brief Adds the pass that bends every mesh whose pose changed.
    void addDeformPass(RenderGraph& graph, std::uint32_t frameSlot);

    /// @brief Whether something traces rays through the scene's acceleration structure this frame.
    [[nodiscard]] bool rayStructuresWanted() const;

    /// @brief Writes a mesh's record where shaders read it.
    void writeMeshDraw(Rhi::IRhiDevice& device, std::uint32_t mesh, const Shader::MeshDraw& draw);

    /// @brief Uploads one mesh and writes its record.
    /// @param device The device.
    /// @param mesh   The mesh, with its meshlets.
    /// @param index  Its place in the mesh buffer.
    /// @return An error from creating its buffers.
    [[nodiscard]] Result<void> uploadMesh(Rhi::IRhiDevice& device, const MeshData& mesh, std::uint32_t index);

    /// @brief Adds the meshlet path's mesh pipelines for a variant.
    /// @param options The variant and states.
    /// @param out     [in,out] Gets the pipelines, and `hasMeshLists`.
    /// @return An error from building one.
    [[nodiscard]] Result<void> addMeshPipelines(const DrawPipelineOptions& options, DrawPipelines& out);

    /// @brief Records the draws of some lists, inside beginRendering(): one mesh dispatch per list on the meshlet
    ///        path (`pipelines.hasMeshLists`, from the view's task arguments), one indirect draw call per list from
    ///        `draws` and `counts` on the other. `record` (MEOW2_CULL_RECORD_*) says which culling filled them.
    void recordLists(const View& view, Rhi::IRhiCommandList& list, const DrawPipelines& pipelines,
                     const Shader::PushConstants& push, Rhi::BufferHandle draws, Rhi::BufferHandle counts,
                     DrawListRange lists, std::uint32_t record = MEOW2_CULL_RECORD_FIRST) const;

    /// @brief Makes occlusion culling's buffers, if they aren't already there for this depth target.
    /// @return False when there's no memory or shaders can't read the depth (the frame then draws without).
    [[nodiscard]] bool ensureOcclusion(Rhi::IRhiDevice& device, Occlusion& occlusion, Rhi::TextureHandle depth);
    /// @brief Destroys them; the mode stays.
    static void destroyOcclusion(Rhi::IRhiDevice& device, Occlusion& occlusion);
    /// @brief Decides whether the frame culls by occlusion, and writes the camera's cull records either way.
    void beginOcclusion(View& view, RenderGraph& graph, std::uint32_t frameSlot, Rhi::TextureHandle depth);
    /// @brief Takes over the states the frame left its buffers in, and remembers the camera the pyramid shows.
    static void endOcclusion(View& view, const RenderGraph& graph);
    /// @brief Adds the passes that fill the view's lists from one of its cull records (MEOW2_CULL_RECORD_*).
    void addCullPasses(View& view, RenderGraph& graph, std::uint32_t frameSlot, std::uint32_t record, bool debug);
    /// @brief Adds the pass that builds the depth pyramid from what's drawn so far.
    void addPyramidPass(View& view, RenderGraph& graph, Rhi::TextureHandle depth);

    /// @brief Copies the meshlet counts read back for a frame slot into the view's stats, if that slot's frame used
    ///        the meshlet path. The GPU has finished the slot's last frame when it's being recorded again.
    void readMeshletStats(Rhi::IRhiDevice& device, View& view, std::uint32_t frameSlot);

    RenderDevice& m_device;
    PipelineLibrary& m_pipelines;
    GpuSceneDesc m_desc;
    std::optional<PipelineId> m_cullPipeline;
    std::optional<PipelineId> m_taskArgsPipeline;   ///< csTaskArgs; only with mesh shaders.
    std::optional<PipelineId> m_pyramidPipeline;    ///< DepthPyramid.hlsl; only with GpuSceneDesc::occlusionShader.
    std::optional<PipelineId> m_scatterPipeline;    ///< csScatter.
    std::optional<PipelineId> m_cullLightsPipeline; ///< csCullLights.
    std::array<std::optional<PipelineId>, MEOW2_DRAW_LIST_COUNT> m_drawPipelines{}; ///< One per draw list.
    std::optional<PipelineId> m_blendPipeline;
    std::array<std::optional<PipelineId>, MEOW2_DRAW_LIST_COUNT>
        m_meshPipelines{};                      ///< Meshlet path; mesh shaders only.
    bool m_meshletsWanted = true;               ///< setMeshlets().
    std::uint32_t m_taskItemsNeeded = 1;        ///< TaskItems a list must have room for: every opaque slot's meshlets.
    MeshletStats m_meshletTotals{};             ///< Meshlets and triangles of every opaque instance.
    std::optional<DrawPipelines> m_override;    ///< Used instead of the pipelines above when set.
    std::vector<std::unique_ptr<View>> m_views; ///< By ViewId; null for a removed view. [0] is the main view.

    // Instances: the CPU's copy of every slot, and the GPU's two buffers, written only by csScatter.
    std::vector<InstanceRecord> m_instances; ///< One per slot up to the highest used; free ones are FREE.
    std::vector<std::uint32_t> m_dirty;      ///< Slots to upload at the next frame (each once).
    /// Free slots below the last one in use, lowest on top (addInstance() takes the lowest); may hold stale entries.
    std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> m_freeSlots;
    std::uint32_t m_liveInstances = 0;    ///< Slots in use.
    std::uint32_t m_lastUploads = 0;      ///< instanceUploads().
    bool m_derivedStale = true;           ///< refreshDerived() must run before the next view.
    std::uint64_t m_materialRevision = 0; ///< Counts setMaterial() calls; part of the static shadow fingerprint.
    Rhi::BufferHandle m_transformBuffer;  ///< InstanceTransform per slot; GPU only.
    Rhi::BufferHandle m_infoBuffer;       ///< InstanceInfo per slot; GPU only.
    Rhi::ResourceState m_transformState = Rhi::ResourceState::Undefined;
    Rhi::ResourceState m_infoState = Rhi::ResourceState::Undefined;
    GraphResource m_transformResource; ///< This frame's, imported by the first addPasses().
    GraphResource m_infoResource;
    /// @brief A swarm and its slots. Plain data.
    struct Swarm
    {
        SwarmDesc desc;          ///< As given.
        std::uint32_t first = 0; ///< Its first slot.
        std::size_t index = 0;   ///< In setSwarms()'s span.
    };
    std::vector<Swarm> m_swarms;                ///< setSwarms().
    std::uint32_t m_swarmBase = 0;              ///< First slot of the first one; above m_instances with room to grow.
    std::uint32_t m_swarmEnd = 0;               ///< One past the last one's last slot; 0 without swarms.
    std::uint64_t m_swarmFrame = 0;             ///< Counts setSwarms() calls with any: their shadows change each time.
    bool m_swarmsMoved = true;                  ///< The slots held something else last frame.
    bool m_swarmWarned = false;                 ///< One was left out; logged once.
    const ComputePass* m_swarmSource = nullptr; ///< setSwarmSource().
    std::optional<PipelineId> m_swarmPipeline;  ///< csPlaceSwarm.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_swarmBuffers{}; ///< SwarmPlacements, per frame slot.

    bool m_sharedPassesAdded = false; ///< addSharedPasses() ran for the frame being built.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_updateBuffers{}; ///< InstanceUpdates, per frame slot.
    std::array<std::uint32_t, Rhi::c_maxFramesInFlight> m_updateCapacity{};    ///< Records each has room for.

    Rhi::BufferHandle m_meshBuffer;
    std::vector<Rhi::BufferHandle> m_meshResources; ///< Vertex and index buffers.
    std::vector<MeshData> m_meshes;                 ///< CPU copies, for the next device; a deformed copy's has only its
                                                    ///< bounds (the unit cube).
    std::vector<Shader::MeshDraw> m_meshDraws;      ///< As in m_meshBuffer.
    std::unordered_map<std::uint32_t, DeformSource> m_deformSources; ///< By mesh; only those that can bend.
    std::map<std::uint32_t, Deformed> m_deformed; ///< By mesh; in order, so every run records the same commands.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_deformInputs{}; ///< csDeform's input, per frame slot.
    std::array<std::uint64_t, Rhi::c_maxFramesInFlight> m_deformCapacity{};   ///< Bytes each has room for.
    std::optional<PipelineId> m_deformPipeline;                               ///< csDeform.
    std::uint32_t m_poseVersions = 0;                                         ///< The last DeformedPose::version.
    std::uint32_t m_lastDeformed = 0;                                         ///< deformedLastFrame().

    /// @brief A texture, its levels kept for the next device, and its upload until the GPU has done it.
    struct TextureRecord
    {
        Assets::CookedTexture cooked{}; ///< CPU copy of every level, full size first.
        std::string name{};             ///< For debugging tools.
        Rhi::TextureHandle texture{};   ///< On the current device.
        Rhi::BufferHandle staging{};    ///< Holds the pixels until the copy is recorded; unset after.
    };
    std::vector<TextureRecord> m_textures;
    std::vector<std::uint32_t> m_pendingTextures;  ///< Textures whose copy the next frame records.
    std::vector<Rhi::BufferHandle> m_spentStaging; ///< Staging buffers to destroy once their copies are recorded.
    std::vector<MaterialDesc> m_materials;         ///< CPU copies, for the next device.

    /// @brief A sampler and how to make it again.
    struct SamplerRecord
    {
        Rhi::SamplerDesc desc{};      ///< How it samples.
        Rhi::SamplerHandle sampler{}; ///< On the current device.
    };
    std::vector<SamplerRecord> m_samplers;
    std::vector<std::uint32_t> m_blended; ///< Slots with blended materials, drawn sorted.
    SceneLighting m_lighting{};

    /// @brief Where the scene changed, for the probes: each view takes the records newer than it has seen.
    struct ProbeChangeRecord
    {
        std::uint64_t serial = 0; ///< Counts up from 1.
        Math::Aabb box{};         ///< Where; ignored when everywhere.
        float restart = 0.0F;     ///< ProbeChange::high.w.
        bool everywhere = false;  ///< The sun, the sky, a material or something glowing: every probe.
        bool geometry = false;    ///< Surfaces changed in `box`: the voxel levels it touches are made again.
    };
    std::vector<ProbeChangeRecord> m_probeChanges;   ///< Not yet taken by every view that has probes.
    std::uint64_t m_probeChangeSerial = 0;           ///< The newest record's serial.
    SceneLighting m_probeLighting{};                 ///< The light as of the last change noted.
    const SkyAtmosphere* m_probeSky = nullptr;       ///< Ditto, the sky.
    std::vector<LightDesc> m_probeLamps;             ///< Ditto, the lamps.
    std::uint64_t m_probeMaterials = 0;              ///< Ditto, m_materialRevision.
    float m_probeStrength = 1.0F;                    ///< Ditto, m_bounceStrength.
    std::vector<LightDesc> m_lights;                 ///< setLights().
    const SkyAtmosphere* m_sky = nullptr;            ///< Optional: lights the scene and is drawn behind it.
    NebulaPass* m_nebulas = nullptr;                 ///< setNebulas().
    bool m_skyPass = true;                           ///< Whether the sky's pass is added (setSkyPass()).
    bool m_deferred = false;                         ///< setDeferred().
    std::optional<DrawPipelines> m_gBufferPipelines; ///< GBUFFER = 1, into the G-buffer's formats.
    std::optional<DrawPipelines> m_coatedPipelines;  ///< Forward shading at the G-buffer's depth, for coated materials.
    std::optional<PipelineId> m_lightingPipeline;    ///< Deferred.hlsl's psLighting.
    Rhi::BufferHandle m_materialBuffer;
    SunShadowSettings m_shadowSettings{};
    std::optional<DrawPipelines> m_shadowPipelines; ///< Depth only, psShadow; the indirect path.
    std::optional<PipelineId> m_copyDepthPipeline;  ///< Shadows.hlsl's psCopyDepth.
    std::uint64_t m_staticHash = 0;                 ///< Of the static instances, to see when they change.
    std::uint64_t m_movableHash = 0;                ///< Of the movable ones; kept only while a light casts shadows.
    std::vector<ShadowCaster> m_staticCasters;      ///< Likewise kept only then.
    std::vector<ShadowCaster> m_movableCasters;     ///< Likewise.
    bool m_lightShadowsWanted = true;               ///< setLightShadows().
    bool m_lightsCast = false;                      ///< Whether one of m_lights casts shadows.
    Rhi::SamplerHandle m_shadowSampler;             ///< Nearest, clamped: gathers texels of the shadow maps.

    /// @brief RayShadows.hlsl's pipelines.
    struct RayPipelines
    {
        PipelineId instances;              ///< csInstances.
        PipelineId trace;                  ///< csTrace.
        PipelineId classify;               ///< csClassify.
        std::array<PipelineId, 3> filters; ///< csFilter0..2.
        PipelineId keepDepth;              ///< csKeepDepth.
    };
    /// @brief Probes.hlsl's pipelines.
    struct ProbePipelines
    {
        std::optional<PipelineId> trace;  ///< csTrace with ray queries; only on GPUs that have them.
        std::optional<PipelineId> update; ///< csUpdate with ray queries; ditto.
        PipelineId voxelTrace;            ///< csTrace through the voxels (SOFTWARE_TRACE 1).
        PipelineId voxelUpdate;           ///< csUpdate through the voxels.
        PipelineId blendLight;            ///< csBlendLight.
        PipelineId blendDistance;         ///< csBlendDistance.
        PipelineId voxelClear;            ///< csVoxelClear.
        PipelineId voxelize;              ///< csVoxelize.
        PipelineId voxelDistance;         ///< csVoxelDistance.
        PipelineId show;                  ///< vsProbe and psProbe: the debug view.
    };
    /// @brief ScreenSpace.hlsl's pipelines.
    struct ScreenSpacePipelines
    {
        PipelineId occlusion;              ///< csOcclusion.
        PipelineId smoothOcclusion;        ///< csSmoothOcclusion.
        std::optional<PipelineId> nearest; ///< csNearestDepth; this and the next ones with storage reads only.
        std::optional<PipelineId> reflect; ///< csReflect.
        std::optional<PipelineId> shrink;  ///< csShrinkReflections.
        std::optional<PipelineId> blur;    ///< csBlurReflections.
        std::optional<PipelineId> keep;    ///< csKeepPicture.
        std::optional<PipelineId> behind;  ///< csPictureBehind; ditto.
    };
    /// @brief Fog.hlsl's pipelines.
    struct FogPipelines
    {
        PipelineId scatter;        ///< csScatter.
        PipelineId integrate;      ///< csIntegrate.
        PipelineId apply;          ///< vsFullscreen and psFog.
        PipelineId applyPerSample; ///< The same into a multi-sampled picture.
    };
    /// @brief The passes that average multi-sampled targets.
    struct ResolvePipelines
    {
        PipelineId color; ///< psResolveColor.
        PipelineId depth; ///< psResolveDepth.
    };
    std::optional<ResolvePipelines> m_resolvePipelines;         ///< Only with GpuSceneDesc::resolveShader.
    std::string m_samplesError;                                 ///< samplesError().
    std::optional<FogPipelines> m_fogPipelines;                 ///< Only with GpuSceneDesc::fogShader.
    FogSettings m_fogSettings{};                                ///< setFog().
    std::optional<ScreenSpacePipelines> m_screenSpacePipelines; ///< Only with GpuSceneDesc::screenSpaceShader.
    ScreenSpaceSettings m_screenSpaceSettings{};                ///< setScreenSpace().
    Rhi::SamplerHandle m_screenSampler;                         ///< Linear, clamped.
    bool m_bouncedLightWanted = false;                          ///< setBouncedLight().
    float m_bounceStrength = 1.0F;                              ///< Ditto.
    BouncedLightSettings m_bounceSettings{};                    ///< setBouncedLightSettings().
    std::optional<ProbePipelines> m_probePipelines;             ///< Only with ray queries and storage reads.
    Rhi::SamplerHandle m_probeSampler;                          ///< Linear, clamped.
    bool m_rayShadowsWanted = false;                            ///< setRayShadows().
    std::optional<RayPipelines> m_rayPipelines;                 ///< Only with ray queries.
    std::vector<RayMesh> m_rayMeshes;                           ///< By mesh.
    std::vector<Rhi::BufferHandle> m_indexBuffers;              ///< Each mesh's, owned by m_meshResources.
    Rhi::AccelerationStructureHandle m_rayScene;                ///< Every instance.
    TrackedBuffer m_raySceneBuffer{};                           ///< The memory it's in; owned by the structure.
    TrackedBuffer m_rayInstances{};                             ///< The RayInstance records it's built from.
    std::uint32_t m_rayCapacity = 0;                            ///< Instances both have room for.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_rayInputs{};    ///< RayInstanceInputs.
    std::array<Rhi::BufferHandle, Rhi::c_maxFramesInFlight> m_rayAddresses{}; ///< Each mesh's structure address.
    Rhi::SamplerHandle m_raySampler;                ///< Linear, clamped: reads the denoiser's history.
    std::uint64_t m_rayMaterials = 0;               ///< m_materialRevision when the scene's structure was last built.
    std::size_t m_rayMaterialCount = 0;             ///< Materials then.
    bool m_raySceneStale = true;                    ///< It must be built again.
    bool m_raySceneReady = false;                   ///< This frame may trace against it.
    bool m_raySceneAdded = false;                   ///< This frame's graph has its passes.
    Math::Sphere m_casters{};                       ///< Around every instance.
    std::optional<GlassPipelines> m_glassPipelines; ///< Set by create().
    bool m_hasGlass = false;                        ///< Whether any instance is glass.
    bool m_hasCoated = false;                       ///< Whether any opaque instance has a coated material.
    bool m_hasMovable = false;                      ///< Whether any instance is MEOW2_INSTANCE_MOVABLE.
    DeviceUser m_deviceUser;                        ///< Last: stops its callbacks before the members they use go away.
};
} // namespace Meow2::Renderer
