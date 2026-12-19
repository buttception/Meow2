/// @file
/// @brief GpuScene's point and spot shadows (GpuScene.h): maps in an atlas per view, each drawn again only when its
///        light or a caster it sees changed.

#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Math/Projection.h>

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
/// @brief Spots wider than this (50° from the axis) get a cube like a point light: one flat map of a very wide cone
///        spends nearly all its texels on the rim.
constexpr float c_widestCone = 0.873F;

/// @brief The closest near plane, in metres, for a lamp with no size.
constexpr float c_nearestPlane = 0.02F;

/// @brief The bytes of a face buffer.
constexpr std::uint64_t c_faceBytes =
    sizeof(Shader::LightShadowHeader) + std::uint64_t{MEOW2_MAX_SHADOW_FACES} * sizeof(Shader::LightShadowFace);

static_assert(ShadowAtlasSettings{}.maxFaces == MEOW2_MAX_SHADOW_FACES);

/// @brief One map of a light: how it's drawn and what its lookup needs.
struct FaceView
{
    Math::Mat4 relative;   ///< (World - the light) → the map's clip space.
    Math::Frustum frustum; ///< What it sees, as far as the light reaches.
    Math::Vec3 right;      ///< Across, divided by the tangent of its half angle.
    Math::Vec3 up;         ///< Up, likewise.
};

/// @brief FNV-1a over a value's bytes, after another hash.
template <class T>
std::uint64_t hashOf(const T& value, std::uint64_t hash)
{
    std::array<unsigned char, sizeof(T)> bytes{};
    std::memcpy(bytes.data(), &value, sizeof(T));
    for (const unsigned char byte : bytes)
    {
        hash = (hash ^ byte) * 1099511628211ULL;
    }
    return hash;
}

/// @brief Whether a light's shadow is a cube of six maps.
bool usesCube(const LightDesc& light)
{
    return !light.spot || light.outerAngle > c_widestCone;
}

/// @brief The tangent of half a map's angle: 45° for a cube's face, a little more than the cone for a spot.
float tangentOf(const LightDesc& light)
{
    return usesCube(light) ? 1.0F : std::tan(std::max(light.outerAngle, 0.001F)) * 1.03F;
}

/// @brief Where a light's maps start: at the lamp's surface, so the lamp's own model doesn't hide its light.
float nearPlaneOf(const LightDesc& light)
{
    return std::min(std::max(light.size, c_nearestPlane), light.range * 0.5F);
}

/// @brief One map's view. A cube's faces are in the order and turned the way lightShadowProject() (SoftShadows.hlsli)
///        expects.
FaceView faceViewOf(const LightDesc& light, std::uint32_t face)
{
    using namespace DirectX;
    static constexpr std::array<Math::Vec3, 6> c_forward{{{1.0F, 0.0F, 0.0F},
                                                          {-1.0F, 0.0F, 0.0F},
                                                          {0.0F, 1.0F, 0.0F},
                                                          {0.0F, -1.0F, 0.0F},
                                                          {0.0F, 0.0F, 1.0F},
                                                          {0.0F, 0.0F, -1.0F}}};
    static constexpr std::array<Math::Vec3, 6> c_up{{{0.0F, 1.0F, 0.0F},
                                                     {0.0F, 1.0F, 0.0F},
                                                     {0.0F, 0.0F, -1.0F},
                                                     {0.0F, 0.0F, 1.0F},
                                                     {0.0F, 1.0F, 0.0F},
                                                     {0.0F, 1.0F, 0.0F}}};
    const bool cube = usesCube(light);
    const Math::Vec3 forward = cube ? c_forward[face] : light.direction;
    Math::Vec3 up = c_up[face];
    if (!cube && std::abs(light.direction.y) >= 0.99F)
    {
        up = {0.0F, 0.0F, 1.0F}; // +Y would be along a spot that points straight up or down
    }
    const float tangent = tangentOf(light);
    const XMMATRIX look = XMMatrixLookToLH(XMVectorZero(), XMLoadFloat3(&forward), XMLoadFloat3(&up));
    const XMMATRIX projection =
        Math::perspectiveReversedInfiniteLH(2.0F * std::atan(tangent), 1.0F, nearPlaneOf(light));
    const XMMATRIX relative = XMMatrixMultiply(look, projection);

    FaceView out{};
    XMStoreFloat4x4(&out.relative, relative);
    XMFLOAT4X4 axes;
    XMStoreFloat4x4(&axes, look);
    out.right = {axes._11 / tangent, axes._21 / tangent, axes._31 / tangent};
    out.up = {axes._12 / tangent, axes._22 / tangent, axes._32 / tangent};
    out.frustum = Math::frustumFromMatrix(
        XMMatrixMultiply(XMMatrixTranslation(-light.position.x, -light.position.y, -light.position.z), relative));
    // The projection has no far plane; the light does: nothing past its range needs drawing.
    const float along =
        forward.x * light.position.x + forward.y * light.position.y + forward.z * light.position.z + light.range;
    out.frustum.planes[5] = {-forward.x, -forward.y, -forward.z, along};
    return out;
}

/// @brief How large a light looks, in pixels across: what its maps' size and importance come from.
float pixelsAcross(const Math::Sphere& reach, const Shader::FrameConstants& constants)
{
    const float scale = constants.projection._22 * constants.viewport.y * reach.radius;
    if (constants.projection._34 == 0.0F)
    {
        return scale; // orthographic: the same at every distance
    }
    const float distance =
        std::hypot(reach.center.x - constants.cameraPosition.x, reach.center.y - constants.cameraPosition.y,
                   reach.center.z - constants.cameraPosition.z);
    return scale / std::max(distance, 1e-3F);
}

/// @brief The scissor that keeps drawing inside a square.
Rhi::ScissorRect scissorOf(const ShadowTile& tile)
{
    return {.x = static_cast<std::int32_t>(tile.x),
            .y = static_cast<std::int32_t>(tile.y),
            .width = tile.size,
            .height = tile.size};
}
} // namespace

void GpuScene::setLights(std::span<const LightDesc> lights)
{
    m_lights.assign(lights.begin(), lights.end());
    const bool cast = std::ranges::any_of(m_lights, [](const LightDesc& light) { return light.castShadows; });
    if (cast && !m_lightsCast)
    {
        m_derivedStale = true; // the caster lists are kept only while a light needs them
    }
    m_lightsCast = cast;
}

void GpuScene::setLightShadows(bool enabled)
{
    m_lightShadowsWanted = enabled;
}

LightShadowStats GpuScene::lightShadowStats(ViewId viewId) const
{
    return view(viewId).lightShadows.stats;
}

bool GpuScene::ensureLightShadows(Rhi::IRhiDevice& device, LightShadows& shadows)
{
    if (shadows.shadowMap.isSet())
    {
        return true;
    }
    const std::uint32_t size = shadows.atlas.settings().size;
    for (const auto& [map, name] :
         {std::pair{&shadows.staticMap, "Light shadows static"}, std::pair{&shadows.shadowMap, "Light shadow atlas"}})
    {
        Result<Rhi::TextureHandle> made = device.createTexture({.width = size,
                                                                .height = size,
                                                                .format = Rhi::RhiFormat::D32Float,
                                                                .renderTarget = true,
                                                                .tag = Memory::MemTag::Renderer,
                                                                .name = name});
        if (!made)
        {
            destroyLightShadows(device, shadows);
            return false; // no shadows this frame; the next tries again
        }
        *map = *made;
    }
    const auto makeUpload = [&device](Rhi::BufferHandle& out, std::uint64_t bytes, const char* name)
    {
        Result<Rhi::BufferHandle> made = device.createBuffer(
            {.size = bytes, .memory = Rhi::RhiMemory::Upload, .tag = Memory::MemTag::Renderer, .name = name});
        if (made)
        {
            out = *made;
        }
        return made.has_value();
    };
    for (std::uint32_t slot = 0; slot < Rhi::c_maxFramesInFlight; ++slot)
    {
        if (!makeUpload(shadows.faceBuffers[slot], c_faceBytes, "Light shadow faces") ||
            !makeUpload(shadows.frameBuffers[slot],
                        std::uint64_t{MEOW2_MAX_SHADOW_FACES} * sizeof(Shader::FrameConstants),
                        "Light shadow frames") ||
            !makeUpload(shadows.cullBuffers[slot],
                        std::uint64_t{MEOW2_MAX_SHADOW_FACES} * 2 * sizeof(Shader::CullConstants),
                        "Light shadow cull constants"))
        {
            destroyLightShadows(device, shadows);
            return false;
        }
    }
    return true;
}

void GpuScene::destroyLightShadows(Rhi::IRhiDevice& device, LightShadows& shadows)
{
    // Unset handles are ignored; the device keeps the rest until the GPU is done with them.
    for (Rhi::TextureHandle* map : {&shadows.staticMap, &shadows.shadowMap})
    {
        device.destroy(*map);
        *map = {};
    }
    for (std::uint32_t slot = 0; slot < Rhi::c_maxFramesInFlight; ++slot)
    {
        for (Rhi::BufferHandle* buffer :
             {&shadows.faceBuffers[slot], &shadows.frameBuffers[slot], &shadows.cullBuffers[slot]})
        {
            device.destroy(*buffer);
            *buffer = {};
        }
    }
    shadows.staticState = Rhi::ResourceState::Undefined;
    shadows.shadowState = Rhi::ResourceState::Undefined;
    shadows.atlas.clear();
    shadows.maps.clear();
    shadows.draws.clear();
    shadows.stats = {};
    shadows.frame = false;
}

std::uint64_t GpuScene::castersSeen(std::span<const ShadowCaster> casters, const Math::Sphere& reach,
                                    const Math::Frustum& frustum)
{
    std::uint64_t hash = 0;
    for (const ShadowCaster& caster : casters)
    {
        const float dx = caster.bounds.center.x - reach.center.x;
        const float dy = caster.bounds.center.y - reach.center.y;
        const float dz = caster.bounds.center.z - reach.center.z;
        const float touch = caster.bounds.radius + reach.radius;
        if (dx * dx + dy * dy + dz * dz <= touch * touch &&
            Math::test(frustum, caster.bounds) != Math::Containment::Outside)
        {
            hash = hashOf(caster.hash, hash + 1) | 1U; // never 0, which means none
        }
    }
    return hash;
}

void GpuScene::writeLightShadows(View& view, std::uint32_t frameSlot, Shader::FrameConstants& constants)
{
    LightShadows& shadows = view.lightShadows;
    shadows.draws.clear();
    if (!m_lightShadowsWanted || !m_lightsCast || !m_shadowPipelines || !m_copyDepthPipeline || m_liveInstances == 0)
    {
        return;
    }

    LightGrid& grid = view.lightGrid;
    const auto keyOf = [this](std::uint32_t source)
    {
        // Lights without a name go by their place in the list, kept apart from names by the top bit.
        return m_lights[source].key != 0 ? m_lights[source].key : (std::uint64_t{1} << 63U) | source;
    };
    const ShadowAtlasSettings& sizes = shadows.atlas.settings();
    std::vector<ShadowRequest> requests;
    for (const std::uint32_t source : grid.sources)
    {
        const LightDesc& light = m_lights[source];
        if (!light.castShadows)
        {
            continue;
        }
        // About a texel per pixel where the light's edge is. A cube has six maps, so each gets half that.
        const float pixels = pixelsAcross(lightBounds(light), constants);
        const bool cube = usesCube(light);
        const std::uint32_t largest = cube ? sizes.maxTile / 2 : sizes.maxTile;
        const float wanted = std::min(cube ? pixels * 0.5F : pixels, static_cast<float>(largest));
        requests.push_back({.key = keyOf(source),
                            .faces = cube ? 6U : 1U,
                            .size = static_cast<std::uint32_t>(wanted),
                            .importance = pixels});
    }
    if (requests.empty())
    {
        return;
    }
    Rhi::IRhiDevice& device = m_device.device();
    if (!ensureLightShadows(device, shadows))
    {
        shadows.stats.dropped = static_cast<std::uint32_t>(requests.size());
        return;
    }
    shadows.stats.dropped = shadows.atlas.update(requests);
    std::erase_if(shadows.maps, [&shadows](const auto& light) { return shadows.atlas.find(light.first) == nullptr; });

    const Shader::LightShadowHeader header{.atlas = device.bindlessIndex(shadows.shadowMap),
                                           .samplerIndex = device.bindlessIndex(m_shadowSampler),
                                           .texelSize = 1.0F / static_cast<float>(sizes.size),
                                           .padding0 = 0};
    std::byte* const faces = device.mappedMemory(shadows.faceBuffers[frameSlot]).data();
    std::memcpy(faces, &header, sizeof(header));

    std::uint32_t faceCount = 0;
    for (std::size_t i = 0; i < grid.lights.size(); ++i)
    {
        const LightDesc& light = m_lights[grid.sources[i]];
        const std::uint64_t key = keyOf(grid.sources[i]);
        const ShadowPlacement* const placed = light.castShadows ? shadows.atlas.find(key) : nullptr;
        if (placed == nullptr)
        {
            continue;
        }
        const bool cube = usesCube(light);
        const float nearPlane = nearPlaneOf(light);
        grid.lights[i].shadow = {static_cast<float>(faceCount), std::max(light.size, 0.0F), cube ? 1.0F : 0.0F,
                                 nearPlane};
        ++shadows.stats.lights;

        // What the maps depend on besides the casters; a change of colour or brightness redraws nothing.
        std::uint64_t lightHash = hashOf(light.position, 14695981039346656037ULL);
        lightHash = hashOf(light.range, hashOf(nearPlane, hashOf(tangentOf(light), lightHash)));
        if (!cube)
        {
            lightHash = hashOf(light.direction, lightHash);
        }
        lightHash |= 1U; // 0 is "never drawn"
        const Math::Sphere reach =
            cube ? Math::Sphere{.center = light.position, .radius = light.range} : lightBounds(light);
        std::array<LightShadowMap, c_maxShadowFaces>& maps = shadows.maps[key];
        for (std::uint32_t face = 0; face < placed->faces; ++face, ++faceCount)
        {
            const ShadowTile& tile = placed->tiles[face];
            const FaceView faceView = faceViewOf(light, face);
            const Shader::LightShadowFace record{.tile = {static_cast<float>(tile.x), static_cast<float>(tile.y),
                                                          static_cast<float>(tile.size),
                                                          2.0F * tangentOf(light) / static_cast<float>(tile.size)},
                                                 .right = {faceView.right.x, faceView.right.y, faceView.right.z, 0.0F},
                                                 .up = {faceView.up.x, faceView.up.y, faceView.up.z, 0.0F}};
            std::memcpy(faces + sizeof(header) + faceCount * sizeof(record), &record, sizeof(record));

            LightShadowMap& map = maps[face];
            const bool moved = map.light != lightHash || map.tile != tile;
            if (moved)
            {
                map.light = lightHash;
                map.tile = tile;
                map.staticStale = true;
                map.stale = true;
            }
            // Which casters it sees is worked out again only when one of that kind changed somewhere in the scene.
            if (moved || map.seenStatics != m_staticHash)
            {
                const std::uint64_t seen = castersSeen(m_staticCasters, reach, faceView.frustum);
                map.staticStale = map.staticStale || seen != map.statics;
                map.stale = map.stale || map.staticStale;
                map.statics = seen;
                map.seenStatics = m_staticHash;
            }
            if (moved || map.seenMovables != m_movableHash)
            {
                const std::uint64_t seen = castersSeen(m_movableCasters, reach, faceView.frustum);
                map.stale = map.stale || seen != map.movables;
                map.movables = seen;
                map.seenMovables = m_movableHash;
            }
            if (map.stale)
            {
                const LightShadowDraw draw{.key = key,
                                           .face = face,
                                           .record = static_cast<std::uint32_t>(shadows.draws.size()),
                                           .tile = tile,
                                           .statics = map.staticStale,
                                           .movables = map.movables != 0};
                shadows.draws.push_back(draw);
                writeLightShadowDraw(view, frameSlot, constants, draw, light.position, faceView.relative,
                                     faceView.frustum);
            }
        }
    }
    shadows.stats.maps = faceCount;
    constants.lightShadows = device.bindlessIndex(shadows.faceBuffers[frameSlot]);
    shadows.frame = true;
}

void GpuScene::writeLightShadowDraw(const View& view, std::uint32_t frameSlot, const Shader::FrameConstants& constants,
                                    const LightShadowDraw& draw, const Math::Vec3& lightPosition,
                                    const Math::Mat4& relative, const Math::Frustum& frustum)
{
    using namespace DirectX;
    Rhi::IRhiDevice& device = m_device.device();
    const LightShadows& shadows = view.lightShadows;
    // (World - camera) → (world - light) → clip space → the square's part of the atlas's clip space.
    const auto atlasSize = static_cast<float>(shadows.atlas.settings().size);
    const auto size = static_cast<float>(draw.tile.size);
    const float scale = size / atlasSize;
    XMMATRIX toTile = XMMatrixScaling(scale, scale, 1.0F);
    toTile.r[3] = XMVectorSet((static_cast<float>(draw.tile.x) + size * 0.5F) / atlasSize * 2.0F - 1.0F,
                              1.0F - (static_cast<float>(draw.tile.y) + size * 0.5F) / atlasSize * 2.0F, 0.0F, 1.0F);
    const XMMATRIX toLight =
        XMMatrixTranslation(constants.cameraPosition.x - lightPosition.x, constants.cameraPosition.y - lightPosition.y,
                            constants.cameraPosition.z - lightPosition.z);
    Shader::FrameConstants caster = constants;
    XMStoreFloat4x4(&caster.viewProjectionRelative,
                    XMMatrixMultiply(toLight, XMMatrixMultiply(XMLoadFloat4x4(&relative), toTile)));
    caster.debugView = 0;
    caster.shadowBuffer = 0;
    std::memcpy(device.mappedMemory(shadows.frameBuffers[frameSlot]).data() + draw.record * sizeof(caster), &caster,
                sizeof(caster));
    const std::array<Shader::CullConstants, 2> culls{casterCull(view, constants, frustum, false),
                                                     casterCull(view, constants, frustum, true)};
    std::memcpy(device.mappedMemory(shadows.cullBuffers[frameSlot]).data() + draw.record * sizeof(culls), culls.data(),
                sizeof(culls));
}

void GpuScene::recordLightShadow(const View& view, Rhi::IRhiCommandList& list, const LightShadowDraw& draw,
                                 bool movables, std::uint32_t cullIndex, const Shader::PushConstants& push) const
{
    using Rhi::ResourceState;
    // The same draw lists for every map, used again as soon as the last one has been drawn from them.
    Shader::PushConstants cullPush{};
    cullPush.userData = cullIndex;
    cullPush.instance = draw.record * 2 + (movables ? 1U : 0U);
    list.barrier(view.shadowCountBuffer, ResourceState::ShaderWrite, ResourceState::CopyTarget);
    list.fillBuffer(view.shadowCountBuffer, 0);
    list.barrier(view.shadowCountBuffer, ResourceState::CopyTarget, ResourceState::ShaderWrite);
    list.setPipeline(m_pipelines.get(*m_cullPipeline));
    list.setPushConstants(cullPush);
    list.dispatch((static_cast<std::uint32_t>(m_instances.size()) + 63) / 64); // [numthreads(64, 1, 1)] in csCull
    list.barrier(view.shadowCountBuffer, ResourceState::ShaderWrite, ResourceState::IndirectArgs);
    list.barrier(view.shadowDrawBuffer, ResourceState::ShaderWrite, ResourceState::IndirectArgs);

    list.beginRendering(
        Rhi::RenderTargets{.depth = movables ? view.lightShadows.shadowMap : view.lightShadows.staticMap});
    list.setScissor(scissorOf(draw.tile));
    DrawPipelines casters = *m_shadowPipelines;
    casters.hasMeshLists = false;
    Shader::PushConstants castPush = push;
    castPush.frameBuffer = push.frameBuffer | (draw.record << 16U); // which FrameConstants in the buffer
    recordLists(view, list, casters, castPush, view.shadowDrawBuffer, view.shadowCountBuffer);
    list.endRendering();
    list.barrier(view.shadowCountBuffer, ResourceState::IndirectArgs, ResourceState::ShaderWrite);
    list.barrier(view.shadowDrawBuffer, ResourceState::IndirectArgs, ResourceState::ShaderWrite);
}

void GpuScene::fillLightShadow(Rhi::IRhiCommandList& list, Rhi::TextureHandle target, const ShadowTile& tile,
                               std::uint32_t source, bool clear) const
{
    list.beginRendering(Rhi::RenderTargets{.depth = target, .clearDepth = clear ? std::optional{0.0F} : std::nullopt});
    list.setScissor(scissorOf(tile));
    Shader::PushConstants push{};
    push.userData = source;
    list.setPipeline(m_pipelines.get(*m_copyDepthPipeline));
    list.setPushConstants(push);
    list.draw(3);
    list.endRendering();
}

void GpuScene::addLightShadowPasses(View& view, RenderGraph& graph, std::uint32_t frameSlot,
                                    const Shader::PushConstants& push)
{
    using Rhi::ResourceState;
    Rhi::IRhiDevice& device = m_device.device();
    LightShadows& shadows = view.lightShadows;
    shadows.staticResource = graph.import(shadows.staticMap, shadows.staticState, "Light shadows static");
    shadows.shadowResource = graph.import(shadows.shadowMap, shadows.shadowState, "Light shadow atlas");
    const std::uint32_t cullIndex = device.bindlessIndex(shadows.cullBuffers[frameSlot]);
    Shader::PushConstants castPush = push; // instances and meshes as for the camera
    castPush.frameBuffer = device.bindlessIndex(shadows.frameBuffers[frameSlot]);
    const View* const v = &view; // views live behind unique_ptrs, so the address is stable

    shadows.stats.staticDrawn = static_cast<std::uint32_t>(
        std::ranges::count_if(shadows.draws, [](const LightShadowDraw& draw) { return draw.statics; }));
    shadows.stats.mapsDrawn = static_cast<std::uint32_t>(shadows.draws.size());
    for (const LightShadowDraw& draw : shadows.draws)
    {
        LightShadowMap& map = shadows.maps.at(draw.key)[draw.face];
        map.staticStale = false; // drawn by this frame's passes
        map.stale = false;
    }

    const auto accesses = [&](GraphAccess target)
    {
        std::vector<GraphAccess> out = instanceReads();
        out.push_back({view.shadowCountResource, ResourceState::ShaderWrite}); // moved on and back for each map
        out.push_back({view.shadowDrawResource, ResourceState::ShaderWrite});
        out.push_back(target);
        return out;
    };
    // Every map in one pass each, not three passes a map as for the sun: a scene may have hundreds. A new atlas is
    // cleared whole first, so no square is ever read before it was written.
    graph.addPass({.name = "Light shadows: static",
                   .accesses = accesses({shadows.staticResource, ResourceState::DepthTarget}),
                   .record =
                       [this, v, cullIndex, castPush, draws = shadows.draws,
                        fresh = shadows.staticState == ResourceState::Undefined](Rhi::IRhiCommandList& list)
                   {
                       bool clear = fresh;
                       for (const LightShadowDraw& draw : draws)
                       {
                           if (draw.statics)
                           {
                               fillLightShadow(list, v->lightShadows.staticMap, draw.tile, 0, clear);
                               recordLightShadow(*v, list, draw, false, cullIndex, castPush);
                               clear = false;
                           }
                       }
                   },
                   .skipped = shadows.stats.staticDrawn == 0});
    std::vector<GraphAccess> finalAccesses = accesses({shadows.shadowResource, ResourceState::DepthTarget});
    finalAccesses.push_back({shadows.staticResource, ResourceState::ShaderRead});
    graph.addPass(
        {.name = "Light shadows",
         .accesses = std::move(finalAccesses),
         .record =
             [this, v, cullIndex, castPush, draws = shadows.draws, source = device.bindlessIndex(shadows.staticMap),
              fresh = shadows.shadowState == ResourceState::Undefined](Rhi::IRhiCommandList& list)
         {
             bool clear = fresh;
             for (const LightShadowDraw& draw : draws)
             {
                 fillLightShadow(list, v->lightShadows.shadowMap, draw.tile, source, clear);
                 clear = false;
                 if (draw.movables)
                 {
                     recordLightShadow(*v, list, draw, true, cullIndex, castPush);
                 }
             }
         },
         .skipped = shadows.draws.empty()});
}
} // namespace Meow2::Renderer
