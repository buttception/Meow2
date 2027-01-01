// Structs shared by HLSL and C++ (techstack.md §11). One definition, compiled by both languages: C++ includes this file
// through <Meow2/Graphics/Shader/BindlessLayout.h>, which supplies the types below and checks the sizes.
//
// Rules, so both sides lay a struct out the same way:
// - only uint, float4, and matrices through MEOW2_MATRIX: DXC reads a float4x4 from a raw buffer by column whatever -Zpr
//   and row_major say, so matrices are stored as four rows and rebuilt with MEOW2_ROWS, the same on every backend;
// - no float3 or float2: HLSL packs them differently from C++;
// - pad by hand to a multiple of 16 bytes.
#ifndef MEOW2_SHARED_HLSLI
#define MEOW2_SHARED_HLSLI

#ifndef MEOW2_MATRIX
/// A matrix, stored as four rows. C++ sees one Mat4 (BindlessLayout.h defines this macro first).
#define MEOW2_MATRIX(name) float4 name##Row0; float4 name##Row1; float4 name##Row2; float4 name##Row3
/// Rebuilds a matrix stored with MEOW2_MATRIX.
#define MEOW2_ROWS(owner, name) float4x4(owner.name##Row0, owner.name##Row1, owner.name##Row2, owner.name##Row3)
#endif

/// The only per-draw binding in the engine: indices into the global descriptor heap, in 16 bytes of push constants.
struct PushConstants
{
    uint frameBuffer;    ///< Low 16 bits: heap index of a ByteAddressBuffer of FrameConstants (the heap has 2^16
                         ///< slots); next 15: which one in it, 0 but for the local lights' shadow casters; the
                         ///< highest: MEOW2_COATED_PASS.
    uint instanceBuffer; ///< Heap index of a ByteAddressBuffer holding the InstanceData array.
    uint instance;       ///< Index of the instance in that array.
    uint userData;       ///< One free value for the pass.
};

/// What every shader of a view needs, once per frame.
struct FrameConstants
{
    MEOW2_MATRIX(view);           ///< World (camera-relative) → view space.
    MEOW2_MATRIX(projection);     ///< View → clip space, reversed Z.
    MEOW2_MATRIX(viewProjection); ///< view × projection.
    float4 cameraPosition;   ///< xyz: the camera in the instances' space (0 when they're camera relative); w: heap
                             ///< index (a whole number) of the FogConstants, set by GpuScene::addPasses(); 0: no fog.
    float4 viewport;         ///< xy: size in pixels; zw: 1 / size.
    uint materialBuffer;     ///< Heap index of the MaterialData array; set by GpuScene.
    uint materialCount;      ///< Materials in it. An instance with a higher index gets a colour from its index.
    uint debugView;          ///< MEOW2_DEBUG_VIEW_*: what the DEBUG_VIEW = VIEW variant shows; ignored by the others.
    uint taskBuffer;         ///< Heap index of the TaskItem lists (meshlet path): one per MEOW2_DRAW_LIST_*, taskCapacity
                             ///< each; set by GpuScene.
    float4 sunDirection;     ///< xyz: unit direction towards the sun; w: its intensity.
    float4 sunColor;         ///< rgb: the sun's linear colour; w: exposure (scales the final colour).
    float4 skyColor;         ///< rgb: ambient light from above, without a sky; w: heap index (a whole number) of
                             ///< the picture behind glass, set by GpuScene::addPasses(); 0: none.
    float4 groundColor;      ///< rgb: ambient light from below, without a sky; w: the camera's altitude in km.
    uint environmentMap;     ///< Heap index of the sky's prefiltered octahedral environment map; 0 without a sky.
    uint environmentLevels;  ///< Its mip levels: level i is prefiltered for roughness i / (levels - 1).
    uint irradianceBuffer;   ///< Heap index of the sky's diffuse light: 9 float4 spherical-harmonic coefficients.
    uint transmittanceLut;   ///< Heap index of the atmosphere's transmittance LUT, for the sun's colour.
    uint environmentSampler; ///< Sampler heap index: linear, clamped, mipmapped.
    uint taskCounts;         ///< Writable heap index of the meshlet path's counters (MEOW2_TASK_COUNT_*).
    uint taskCapacity;       ///< TaskItems each list has room for.
    uint cullBuffer;         ///< Heap index of this frame's CullConstants: the task shader culls with its planes.
    MEOW2_MATRIX(inverseViewProjection); ///< Clip space → the instances' space: rebuilds positions from depth (deferred
                                         ///< lighting). Set by GpuScene::setView().
    uint shadowBuffer;       ///< Heap index of the sun's ShadowConstants; 0 without shadows. Set by GpuScene::setView().
    uint instanceInfoBuffer; ///< Heap index of the InstanceInfo array (GpuScene); set by GpuScene::setView().
    uint pickBuffer;         ///< Writable heap index of this frame's pick records (psPick); 0: no picking.
    uint pickPixel;          ///< The pixel picked: x in the low 16 bits, y in the high 16 (the view's scene texture).
    MEOW2_MATRIX(viewProjectionRelative); ///< Like viewProjection, for positions with cameraPosition already subtracted:
                                          ///< the GPU-driven path projects (world - camera), so the big numbers of a far
                                          ///< position never reach the projection. Set by GpuScene::setView().
    uint lightBuffer;    ///< Heap index of the LightData array, then the depth bins at MEOW2_LIGHT_BIN_OFFSET. The light
                         ///< fields are set by GpuScene::setView().
    uint lightCount;     ///< Point and spot lights in view; 0: the other light fields mean nothing.
    uint lightTiles;     ///< Heap index of the tiles' light masks: lightTileWords uints per tile, row after row.
    uint lightTilesWide; ///< Tiles per row.
    uint lightTileWords; ///< Uints per tile: a bit per light.
    float lightBinScale; ///< Depth bins per metre of view depth.
    uint lightShadows;   ///< Heap index of the local lights' shadows: a LightShadowHeader, then LightShadowFaces; 0: none.
    uint probes;         ///< Heap index of the view's ProbeConstants (bounced light); 0: none, the sky lights everything.
    MEOW2_MATRIX(previousViewProjectionRelative); ///< Last frame's viewProjectionRelative, for motion vectors (the
                                                  ///< G-buffer). Set by GpuScene::setView(); this frame's on the first.
    float4 previousCameraPosition; ///< xyz: last frame's cameraPosition; w: sampler heap index (a whole number) for
                                   ///< the picture behind glass: linear, clamped.
    float4 jitter; ///< xy: how far this frame's picture is shifted, in clip space, for temporal anti-aliasing: on top of
                   ///< the matrices given to GpuScene::setView(), and never in motion vectors; z: added to the mip level
                   ///< materials read their textures at; w: heap index of this frame's DeferredInputs, for the coated pass.
    uint nebulas; ///< Heap index of the depths the nebulas lie at (NebulaSeen.hlsli), set by GpuScene::addPasses(); 0:
                  ///< none in view.
    uint framePadding0; ///< Unused.
    uint framePadding1; ///< Unused.
    uint framePadding2; ///< Unused.
};

/// What TemporalAA.hlsl needs, once per view and frame.
struct TemporalConstants
{
    float4 renderSize; ///< The scene's size in pixels, then 1 / size.
    float4 outputSize; ///< The rebuilt picture's.
    MEOW2_MATRIX(reprojection); ///< This frame's clip space → last frame's, without the shifts.
    float2 jitter;       ///< This frame's shift in scene pixels, Y down.
    uint color;          ///< Heap index of the scene.
    uint depth;          ///< Its depth.
    uint drawnMotion;    ///< The G-buffer's motion vectors.
    uint motion;         ///< The complete ones, the sky's included.
    uint motionStorage;  ///< Writable heap index of the same.
    uint history;        ///< Last frame's picture; alpha: how many samples it's made of.
    uint historyStorage; ///< Writable: this frame's, for the next.
    uint output;         ///< Writable: the picture.
    uint linearSampler;  ///< Sampler heap index: linear, clamped.
    uint firstFrame;     ///< 1: there's no last frame.
};

/// What CameraEffects.hlsl's depth of field and motion blur need, once per view and frame.
struct CameraBlurConstants
{
    float4 size; ///< The picture's size in pixels, then 1 / size.
    MEOW2_MATRIX(reprojection); ///< This frame's clip space → last frame's, for what stands still.
    float4 focus;      ///< x: metres to what's in focus; y: how far around it is sharp too; z: the blur's radius
                       ///< infinitely far away, in pixels; w: the largest.
    float4 motionBlur; ///< x: how much of a frame's movement counts, to one side; y: the longest, in pixels; z: a tile's
                       ///< side in pixels; w: the camera's near plane.
    uint depth;         ///< Heap index of the scene's depth.
    uint motion;        ///< Its motion vectors; 0: none, only the camera's movement counts.
    uint linearSampler; ///< Sampler heap index: linear, clamped.
    uint front;         ///< The blur in front of the focus (csFocusCombine).
};

/// What CameraEffects.hlsl's csLook needs, once per view and frame.
struct LookConstants
{
    float4 size;       ///< The picture's size in pixels, then 1 / size.
    float4 balance;    ///< rgb: the white balance; w: contrast.
    float4 shadows;    ///< rgb: the dark colours' tint; w: saturation.
    float4 midtones;   ///< rgb: the middle ones'; w: vignette.
    float4 highlights; ///< rgb: the bright ones'; w: film grain.
    float4 lens;       ///< x: colour fringing, in picture sizes at the corners; y: the glow's strength; z: a grain's side
                       ///< in pixels; w: unused.
    uint glow;          ///< Heap index of the glow to add (Bloom); 0: none.
    uint linearSampler; ///< Sampler heap index: linear, clamped.
    uint seed;          ///< Another one each frame, so the grain moves.
    uint unused;        ///< Padding.
};

#define MEOW2_FOG_SLICES 64u ///< Slices of the fog's grid, from the camera to its far end.
#define MEOW2_FOG_TILES 8u   ///< They lie side by side in a texture, this many each way.

/// What Fog.hlsl and the surfaces drawn after it need, once per view and frame. A point of the grid, relative to the
/// camera: origin + originX * x + originY * y + (direction + directionX * x + directionY * y) * depth, with x and y in
/// clip space and the depth along the view. It holds for perspective and orthographic cameras.
struct FogConstants
{
    float4 origin;     ///< xyz: see above; w: the view depth the grid reaches, 0: there's no grid, only the formula.
    float4 originX;    ///< xyz.
    float4 originY;    ///< xyz.
    float4 direction;  ///< xyz.
    float4 directionX; ///< xyz.
    float4 directionY; ///< xyz.
    float4 color;      ///< rgb: how much of the light that hits it goes on; w: density per metre.
    float4 glow;       ///< rgb: its own light; w: anisotropy.
    float4 shape;      ///< x: the height it's that thick up to; y: how fast it thins out above; z: how much of it covers
                       ///< the sky; w: where in its cell this frame samples, 0..1.
    MEOW2_MATRIX(previous); ///< Relative to the last frame's camera → its clip space.
    float4 previousCamera;  ///< xyz: where it was, in the instances' space.
    float4 previousForward; ///< xyz: the way it looked.
    uint gridWidth;     ///< Cells across.
    uint gridHeight;    ///< Cells down.
    uint scattering;    ///< Heap index of this frame's cells.
    uint history;       ///< The last frame's; 0: none.
    uint integrated;    ///< The cells summed up from the camera.
    uint linearSampler; ///< Sampler heap index: linear, clamped.
    uint sceneDepth;    ///< The picture's depth buffer.
    uint padding;       ///< Unused.
};

/// Point and spot lights: each frame the CPU drops the ones out of view and sorts the rest by view depth, csCullLights
/// marks in every screen tile the lights that touch it (a bit each), and the CPU notes for every slice of view depth
/// (bin) the first and last light that reach into it. A pixel is lit by the lights in both its tile's bits and its bin's
/// range, the same whether it's shaded deferred, forward or blended.
#define MEOW2_MAX_LIGHTS 1024u       ///< Most lights in one view; the nearest are kept.
#define MEOW2_LIGHT_TILE_SIZE 16u    ///< A tile's width and height in pixels.
#define MEOW2_LIGHT_BINS 1024u       ///< Depth bins, equal slices from the camera to the farthest light's reach.
#define MEOW2_LIGHT_BIN_OFFSET 81920u ///< Where the bins start in the light buffer: after MEOW2_MAX_LIGHTS LightData.
#define MEOW2_LIGHT_FOG_OFFSET 86016u ///< Where each light's strength in fog (a float) starts: after the bins.
#define MEOW2_EXPOSURE_BINS 256 ///< Automatic exposure: counts in the luminance histogram (AutoExposure.hlsl).
#define MEOW2_LIGHT_BIN_EMPTY 0x0000FFFFu ///< A bin no light reaches: first (low 16 bits) after last (high 16).

/// One point or spot light of a view, in the light buffer.
struct LightData
{
    float4 position;  ///< xyz: where it is, in the instances' space; w: its range.
    float4 color;     ///< rgb: linear colour × intensity; w: the radius of the sphere at `bounds`.
    float4 direction; ///< xyz: a spot's unit axis (0 for a point light); w: cosine of its outer angle (-2: a point light).
    float4 bounds;    ///< xyz: centre of a sphere around what it lights, for culling; w: for a spot, 1 / (cosine of its
                      ///< inner angle - cosine of its outer angle).
    float4 shadow;    ///< x: index of its first LightShadowFace, -1 without a shadow; y: the radius of the lamp itself,
                      ///< which softens the shadow's edges (0: sharp); z: bit 0: 1 for a cube of six faces, 0 for a
                      ///< cone's one; the bits above: its slot among the ray-traced lights (RayShadowConstants), 0: not
                      ///< ray traced; w: the near plane of its maps.
};

/// The most shadow maps the local lights of one view have together (a point light has six).
#define MEOW2_MAX_SHADOW_FACES 256u

/// What the local lights' shadow maps share, at the start of the buffer at FrameConstants::lightShadows.
struct LightShadowHeader
{
    uint atlas;      ///< Heap index of the atlas: one depth texture with every map (reversed Z: depth = near / distance).
    uint samplerIndex; ///< Sampler heap index: nearest, clamped (for GatherRed).
    float texelSize; ///< 1 / the atlas's width in texels.
    uint padding0;   ///< Pads to 16 bytes.
};

/// One shadow map of a local light: a square of the atlas, and for a cone the axes it was drawn with. A cube's faces
/// are in the order +X, -X, +Y, -Y, +Z, -Z, with the axes lightShadowProject() knows.
struct LightShadowFace
{
    float4 tile;  ///< xy: the square's top left corner in texels; z: its size; w: the width of a texel one metre away.
    float4 right; ///< A cone's map: xyz: the axis across, divided by the tangent of its half angle.
    float4 up;    ///< Likewise up.
};

/// One drawn object as a plain 4 × 4 record: the RHI's bindless tests and the frame packet use it. GpuScene keeps its
/// instances in InstanceTransform and InstanceInfo instead.
struct InstanceData
{
    MEOW2_MATRIX(world); ///< Local → camera-relative world.
    uint material;    ///< Index of the material.
    uint mesh;        ///< Index of the mesh.
    uint flags;       ///< MEOW2_INSTANCE_* bits; set by GpuScene.
    uint padding0;    ///< Pads to 16 bytes.
};

/// Bits of InstanceData::flags.
#define MEOW2_INSTANCE_MIRRORED 1u ///< The world matrix has a negative determinant: the winding is reversed.
#define MEOW2_INSTANCE_MOVABLE 2u  ///< Moves at runtime (Renderer::MeshRenderer::movable): casts into the sun's shadow every
                                   ///< frame, not into its cached map of static casters.
#define MEOW2_INSTANCE_FREE 4u     ///< An empty slot of GpuScene's instance buffer: culling skips it.
#define MEOW2_INSTANCE_SELECTED 8u ///< Selected in the editor: drawn into the selection outline's mask.

/// Picking (psPick): a uint count at offset 0, then up to MEOW2_PICK_CAPACITY records of MEOW2_PICK_RECORD_BYTES
/// from MEOW2_PICK_HEADER_BYTES: (id, depth as float bits, squared distance in pixels from the picked pixel, sprite).
/// sprite is 0 for a mesh (id: a GpuScene instance slot); for a sprite (Sprites.hlsl) it's its draw index + 1 and id
/// is its entity, since sprites don't write depth and the one drawn later is the one on top.
#define MEOW2_PICK_CAPACITY 1024u    ///< Most records a pick keeps; fragments past it are dropped.
#define MEOW2_PICK_HEADER_BYTES 16u  ///< Where the records start: after the count, padded to 16 bytes.
#define MEOW2_PICK_RECORD_BYTES 16u  ///< One record: four uints.
#define MEOW2_PICK_RADIUS 2 ///< Pixels around the picked one that count, so thin things can be hit.

/// One GpuScene instance's placement, in a buffer only the GPU writes (csScatter). A 3 × 4 matrix: world.x is
/// dot(world0, float4(local, 1)), and so on, so world0..2 are the columns of the row-vector Mat4 (its three basis rows
/// and translation, transposed). The previous frame's sits beside it, for motion vectors later.
struct InstanceTransform
{
    float4 world0;    ///< Row 0 of the 3 × 4 local → world matrix.
    float4 world1;    ///< Row 1.
    float4 world2;    ///< Row 2.
    float4 previous0; ///< Row 0 of last frame's.
    float4 previous1; ///< Row 1.
    float4 previous2; ///< Row 2.
};

/// What a GpuScene instance draws, in a separate buffer: it rarely changes, so moving an object leaves it alone.
struct InstanceInfo
{
    uint material; ///< Index of the material.
    uint mesh;     ///< Index of the mesh.
    uint flags;    ///< MEOW2_INSTANCE_* bits.
    uint padding0; ///< Pads to 16 bytes.
};

/// One changed instance, uploaded by the CPU and copied into place by csScatter before culling.
struct InstanceUpdate
{
    uint slot;        ///< Its index in the instance buffers.
    uint material;    ///< InstanceInfo::material.
    uint mesh;        ///< InstanceInfo::mesh.
    uint flags;       ///< InstanceInfo::flags.
    float4 world0;    ///< InstanceTransform::world0.
    float4 world1;    ///< InstanceTransform::world1.
    float4 world2;    ///< InstanceTransform::world2.
    float4 previous0; ///< InstanceTransform::previous0.
    float4 previous1; ///< InstanceTransform::previous1.
    float4 previous2; ///< InstanceTransform::previous2.
};

/// Slots filled from a buffer of a project's own compute shader (csPlaceSwarm), one instance per element.
struct SwarmPlacement
{
    float4 local0;    ///< A mesh's X axis before an element turns, scales and moves it; w unused.
    float4 local1;    ///< Its Y axis.
    float4 local2;    ///< Its Z axis.
    uint source;      ///< The buffer's heap index; 0: the slots are freed.
    uint stride;      ///< Bytes per element; each starts with a position, a scale and a quaternion.
    uint count;       ///< Slots to fill.
    uint first;       ///< The first of them.
    uint material;    ///< InstanceInfo::material.
    uint mesh;        ///< InstanceInfo::mesh.
    uint flags;       ///< InstanceInfo::flags.
    uint reset;       ///< 1: what the slots held before was something else, so nothing has moved.
};

/// One indirect draw, written by culling. The four fields from vertexCount on are the layout VkDrawIndirectCommand and
/// D3D12_DRAW_ARGUMENTS require. `instance` comes first because D3D12's SV_InstanceID leaves out the draw's first
/// instance: the command signature writes it into PushConstants::instance before each draw (see indirectInstance()).
struct IndirectDraw
{
    uint instance;      ///< The instance's index, and above MEOW2_LEVEL_SHIFT its level of detail, for D3D12.
    uint vertexCount;   ///< Vertices.
    uint instanceCount; ///< Instances; 1.
    uint firstVertex;   ///< 0: D3D12's SV_VertexID leaves it out, Vulkan's doesn't.
    uint firstInstance; ///< `instance` again, for Vulkan, where SV_InstanceID includes it.
    uint padding0;      ///< Pads to 32 bytes.
    uint padding1;      ///< Pads to 32 bytes.
    uint padding2;      ///< Pads to 32 bytes.
};

/// One vertex, pulled by the vertex shader. Encoded by Renderer::packVertex().
struct PackedVertex
{
    uint xy;      ///< x and y as UNORM16, low half first, across the mesh's bounds.
    uint z;       ///< Low 16 bits: z as UNORM16. Bit 31: the bitangent's sign is negative.
    uint normal;  ///< Octahedral normal.
    uint tangent; ///< Octahedral tangent (along +U).
    uint uv;      ///< Texture coordinates as two half floats, u in the low half.
    uint color;   ///< Linear RGBA8 vertex colour, red in the low byte; white when the mesh has none.
};

#define MEOW2_SKY_SPACE 1 ///< SkyConstants::skyFlags: open space, without air or ground.
#define MEOW2_SKY_NIGHT 2 ///< SkyConstants::skyFlags: stars, moon or night map show; without it nothing of them runs.

/// What the sky's passes read (SkyAtmosphere, shaders/Sky.hlsl), once per frame.
struct SkyConstants
{
    MEOW2_MATRIX(inverseViewProjection); ///< Clip space → world, for the sky's view directions.
    float4 sunDirection;           ///< xyz: unit direction towards the sun; w: its angular radius in radians.
    float4 sunIlluminance;         ///< rgb: the sun's illuminance above the atmosphere; w: the camera's altitude in km.
    float4 groundAlbedo;           ///< rgb: the planet's albedo; w: in space, the sun's glow.
    uint transmittanceLut;         ///< Heap index (read) of the transmittance LUT.
    uint multiScatteringLut;       ///< Heap index (read) of the multiple-scattering LUT.
    uint skyViewLut;               ///< Heap index (read) of the sky-view LUT.
    uint environment;              ///< Heap index (read) of the environment map, the source of the prefiltered one.
    uint transmittanceStorage;     ///< Heap index (write) of the transmittance LUT.
    uint multiScatteringStorage;   ///< Heap index (write) of the multiple-scattering LUT.
    uint skyViewStorage;           ///< Heap index (write) of the sky-view LUT.
    uint irradianceStorage;        ///< Heap index (write) of the spherical-harmonic buffer.
    uint linearSampler;            ///< Sampler heap index: linear, clamped, mipmapped.
    uint environmentLevels;        ///< Mip levels of the environment map.
    uint nightMap;                 ///< Heap index (read) of the baked Milky Way and nebulas; 0: there are none.
    uint skyFlags;                 ///< MEOW2_SKY_SPACE, MEOW2_SKY_NIGHT.
    float4 stars;                  ///< x: brightness (0 by day); y: density; z: twinkle; w: seconds, for the twinkle.
    float4 night;                  ///< x: how much of the night map shows, 0..1; y: Milky Way; z: nebula; w: the seed.
    float4 nebulaColor;            ///< rgb: one of the nebulas' colours.
    float4 nebulaColor2;           ///< rgb: another.
    float4 nebulaColor3;           ///< rgb: the third, in fewer places.
    float4 starColor;              ///< rgb: some of the stars' colour.
    float4 starColor2;             ///< rgb: most stars'.
    float4 starColor3;             ///< rgb: others'.
    float4 starsX;                 ///< World direction → the stars' own space, first row; w unused.
    float4 starsY;                 ///< Second row.
    float4 starsZ;                 ///< Third row.
    float4 moonDirection;          ///< xyz: unit direction towards the moon; w: its angular radius in radians.
    float4 moonDisc;               ///< rgb: luminance of its lit face, 0 without one; w: its phase in radians.
    float4 moonLight;              ///< rgb: its illuminance above the air, 0 by day and in space; w: unused.
};

#define MEOW2_MAX_STARS 64 ///< The most stars (SkyAtmosphere::setStars()) at once.

/// One star. MEOW2_MAX_STARS of them follow SkyConstants in its buffer.
struct StarData
{
    float4 position; ///< xyz: its centre, world space; w: its radius.
    float4 color;    ///< rgb: linear colour; w: where in the noise its surface is.
    float4 light;    ///< x: intensity; y: metres where it lights with that, 0: everywhere; z: glow; w: activity, 0..1.
};

/// How Meow2Renderer's texture inspector shows a texture (shaders/DebugTexture.hlsl): a value range mapped to 0..1, and
/// which channels show. Read from a buffer by index.
struct DebugDisplay
{
    uint source;     ///< Heap index of the texture to show.
    uint sampler;    ///< Sampler heap index (point, so texels stay sharp when magnified).
    uint channels;   ///< Bits 0..3: R, G, B, A shown. One bit alone shows that channel as grey.
    uint isDepth;    ///< 1: a depth texture (one channel, reversed Z); the range applies to its raw value.
    float rangeMin;  ///< The value shown as black.
    float rangeMax;  ///< The value shown as white.
    uint padding0;   ///< Pads to 16 bytes.
    uint padding1;   ///< Pads to 16 bytes.
};

/// One Dear ImGui draw command (Meow2Renderer's UI), read by shaders/ImGui.hlsl.
struct UiDraw
{
    float4 scaleTranslate; ///< xy: scale, zw: offset, from ImGui's pixels to clip space.
    uint vertexBuffer;     ///< Heap index of the ImDrawVert array (20 bytes each).
    uint indexBuffer;      ///< Heap index of the 32-bit indices.
    uint vertexOffset;     ///< Added to every index: the command's first vertex.
    uint texture;          ///< Heap index of an sRGB Texture2D, or 0 for none.
};

/// Bits of MaterialData::flags.
#define MEOW2_MATERIAL_ALPHA_MASK 1u    ///< Discard pixels whose alpha is below the cutoff.
#define MEOW2_MATERIAL_DOUBLE_SIDED 2u  ///< Draw back faces too, lit from their own side.
#define MEOW2_MATERIAL_BLEND 4u         ///< Drawn after everything opaque: blended over what's behind, or glass.
#define MEOW2_MATERIAL_IGNORE_ALPHA 8u  ///< Glass that isn't blended as well: its alpha means nothing.
#define MEOW2_MATERIAL_MISSING_TEXTURE 16u ///< A texture it names can't be loaded: drawn as a pink and black checker.

/// FrameConstants::debugView: what a debugging tool shows instead of the shaded scene (GpuDriven.hlsl's DEBUG_VIEW = VIEW
/// variant; the game variant has none of this).
#define MEOW2_DEBUG_VIEW_TRIANGLES 0u       ///< A colour per triangle.
#define MEOW2_DEBUG_VIEW_INSTANCES 1u       ///< A colour per instance.
#define MEOW2_DEBUG_VIEW_MATERIALS 2u       ///< A colour per material.
#define MEOW2_DEBUG_VIEW_OVERDRAW 3u        ///< 1/16 per layer, added up (additive pipelines, no depth test): fits 8 bits too.
#define MEOW2_DEBUG_VIEW_DEPTH 4u           ///< Distance from the camera, logarithmic grey: white near, black far.
#define MEOW2_DEBUG_VIEW_GEOMETRY_NORMAL 5u ///< The mesh's normal, world space, as colour (x, y, z → r, g, b).
#define MEOW2_DEBUG_VIEW_SHADING_NORMAL 6u  ///< The normal after the normal map.
#define MEOW2_DEBUG_VIEW_TANGENT 7u         ///< The tangent, as colour.
#define MEOW2_DEBUG_VIEW_UV 8u              ///< UV set 0, its fraction (repeats show as stripes).
#define MEOW2_DEBUG_VIEW_MIP_LEVEL 9u       ///< The base colour texture's mip level: 0 red, 1 yellow, 2 green, 3 cyan, 4 blue, 5+ magenta.
#define MEOW2_DEBUG_VIEW_BASE_COLOR 10u     ///< Base colour (texture × factor × vertex colour).
#define MEOW2_DEBUG_VIEW_METALLIC 11u       ///< Metallic, as grey.
#define MEOW2_DEBUG_VIEW_ROUGHNESS 12u      ///< Roughness, as grey.
#define MEOW2_DEBUG_VIEW_OCCLUSION 13u      ///< Ambient occlusion, as grey.
#define MEOW2_DEBUG_VIEW_EMISSIVE 14u       ///< Emissive.
#define MEOW2_DEBUG_VIEW_ALPHA 15u          ///< Alpha, as grey.
#define MEOW2_DEBUG_VIEW_LIGHTING 16u       ///< Lighting on a white, non-metallic surface.
#define MEOW2_DEBUG_VIEW_DIFFUSE 17u        ///< Diffuse light only (sun and ambient).
#define MEOW2_DEBUG_VIEW_SPECULAR 18u       ///< Specular light only (sun and reflections).
#define MEOW2_DEBUG_VIEW_BLACK 19u          ///< Black, depth written: the base of a hidden-line wireframe.
#define MEOW2_DEBUG_VIEW_MESHLETS 20u       ///< A colour per meshlet (meshlet path); grey where the indirect path drew.
#define MEOW2_DEBUG_VIEW_POSITION 21u       ///< The position rebuilt from depth, as 1 m bands: drawn by Meow2Renderer's
                                            ///< DepthPositionView (a debug-only pass), not by GpuDriven.hlsl.
#define MEOW2_DEBUG_VIEW_CASCADES 22u       ///< Which shadow cascade covers each pixel (red, green, blue, yellow), darkened where
                                            ///< it's in shadow.
#define MEOW2_DEBUG_VIEW_LIGHTS 23u         ///< How many point and spot lights are worked out per pixel: blue few, red many.
#define MEOW2_DEBUG_VIEW_BOUNCED 24u        ///< The light that has bounced alone: from the light probes, or in 2D
                                            ///< scenes from glowing sprites and lit walls (Sprites.hlsl).
#define MEOW2_DEBUG_VIEW_PROBES 25u         ///< The same, with the light probes drawn as balls.
#define MEOW2_DEBUG_VIEW_COUNT 26u          ///< How many.

/// One metallic-roughness material, in a buffer shaders read by index. Linear colours. A texture index of 0 means no
/// texture (white, or a flat normal); each texture has its own sampler.
struct MaterialData
{
    float4 baseColorFactor;        ///< Multiplies the base colour texture and vertex colour; RGBA.
    float4 emissiveFactor;         ///< rgb: multiplies the emissive texture; w: occlusion strength.
    float4 parameters;             ///< x: alpha cutoff; y: metallic; z: roughness; w: normal scale.
    uint baseColorTexture;         ///< Heap index of an sRGB Texture2D.
    uint metallicRoughnessTexture; ///< Heap index of a linear Texture2D: roughness in G, metallic in B.
    uint normalTexture;            ///< Heap index of a linear tangent-space normal map, +Y up.
    uint occlusionTexture;         ///< Heap index of a linear Texture2D: occlusion in R.
    uint emissiveTexture;          ///< Heap index of an sRGB Texture2D.
    uint flags;                    ///< MEOW2_MATERIAL_* bits.
    uint coating;                  ///< Byte offset of its MaterialCoating in this buffer; 0: a plain material.
    uint glass;                    ///< Byte offset of its MaterialGlass in this buffer; 0: no light passes through.
    uint baseColorSampler;         ///< Sampler heap index for each texture, in the same order.
    uint metallicRoughnessSampler; ///< Sampler heap index.
    uint normalSampler;            ///< Sampler heap index.
    uint occlusionSampler;         ///< Sampler heap index.
    uint emissiveSampler;          ///< Sampler heap index.
    uint glow;                     ///< Byte offset of its MaterialGlow in this buffer; 0: only emissiveFactor glows.
    uint padding3;                 ///< Pads to 16 bytes.
    uint padding4;                 ///< Pads to 16 bytes.
    // KHR_texture_transform per texture, in the same order: uv' = (dot(row0.xyz, (u, v, 1)), dot(row1.xyz, (u, v, 1))),
    // so offset, rotation and scale cost one multiply-add each. Rows (1, 0, 0) and (0, 1, 0) leave the UV as it is.
    float4 baseColorUv0;           ///< Row 0 of the base colour texture's UV transform; w unused.
    float4 baseColorUv1;           ///< Row 1.
    float4 metallicRoughnessUv0;   ///< Row 0 of the metallic-roughness texture's UV transform.
    float4 metallicRoughnessUv1;   ///< Row 1.
    float4 normalUv0;              ///< Row 0 of the normal map's UV transform.
    float4 normalUv1;              ///< Row 1.
    float4 occlusionUv0;           ///< Row 0 of the occlusion texture's UV transform.
    float4 occlusionUv1;           ///< Row 1.
    float4 emissiveUv0;            ///< Row 0 of the emissive texture's UV transform.
    float4 emissiveUv1;            ///< Row 1.
};

/// What a coated material has beyond MaterialData: a clear coat, a sheen, and reflections of another strength than the
/// usual 4 %. In the same buffer, after the MaterialData array, and only read for materials that have one.
struct MaterialCoating
{
    float4 sheen;                      ///< rgb: the sheen's colour (black: none); w: its roughness.
    float4 specular;                   ///< rgb: how much light a non-metal reflects head on; w: scales all it reflects.
    float4 coat;                       ///< x: the clear coat's strength; y: its roughness; z: its normal scale; w: unused.
    uint coatTexture;                  ///< Heap index; 0: none. Linear Texture2D: the coat's strength in R.
    uint coatRoughnessTexture;         ///< Linear Texture2D: its roughness in G.
    uint coatNormalTexture;            ///< Its tangent-space normal map, +Y up; 0: the mesh's normal.
    uint sheenColorTexture;            ///< sRGB Texture2D.
    uint sheenRoughnessTexture;        ///< Texture2D: sheen roughness in A.
    uint specularTexture;              ///< Texture2D: the strength of reflections in A.
    uint specularColorTexture;         ///< sRGB Texture2D.
    uint padding0;                     ///< Pads to 16 bytes.
    uint coatSampler;                  ///< Sampler heap index for each texture, in the same order.
    uint coatRoughnessSampler;         ///< Sampler heap index.
    uint coatNormalSampler;            ///< Sampler heap index.
    uint sheenColorSampler;            ///< Sampler heap index.
    uint sheenRoughnessSampler;        ///< Sampler heap index.
    uint specularSampler;              ///< Sampler heap index.
    uint specularColorSampler;         ///< Sampler heap index.
    uint padding1;                     ///< Pads to 16 bytes.
    float4 coatUv0;                    ///< Row 0 of the texture's UV transform, as in MaterialData.
    float4 coatUv1;                    ///< Row 1 of its UV transform.
    float4 coatRoughnessUv0;           ///< Row 0 of its UV transform.
    float4 coatRoughnessUv1;           ///< Row 1 of its UV transform.
    float4 coatNormalUv0;              ///< Row 0 of its UV transform.
    float4 coatNormalUv1;              ///< Row 1 of its UV transform.
    float4 sheenColorUv0;              ///< Row 0 of its UV transform.
    float4 sheenColorUv1;              ///< Row 1 of its UV transform.
    float4 sheenRoughnessUv0;          ///< Row 0 of its UV transform.
    float4 sheenRoughnessUv1;          ///< Row 1 of its UV transform.
    float4 specularUv0;                ///< Row 0 of its UV transform.
    float4 specularUv1;                ///< Row 1 of its UV transform.
    float4 specularColorUv0;           ///< Row 0 of its UV transform.
    float4 specularColorUv1;           ///< Row 1 of its UV transform.
};

/// What a material light passes through has beyond MaterialData: glass and liquids. In the same buffer, after the
/// MaterialCoating array, and only read for materials that have one.
struct MaterialGlass
{
    float4 attenuation;        ///< rgb: what's left of white light after w metres inside; w: 0 when it stays clear.
    float transmission;        ///< How much light passes through, 0..1.
    float thickness;           ///< In the mesh's units; 0: a thin sheet, which bends nothing.
    float ior;                 ///< Index of refraction, 1 or more.
    uint transmissionTexture;  ///< Heap index of a linear Texture2D: multiplies transmission, in R; 0: none.
    uint thicknessTexture;     ///< Heap index of a linear Texture2D: multiplies thickness, in G; 0: none.
    uint transmissionSampler;  ///< Sampler heap index.
    uint thicknessSampler;     ///< Sampler heap index.
    uint padding0;             ///< Pads to 16 bytes.
    float4 transmissionUv0;    ///< Row 0 of the texture's UV transform, as in MaterialData.
    float4 transmissionUv1;    ///< Row 1 of its UV transform.
    float4 thicknessUv0;       ///< Row 0 of its UV transform.
    float4 thicknessUv1;       ///< Row 1 of its UV transform.
};

/// The glow a material has without textures. In the same buffer, after the MaterialGlass array, and only read for
/// materials that have one.
struct MaterialGlow
{
    float4 edge;     ///< rgb: light at the outline; w: how fast it fades inwards, as a power.
    float4 grid;     ///< rgb: light of the lines; w: metres from line to line.
    float gridWidth; ///< Metres, at most the distance between lines.
    float gridShare; ///< How much of a flat side the lines cover, 0..1: what bounced light sees of them.
    uint padding0;   ///< Pads to 16 bytes.
    uint padding1;   ///< Pads to 16 bytes.
};

/// One mesh, in a buffer shaders read by index.
struct MeshDraw
{
    uint vertexBuffer;          ///< Heap index of its PackedVertex array.
    uint indexBuffer;           ///< Heap index of its uint indices.
    uint firstIndex;            ///< Where its indices start.
    uint indexCount;            ///< How many.
    float4 boundsCenter;        ///< xyz: the centre of its box; w: the radius of a sphere around it.
    float4 boundsExtents;       ///< xyz: half the box's size; w: unused.
    uint meshletBuffer;         ///< Heap index of its Meshlet array.
    uint meshletVertexBuffer;   ///< Heap index of its meshlets' vertices: uint indices into vertexBuffer.
    uint meshletTriangleBuffer; ///< Heap index of its meshlets' triangles: three 8-bit local vertex indices per uint.
    uint meshletCount;          ///< Meshlets.
    uint previousVertices;      ///< Where last frame's vertices start in vertexBuffer; 0 when they're the same ones.
    uint flags;                 ///< MEOW2_MESH_* bits.
    uint levelCount;            ///< Simpler levels below; at most MEOW2_MESH_LEVELS.
    uint padding0;              ///< Pads to 16 bytes.
    uint4 level0;               ///< The first simpler level: x where its indices start, y how many, z its first meshlet,
                                ///< w its meshlets. In the same buffers, over the same vertices.
    uint4 level1;               ///< The next simpler one.
    uint4 level2;               ///< The simplest.
    float4 levelErrors;         ///< How far each level's surface strays from the full mesh's, in the mesh's units.
};

/// Simpler levels a mesh can have beside the full one (MeshDraw::level0 to level2).
#define MEOW2_MESH_LEVELS 3u
/// An indirect draw's instance number holds its level from this bit: 0 the full mesh, 1 to 3 MeshDraw::level0 to level2.
#define MEOW2_LEVEL_SHIFT 30u

/// MeshDraw::flags: its vertices are written every frame (csDeform), so its meshlets' spheres and cones, made from the
/// rest pose, say nothing about where they are.
#define MEOW2_MESH_DEFORMED 1u

/// Which joints move a vertex, and how much: up to four, beside its PackedVertex.
struct VertexInfluences
{
    uint joints01;  ///< Joints 0 and 1, 16 bits each, 0 in the low half.
    uint joints23;  ///< Joints 2 and 3.
    uint weights01; ///< Their weights as UNORM16, in the same order. Together about 1.
    uint weights23; ///< Weights 2 and 3.
};

/// What one morph target at full weight adds to a vertex.
struct MorphDelta
{
    float x;       ///< Position, in the mesh's space.
    float y;       ///< Position.
    float z;       ///< Position.
    uint normalXy; ///< Normal x and y as half floats, x in the low half.
    uint normalZTangentX; ///< Normal z and tangent x.
    uint tangentYz;       ///< Tangent y and z.
};

/// One matrix of a pose: rest position → place relative to DeformConstants' centre, as a 3 × 4 matrix like
/// InstanceTransform's.
struct DeformJoint
{
    float4 row0; ///< x = dot(row0, float4(rest, 1)).
    float4 row1; ///< y.
    float4 row2; ///< z.
};

/// A morph target with a weight other than 0.
struct ActiveMorph
{
    uint morph;   ///< Which target.
    float weight; ///< How much of it.
};

/// One mesh for csDeform to pose (GpuSceneDeform.cpp). The buffer these are in also holds their joints and morphs.
struct DeformConstants
{
    float4 restCenter;   ///< xyz: the centre of the box the rest positions are quantised in.
    float4 restExtents;  ///< xyz: half its size.
    float scale;         ///< Takes a position relative to the centre into -1..1; negative when the pose mirrors.
    uint vertexCount;    ///< Vertices.
    uint restVertices;   ///< Heap index of the rest pose's PackedVertex array.
    uint influences;     ///< Heap index of their VertexInfluences, or 0: joint 0 moves them all.
    uint morphs;         ///< Heap index of the MorphDeltas: every vertex of target 0, then of target 1, …
    uint output;         ///< Heap index (write) of the posed PackedVertex array: this frame's, then last frame's.
    uint positions;      ///< Heap index (write) of its positions as three floats each, for ray tracing, or 0.
    uint firstJoint;     ///< Byte offset of the DeformJoints in this buffer.
    uint jointCount;     ///< How many; at least 1.
    uint firstMorph;     ///< Byte offset of the ActiveMorphs in this buffer.
    uint morphCount;     ///< How many.
    uint fresh;          ///< 1: nothing was posed before, so last frame's vertices become this frame's too.
};

/// Most vertices and triangles in a meshlet (Renderer::buildMeshlets()). 64 and 124 suit both NVIDIA's and AMD's mesh
/// shader hardware; the clusterizer wants the triangle limit to be a multiple of 4.
#define MEOW2_MESHLET_MAX_VERTICES 64u
#define MEOW2_MESHLET_MAX_TRIANGLES 124u
/// Meshlets one task shader group culls: one TaskItem.
#define MEOW2_TASK_MESHLETS 32u
/// Task groups along X of a dispatch with more than 65535: 32768 × 128 is the 2^22 groups a dispatch may have in all.
#define MEOW2_TASK_GROUPS_X 32768u

/// One cluster of a mesh, culled as a whole by the task shader and drawn by one mesh shader group.
struct Meshlet
{
    float4 sphere;      ///< xyz: the centre of a sphere around it, in the mesh's space; w: its radius.
    float4 cone;        ///< xyz: the average direction its triangles face (unit, mesh space); w: meshoptimizer's
                        ///< cutoff, the sine of half the normals' spread (0 for a flat cluster); 1 when they spread
                        ///< too far to cull by.
    uint firstVertex;   ///< Where its vertices start in MeshDraw::meshletVertexBuffer.
    uint firstTriangle; ///< Where its triangles start in MeshDraw::meshletTriangleBuffer.
    uint vertexCount;   ///< Vertices; at most MEOW2_MESHLET_MAX_VERTICES.
    uint triangleCount; ///< Triangles; at most MEOW2_MESHLET_MAX_TRIANGLES.
};

/// Work for one task shader group (meshlet path): up to MEOW2_TASK_MESHLETS meshlets of one instance. Written by
/// culling, one or more per surviving instance.
struct TaskItem
{
    uint instance;     ///< Index in the InstanceData array.
    uint firstMeshlet; ///< Its first meshlet.
    uint meshletCount; ///< How many from there; at most MEOW2_TASK_MESHLETS.
    uint mask;         ///< A bit per meshlet to look at. In the second phase of occlusion culling, the ones the first
                       ///< phase found hidden; else all.
};

/// The meshlet path's counters (FrameConstants::taskCounts), cleared every frame. Indices in uints.
#define MEOW2_TASK_COUNT_ITEMS 0u      ///< First of MEOW2_DRAW_LIST_SLOTS × MEOW2_DRAW_PHASES: TaskItems per list.
#define MEOW2_TASK_COUNT_MESHLETS 12u  ///< Meshlets drawn (left after cluster culling).
#define MEOW2_TASK_COUNT_TRIANGLES 13u ///< Their triangles.
#define MEOW2_TASK_COUNT_INSTANCES 14u ///< With occlusion culling, on both paths: opaque instances in the frustum.
#define MEOW2_TASK_COUNT_HIDDEN 15u    ///< Of those, how many were hidden behind others.
#define MEOW2_TASK_COUNT_MESHLETS_HIDDEN 16u ///< Meshlets of the others that were hidden.
#define MEOW2_TASK_COUNT_SIMPLER 17u ///< Of MEOW2_TASK_COUNT_INSTANCES, those a simpler level is good enough for.
#define MEOW2_TASK_COUNT_SIZE 18u      ///< uints in the buffer.

/// What deferred lighting (Deferred.hlsl's psLighting) reads: the G-buffer and depth, as heap indices. Written by GpuScene
/// once per frame.
struct DeferredInputs
{
    uint albedo;   ///< RGBA8 sRGB: base colour.
    uint normal;   ///< RGBA16F: the shading normal.
    uint material; ///< RGBA8: metallic, roughness, occlusion.
    uint emissive; ///< RGBA16F: emitted light.
    uint depth;    ///< D32F, read as one float: reversed Z, 0 where nothing was drawn.
    uint width;    ///< The targets' size in pixels.
    uint height;   ///< Ditto.
    uint rayShadows; ///< Heap index of this frame's RayShadowConstants; 0: every shadow comes from the shadow maps.
    uint occlusion;   ///< R8: how much of the light from all around reaches the pixel; 0: not worked out.
    uint reflections; ///< RGBA16F: what the pixel reflects of the picture, and how sure that is; 0: not traced.
    uint padding0;    ///< Unused.
    uint padding1;    ///< Unused.
};

/// What ScreenSpace.hlsl's passes read, once per view and frame. Positions are relative to the camera.
struct ScreenSpaceConstants
{
    MEOW2_MATRIX(viewProjection);        ///< Relative to the camera → clip space, as the depth was drawn.
    MEOW2_MATRIX(inverseViewProjection); ///< And back.
    float4 size;        ///< The picture's size in pixels, then 1 / size.
    float4 right;       ///< xyz: the picture's right in the world; w: unused.
    float4 up;          ///< xyz: its up; w: unused.
    float4 depthToView; ///< Distance to the camera's plane = (x - depth * y) / (depth * z - w).
    float4 scale;       ///< Pixels per metre at distance z = x / (z * y + z); w: unused.
    float4 occlusion;   ///< x: radius in metres; y: strength, a power; zw: this frame's shift of the pattern.
    float4 reflection;  ///< x: roughness from which nothing is reflected; y: how thick surfaces count as, in metres;
                        ///< z: 1 / this frame's exposure; w: the brightest light kept.
    uint depth;          ///< Heap index of the depth.
    uint albedo;         ///< The G-buffer; a: 1, or 0 under a clear coat.
    uint normal;         ///< a: the x of a clear coat's normal, octahedral.
    uint material;       ///< a: a clear coat's roughness.
    uint emissive;       ///< a: the y of a clear coat's normal.
    uint motion;         ///< The G-buffer's motion vectors.
    uint roughOcclusion; ///< The occlusion at half size, before smoothing.
    uint depthPyramid;   ///< The nearest depths.
    uint pyramidLevels;  ///< Its levels.
    uint pyramidWidth;   ///< Level 0's size: half the picture's, rounded up so every level is half the one before.
    uint pyramidHeight;  ///< Ditto.
    uint picture;        ///< The last frame's lit picture, before exposure.
    uint pictureLevels;  ///< Its levels.
    uint linearSampler;  ///< Linear, clamped.
    uint tracedReflections; ///< What the mirror rays found, times how sure that is, before the blur, with mips.
    uint reflectionWidths;  ///< x: 1 / how far to blur it, in pixels; y: 1 where a surface reflects; with mips.
};

/// Ray-traced shadows (shaders/RayShadows.hlsl): the sun in slot 0, then the local lights that matter most on screen.
#define MEOW2_RAY_SHADOW_SLOTS 5u
/// RayShadowLight::kind.
#define MEOW2_RAY_LIGHT_SUN 0u  ///< Parallel rays.
#define MEOW2_RAY_LIGHT_LAMP 1u ///< A point or spot light.

/// What every ray-traced shadow pass of a view reads, followed by MEOW2_RAY_SHADOW_SLOTS RayShadowLights. The results
/// come first, because lighting reads only those.
struct RayShadowConstants
{
    uint result0;       ///< Heap index of the sun's result: an R8 texture, 1 lit, 0 in shadow; 0: not ray traced.
    uint result1;       ///< Likewise for the light in slot 1.
    uint result2;       ///< Slot 2.
    uint result3;       ///< Slot 3.
    uint result4;       ///< Slot 4.
    uint width;         ///< Size of the view in pixels.
    uint height;        ///< Ditto.
    uint frameNumber;   ///< Counts the view's frames: turns the ray pattern.
    uint scene;         ///< Heap index of the scene's acceleration structure.
    uint meshBuffer;    ///< Heap index of the MeshDraw array.
    uint depth;         ///< Heap index of the depth buffer.
    uint normal;        ///< Heap index of the G-buffer's normals.
    uint motion;        ///< Heap index of the G-buffer's motion vectors: normalised device coordinates, now - before.
    uint previousDepth; ///< Heap index of last frame's depth.
    uint previousDepthStorage; ///< Writable heap index of the same, for csKeepDepth.
    uint linearSampler; ///< Sampler heap index: linear, clamped.
    MEOW2_MATRIX(reprojection);          ///< This frame's clip space → last frame's.
    MEOW2_MATRIX(inverseProjection);     ///< Clip space → view space.
    MEOW2_MATRIX(inverseViewProjection); ///< Clip space → world space around the camera.
};

/// One ray-traced light and the textures its shadow goes through.
struct RayShadowLight
{
    float4 position;  ///< xyz: the lamp's position, or the unit direction towards the sun; w: the lamp's range.
    float4 direction; ///< xyz: a spot's unit axis; w: cosine of its outer angle (-2: no cone).
    float size;       ///< Radius of the lamp, or the tangent of the sun's angular radius; 0: sharp shadows.
    float nearPlane;  ///< Rays stop this far from the lamp, so its own model doesn't hide it.
    uint kind;        ///< MEOW2_RAY_LIGHT_*.
    uint firstFrame;  ///< 1: nothing to reuse from the last frame.
    uint mask;        ///< Heap index of the rays' results: a bit per pixel, a uint per 8 × 4 pixels; 1: lit.
    uint maskStorage; ///< Writable heap index of the same.
    uint tiles;       ///< Heap index of the denoiser's note per 8 × 8 pixels: whether it can skip them.
    uint tilesStorage;    ///< Writable.
    uint scratch;         ///< Heap index of the denoiser's working texture: mean and variance.
    uint scratchStorage;  ///< Writable.
    uint history;         ///< Heap index of the first filter pass's output, which the next frame starts from.
    uint historyStorage;  ///< Writable.
    uint previousMoments; ///< Heap index of last frame's mean, variance and sample count per pixel.
    uint momentsStorage;  ///< Writable heap index of this frame's.
    uint resultStorage;   ///< Writable heap index of the finished shadow.
    uint padding0;        ///< Pads to 16 bytes.
};

/// Bounced light (shaders/Probes.hlsl): grids of light probes around the camera, each twice as coarse as the one before.
#define MEOW2_PROBE_CASCADES 4        ///< How many grids.
#define MEOW2_PROBES_X 24             ///< Probes along each axis of a grid.
#define MEOW2_PROBES_Y 12             ///< Fewer up: scenes are flatter than they're wide.
#define MEOW2_PROBES_Z 24             ///< As along X.
#define MEOW2_PROBES_PER_CASCADE 6912 ///< All of a grid's.
#define MEOW2_PROBE_RAY_GROUP 64      ///< Rays traced by one group: ProbeConstants::rayCount is a multiple of it.
#define MEOW2_PROBE_MAX_RAYS 256      ///< Most rays a probe sends each update.
#define MEOW2_PROBE_LIGHT_SIZE 6      ///< Texels across a probe's light, without the border around it.
#define MEOW2_PROBE_DISTANCE_SIZE 14  ///< Likewise its distances: finer, because walls have sharp edges.
#define MEOW2_PROBE_LAMPS 32          ///< Most point and spot lights whose light bounces: those that matter most.
#define MEOW2_PROBE_CHANGES 32        ///< Most ProbeChange records a frame; more are merged.
#define MEOW2_PROBE_BOOST 32          ///< Updates after a change that take in new light quickly.
#define MEOW2_PROBE_USABLE 1u         ///< ProbeState::flags: surfaces may read it.
#define MEOW2_PROBE_TRACED 2u         ///< ProbeState::flags: it holds something.
#define MEOW2_PROBE_IDLE 4u           ///< ProbeState::flags: no surface is near enough to read it; updated less often.
#define MEOW2_PROBE_BOOST_SHIFT 8u    ///< ProbeState::flags >> this: updates left that take in new light quickly.

/// One grid of probes: the probe of cell (x, y, z) stands at that times the spacing.
struct ProbeCascade
{
    uint cellX;    ///< The grid's lowest cell; an int's bits, like the next two.
    uint cellY;    ///< Ditto.
    uint cellZ;    ///< Ditto.
    float spacing; ///< Metres between probes.
};

/// What a probe keeps besides its light.
struct ProbeState
{
    float4 offset; ///< xyz: how far it stands from its cell's corner, out of the way of walls; w: updates it has had.
    float4 plane;  ///< The plane of the wall nearest to it. xyz: towards it, as long as it's sure to be a wall (0..1); w: how far.
    uint cellX;    ///< Which cell it's for (an int's bits): after the grid moved, a slot may still hold another's.
    uint cellY;    ///< Ditto.
    uint cellZ;    ///< Ditto.
    uint flags;    ///< MEOW2_PROBE_* bits.
};

#define MEOW2_VOXELS_X 96u           ///< Voxels along x and z of a level: the probes' grid and a margin of 4 cells each side.
#define MEOW2_VOXELS_Y 48u           ///< Voxels along y: the grid and a margin of 2 cells each side.
#define MEOW2_VOXELS_PER_CELL 3u     ///< Voxels across a probe cell.
#define MEOW2_VOXELS_PER_LEVEL (MEOW2_VOXELS_X * MEOW2_VOXELS_Y * MEOW2_VOXELS_X) ///< Voxels in a level.
#define MEOW2_VOXEL_FACES 6u         ///< Surfaces a voxel can hold, whichever way they face.
#define MEOW2_VOXEL_WORDS 8u         ///< uints per voxel: colour and flags, glow, and one per face.
#define MEOW2_VOXEL_FAR 15u          ///< The largest distance kept, in voxels.
#define MEOW2_VOXEL_OCCUPIED 0x80000000u     ///< In a voxel's first word: a surface goes through it.
#define MEOW2_VOXEL_DOUBLE_SIDED 0x40000000u ///< In its first word: the surface is double-sided.
#define MEOW2_VOXEL_MIXED 0x20000000u ///< In its first word: it holds more surfaces than MEOW2_VOXEL_FACES.
#define MEOW2_VOXEL_WORK_TRIANGLES 64u ///< Most triangles a VoxelWork item stands for: a group's threads.

/// One level of the scene as voxels, for tracing probe rays where the GPU has no ray tracing: a box of
/// MEOW2_VOXELS_X × MEOW2_VOXELS_Y × MEOW2_VOXELS_X voxels around a probe grid, each MEOW2_VOXELS_PER_CELL across a
/// probe cell. A voxel that surfaces go through holds their colour, glow and planes; every voxel holds the distance to
/// the nearest such voxel (in voxels, along the axis that's farthest: the L-infinity distance), so rays leap over empty
/// space.
struct VoxelLevel
{
    uint originX; ///< The level's lowest voxel, in voxels from the origin; an int's bits, like the next two.
    uint originY; ///< Ditto.
    uint originZ; ///< Ditto.
    float size;   ///< Metres across a voxel.
};

/// What a voxel level's build passes need (GpuSceneVoxels.cpp).
struct VoxelBuildConstants
{
    VoxelLevel level;       ///< The level being built.
    uint level0;            ///< Which level (0 finest).
    uint voxelsStorage;     ///< Writable heap index of ProbeConstants::voxels.
    uint distancesStorage;  ///< Writable heap index of ProbeConstants::voxelDistances.
    uint scratchStorage;    ///< Writable heap index of two levels' worth of distance bytes, between the passes.
    uint work;              ///< Heap index of the VoxelWork items.
    uint workCount;         ///< How many.
    uint meshBuffer;        ///< Heap index of the MeshDraw array.
    uint transformBuffer;   ///< Heap index of the InstanceTransform array.
};

/// Triangles of one instance to make voxels of: one group of csVoxelize.
struct VoxelWork
{
    uint instance;      ///< The instance's slot.
    uint firstTriangle; ///< Its first triangle here.
    uint count;         ///< How many, up to MEOW2_VOXEL_WORK_TRIANGLES.
    uint padding0;      ///< Pads to 16 bytes.
};

/// What the probe passes and everything that reads the probes need, followed by lampCount LightData (their shadow.x: -1
/// for one whose light goes through walls; shadow.w: where its shadows start).
struct ProbeConstants
{
    ProbeCascade cascades[MEOW2_PROBE_CASCADES]; ///< The grids, finest first.
    uint light;           ///< Heap index of the light per probe and direction: RGBA16F, a tile per probe.
    uint distance;        ///< Heap index of the distance and its square: RG16F.
    uint states;          ///< Heap index of the ProbeStates.
    uint rays;            ///< Heap index of the rays' results.
    uint lightStorage;    ///< Writable heap index of each, in the same order.
    uint distanceStorage; ///< Writable.
    uint statesStorage;   ///< Writable.
    uint raysStorage;     ///< Writable.
    uint scene;           ///< Heap index of the scene's acceleration structure.
    uint meshBuffer;      ///< Heap index of the MeshDraw array.
    uint transformBuffer; ///< Heap index of the InstanceTransform array.
    uint linearSampler;   ///< Sampler heap index: linear, clamped.
    uint lampCount;       ///< Lights after this struct.
    uint update;          ///< Counts the updates: turns the rays.
    float strength;       ///< Multiplies what surfaces pass on and glow with; 1 is realistic.
    uint rayCount;        ///< Rays a probe sends each update: a multiple of MEOW2_PROBE_RAY_GROUP, up to MEOW2_PROBE_MAX_RAYS.
    float newest;         ///< How much an update counts once a probe has had many: smaller is steadier, slower.
    uint changeCount;     ///< ProbeChange records after the lamps (at MEOW2_PROBE_LAMPS of them).
    uint restartAll;      ///< A bit per grid: all of its probes take in new light quickly for MEOW2_PROBE_BOOST updates
                          ///< (the sun, the sky or a material changed).
    uint voxelsReady;     ///< Tracing without ray tracing: a bit per voxel level that's built; 0 with ray tracing.
    VoxelLevel voxelLevels[MEOW2_PROBE_CASCADES]; ///< Tracing without ray tracing: the scene as voxels, finest first.
    uint voxels;          ///< Heap index of the voxels: per level, the colours, the glows, then the faces (Voxels.hlsli).
    uint voxelDistances;  ///< Heap index of their distances: per level, a byte per voxel (VoxelLevel).
    uint padding0;        ///< Pads to 16 bytes.
    uint padding1;        ///< Pads to 16 bytes.
};

/// A box where the scene changed since a grid's last update (an object moved, a lamp changed): the probes in it, or near
/// it, take in new light quickly for a while, so they follow the change. Elsewhere they keep averaging slowly, which
/// keeps the light steady.
struct ProbeChange
{
    float4 low;  ///< xyz: the lowest corner; w: the grids it's for, a bit each (a uint's bits).
    float4 high; ///< xyz: the highest corner; w: for how many updates, up to MEOW2_PROBE_BOOST.
};

/// What csInstances turns into the RayInstance records an acceleration structure is built from.
struct RayInstanceInputs
{
    uint transformBuffer; ///< Heap index of the InstanceTransform array.
    uint infoBuffer;      ///< Heap index of the InstanceInfo array.
    uint materialBuffer;  ///< Heap index of the MaterialData array.
    uint materialCount;   ///< Materials in it.
    uint addressBuffer;   ///< Heap index of each mesh's structure address: two uints, low half first; 0: none.
    uint meshCount;       ///< Meshes in it.
    uint output;          ///< Writable heap index of the records.
    uint instanceCount;   ///< Instance slots.
};

/// What the culling pass reads, once per frame.
struct CullConstants
{
    float4 plane0;       ///< Frustum plane, positive inside.
    float4 plane1;       ///< Frustum plane.
    float4 plane2;       ///< Frustum plane.
    float4 plane3;       ///< Frustum plane.
    float4 plane4;       ///< Frustum plane.
    float4 plane5;       ///< Frustum plane.
    uint instanceBuffer; ///< Heap index of the instances' InstanceTransform array.
    uint meshBuffer;     ///< Heap index of the MeshDraw array.
    uint drawBuffer;     ///< Heap index of the IndirectDraw lists to fill: one per MEOW2_DRAW_LIST_*, drawCapacity each.
    uint countBuffer;    ///< Heap index of the draw counts, one uint per list.
    uint instanceCount;  ///< How many instances to test.
    uint materialBuffer; ///< Heap index of the MaterialData array, to pick each instance's list.
    uint materialCount;  ///< Materials in it.
    uint drawCapacity;   ///< Draws each list has room for.
    float4 origin;       ///< xyz: where the frustum's sides meet (the camera), for cone culling; w: 1 if there's such a
                         ///< point (perspective), 0 if not (orthographic: no cone culling).
    uint meshlets;       ///< 1: write TaskItems for the meshlet path instead of IndirectDraws.
    uint taskBuffer;     ///< Writable heap index of the TaskItem lists: one per MEOW2_DRAW_LIST_*, taskCapacity each.
    uint taskCounts;     ///< Writable heap index of the meshlet path's counters (MEOW2_TASK_COUNT_*).
    uint taskCapacity;   ///< TaskItems each list has room for.
    uint taskArguments;  ///< Writable heap index of the mesh dispatches' group counts: x, y, z and a pad per list.
    uint mobility;       ///< Which instances: 0 all, 1 only static ones, 2 only movable ones (MEOW2_INSTANCE_MOVABLE).
    uint instanceInfoBuffer; ///< Heap index of the InstanceInfo array (instanceBuffer holds the InstanceTransforms).
    uint flags;          ///< MEOW2_CULL_* bits.
    MEOW2_MATRIX(occlusionViewProjection); ///< The camera the depth pyramid shows: (world - occlusionCamera) → clip.
    float4 occlusionCamera; ///< xyz: where it was; w: unused.
    uint pyramidBuffer;  ///< Heap index of the depth pyramid (Occlusion.hlsli).
    uint pyramidWidth;   ///< Its level 0, a power of two.
    uint pyramidHeight;  ///< Ditto.
    uint pyramidLevels;  ///< Its levels.
    uint hiddenBuffer;   ///< Writable heap index of a uint per instance: 1 if the first phase found it hidden.
    uint listBase;       ///< The first list to fill: 0, or MEOW2_DRAW_LIST_SLOTS for the second phase.
    float levelError;    ///< Levels of detail: how far a simpler surface may stray anywhere (world units).
    uint padding0;       ///< Pads to 16 bytes.
    float4 levelOrigin;  ///< And how much more per unit of distance (w) from a point (xyz). All 0: full meshes only.
};

/// CullConstants::flags. A view's camera has three records: the first phase, the second, and one that ignores occlusion
/// (MEOW2_CULL_RECORD_*).
#define MEOW2_CULL_TEST_DEPTH 1u ///< Skip what the depth pyramid hides.
#define MEOW2_CULL_REMEMBER 2u   ///< First phase: note what was skipped, for the second to look at again.
#define MEOW2_CULL_RETRY 4u      ///< Second phase: only what the first one skipped.
#define MEOW2_CULL_COUNT 8u      ///< Count instances for the statistics.
#define MEOW2_CULL_COATED 16u    ///< Put coated materials in lists of their own (MEOW2_DRAW_LIST_COATED).

/// Which of the camera's CullConstants. Task shaders get it in g_push.instance, from bit 8.
#define MEOW2_CULL_RECORD_FIRST 0u  ///< Everything in the frustum that last frame's depth doesn't hide.
#define MEOW2_CULL_RECORD_SECOND 1u ///< What that skipped and this frame's depth doesn't hide.
#define MEOW2_CULL_RECORD_ALL 2u    ///< Everything in the frustum, for overlays (picking sees hidden things too).
#define MEOW2_CULL_RECORD_COUNT 3u  ///< How many.

/// The most cascades a sun shadow has (Renderer::c_maxShadowCascades).
#define MEOW2_MAX_SHADOW_CASCADES 4

/// One cascade of the sun's shadow, as lighting reads it.
struct ShadowCascadeData
{
    MEOW2_MATRIX(viewProjection); ///< World → the cascade's clip space (reversed Z: nearer the sun is larger).
    float splitNear;              ///< View distance where the cascade starts.
    float splitFar;               ///< View distance where it ends.
    float texelSize;              ///< World size of one texel: how far receivers are pushed along their normal.
    uint depthTexture;            ///< Heap index of the cascade's map (static and movable casters combined).
};

/// The sun's shadow: its cascades, written by GpuScene once per frame.
struct ShadowConstants
{
    ShadowCascadeData cascades[MEOW2_MAX_SHADOW_CASCADES]; ///< The first `count` are used.
    uint count;       ///< Cascades.
    uint resolution;  ///< Texels per side of each map.
    float blend;      ///< Fraction of each cascade, at its far end, blended into the next.
    float depthBias;  ///< Constant bias, in depth units, against shadow acne.
    float sunTangent; ///< Tangent of the sun's angular radius: how fast its shadows blur with distance; 0: sharp edges.
    uint samplerIndex; ///< Sampler heap index: nearest, clamped (for GatherRed).
    uint padding0;    ///< Pads to 16 bytes.
    uint padding1;    ///< Pads to 16 bytes.
};

/// The indirect draw lists culling fills, one pipeline each. Blended instances aren't in any: they're drawn sorted.
#define MEOW2_DRAW_LIST_BACK 0u         ///< Back faces culled: most meshes.
#define MEOW2_DRAW_LIST_MIRRORED 1u     ///< Mirrored instances: their winding is reversed, so the other side is culled.
#define MEOW2_DRAW_LIST_DOUBLE_SIDED 2u ///< Double-sided materials: nothing culled.
#define MEOW2_DRAW_LIST_COUNT 3u        ///< How many ways of culling sides.
#define MEOW2_DRAW_LIST_COATED 3u       ///< Added to those: the same for coated materials (MEOW2_CULL_COATED).
#define MEOW2_DRAW_LIST_SLOTS 6u        ///< Lists a phase has room for.
/// Set in PushConstants::frameBuffer by the pass that shades coated materials again over deferred lighting. Not in
/// `instance`: D3D12's indirect draws write their own there.
#define MEOW2_COATED_PASS 0x80000000u
#define MEOW2_DRAW_PHASES 2u            ///< Occlusion culling draws twice, from its own set of lists each time.

#endif
