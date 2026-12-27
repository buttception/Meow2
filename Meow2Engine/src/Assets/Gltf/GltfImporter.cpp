/// @file
/// @brief glTF 2.0 import through cgltf: files through the VFS, conversion to left-handed space.

#include "Meow2/Assets/Gltf/GltfImporter.h"

#include "Assets/LibraryMemory.h"
#include "Meow2/Core/Jobs/JobSystem.h"
#include "Meow2/Core/Memory/MemTag.h"
#include "Meow2/Math/Scalar.h"

#include <cgltf.h>
#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace Meow2::Assets
{
namespace
{
/// @brief Extensions a file may require that the importer can't honour: their data is unreadable without them.
constexpr std::array<std::string_view, 4> c_unsupportedRequired{"KHR_draco_mesh_compression", "EXT_meshopt_compression",
                                                                "KHR_texture_basisu", "EXT_texture_webp"};

/// @brief Extensions a file may require that the importer reads: nothing to warn about.
constexpr std::array<std::string_view, 9> c_imported{
    "KHR_lights_punctual",        "KHR_materials_clearcoat", "KHR_materials_emissive_strength",
    "KHR_materials_ior",          "KHR_materials_sheen",     "KHR_materials_specular",
    "KHR_materials_transmission", "KHR_materials_volume",    "KHR_texture_transform"};

void* cgltfAllocate(void* /*user*/, cgltf_size size)
{
    return libraryAllocate(size == 0 ? 1 : size);
}

void cgltfFree(void* /*user*/, void* memory)
{
    libraryFree(memory);
}

/// @brief cgltf's file reader: every buffer it loads comes through the engine's file system.
cgltf_result readThroughVfs(const cgltf_memory_options* memory, const cgltf_file_options* file, const char* path,
                            cgltf_size* size, void** data)
{
    const auto* files = static_cast<const FileSystem::FileSystem*>(file->user_data);
    Result<std::vector<std::byte>> bytes = files->readFile(path);
    if (!bytes)
    {
        return bytes.error().code == ErrorCode::NotFound ? cgltf_result_file_not_found : cgltf_result_io_error;
    }
    void* copy = memory->alloc_func(memory->user_data, std::max<std::size_t>(bytes->size(), 1));
    if (copy == nullptr)
    {
        return cgltf_result_out_of_memory;
    }
    std::memcpy(copy, bytes->data(), bytes->size());
    *size = bytes->size();
    *data = copy;
    return cgltf_result_success;
}

void releaseThroughVfs(const cgltf_memory_options* memory, const cgltf_file_options* /*file*/, void* data)
{
    memory->free_func(memory->user_data, data);
}

/// @brief Turns a cgltf result into an engine error.
Error toError(cgltf_result result, std::string_view path)
{
    switch (result)
    {
        case cgltf_result_file_not_found:
            return Error{ErrorCode::NotFound, std::format("{}: a file it needs wasn't found", path)};
        case cgltf_result_io_error:
            return Error{ErrorCode::IoError, std::format("{}: a file couldn't be read", path)};
        case cgltf_result_out_of_memory:
            return Error{ErrorCode::OutOfMemory, std::format("{}: out of memory", path)};
        case cgltf_result_legacy_gltf:
            return Error{ErrorCode::Unsupported, std::format("{}: glTF 1.0 isn't supported, only 2.0", path)};
        default:
            return Error{ErrorCode::ParseError, std::format("{}: not a valid glTF 2.0 file", path)};
    }
}

/// @brief Frees cgltf's data when it goes out of scope.
struct CgltfDataDeleter
{
    void operator()(cgltf_data* data) const
    {
        cgltf_free(data);
    }
};

/// @brief The folder part of a virtual path, with its trailing slash; empty for a bare file name.
std::string folderOf(std::string_view path)
{
    const std::size_t slash = path.find_last_of('/');
    return slash == std::string_view::npos ? std::string{} : std::string{path.substr(0, slash + 1)};
}

/// @brief Index of an element of a cgltf array, from a pointer into it.
template <class T>
std::int32_t indexIn(const T* element, const T* first)
{
    return element == nullptr ? -1 : static_cast<std::int32_t>(element - first);
}

/// @brief The bytes of an image, wherever the file keeps them: a buffer view (`.glb`), a data URI, or a file.
Result<std::vector<std::byte>> imageBytes(const cgltf_image& image, const cgltf_options& options,
                                          const FileSystem::FileSystem& files, const std::string& folder)
{
    if (image.buffer_view != nullptr)
    {
        const cgltf_buffer_view& view = *image.buffer_view;
        if (view.buffer == nullptr || view.buffer->data == nullptr)
        {
            return fail(ErrorCode::ParseError, "its buffer has no data");
        }
        const auto* first = static_cast<const std::byte*>(view.buffer->data) + view.offset;
        return std::vector<std::byte>(first, first + view.size);
    }
    if (image.uri == nullptr)
    {
        return fail(ErrorCode::ParseError, "it has neither a URI nor a buffer view");
    }
    const std::string_view uri = image.uri;
    if (uri.starts_with("data:"))
    {
        const std::size_t comma = uri.find(',');
        if (comma == std::string_view::npos || !uri.substr(0, comma).ends_with(";base64"))
        {
            return fail(ErrorCode::ParseError, "only base64 data URIs are supported");
        }
        const std::string_view base64 = uri.substr(comma + 1);
        const std::size_t padding = base64.ends_with("==") ? 2 : (base64.ends_with('=') ? 1 : 0);
        const std::size_t size = base64.size() / 4 * 3 - padding;
        void* decoded = nullptr;
        if (cgltf_load_buffer_base64(&options, size, base64.data(), &decoded) != cgltf_result_success)
        {
            return fail(ErrorCode::ParseError, "its data URI isn't valid base64");
        }
        const auto* first = static_cast<const std::byte*>(decoded);
        std::vector<std::byte> bytes(first, first + size);
        libraryFree(decoded);
        return bytes;
    }
    // A relative URI, percent-encoded (spaces in file names are %20).
    std::string decoded{uri};
    decoded.resize(cgltf_decode_uri(decoded.data()));
    return files.readFile(folder + decoded);
}

/// @brief Reads every element of an accessor as `components` floats each (normalised integers become 0..1 or -1..1).
std::vector<float> unpackFloats(const cgltf_accessor& accessor, std::size_t components)
{
    std::vector<float> floats(accessor.count * components);
    cgltf_accessor_unpack_floats(&accessor, floats.data(), floats.size());
    return floats;
}

std::vector<Math::Vec2> toVec2(const std::vector<float>& floats)
{
    std::vector<Math::Vec2> values(floats.size() / 2);
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        values[i] = Math::Vec2{floats[i * 2], floats[i * 2 + 1]};
    }
    return values;
}

std::vector<Math::Vec3> toVec3(const std::vector<float>& floats)
{
    std::vector<Math::Vec3> values(floats.size() / 3);
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        values[i] = Math::Vec3{floats[i * 3], floats[i * 3 + 1], floats[i * 3 + 2]};
    }
    return values;
}

std::vector<Math::Vec4> toVec4(const std::vector<float>& floats)
{
    std::vector<Math::Vec4> values(floats.size() / 4);
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        values[i] = Math::Vec4{floats[i * 4], floats[i * 4 + 1], floats[i * 4 + 2], floats[i * 4 + 3]};
    }
    return values;
}

/// @brief Normals from the triangles, weighted by area, for primitives the file gives none.
///
/// Runs in glTF's right-handed space, before the mirror: counter-clockwise triangles, so (b - a) × (c - a) points out
/// of the front face.
std::vector<Math::Vec3> computeNormals(const std::vector<Math::Vec3>& positions,
                                       const std::vector<std::uint32_t>& indices)
{
    using namespace DirectX;
    std::vector<XMFLOAT3> sums(positions.size(), XMFLOAT3{0.0F, 0.0F, 0.0F});
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3)
    {
        const XMVECTOR a = XMLoadFloat3(&positions[indices[i]]);
        const XMVECTOR b = XMLoadFloat3(&positions[indices[i + 1]]);
        const XMVECTOR c = XMLoadFloat3(&positions[indices[i + 2]]);
        const XMVECTOR face = XMVector3Cross(XMVectorSubtract(b, a), XMVectorSubtract(c, a));
        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            XMFLOAT3& sum = sums[indices[i + corner]];
            XMStoreFloat3(&sum, XMVectorAdd(XMLoadFloat3(&sum), face));
        }
    }
    std::vector<Math::Vec3> normals(positions.size());
    for (std::size_t i = 0; i < sums.size(); ++i)
    {
        const XMVECTOR sum = XMLoadFloat3(&sums[i]);
        const bool degenerate = XMVectorGetX(XMVector3LengthSq(sum)) < 1e-20F;
        XMStoreFloat3(&normals[i], degenerate ? XMVectorSet(0.0F, 1.0F, 0.0F, 0.0F) : XMVector3Normalize(sum));
    }
    return normals;
}

/// @brief Tangents from the UVs (Lengyel's method), for primitives the file gives none.
///
/// Runs in glTF's right-handed space. The tangent follows +U; the sign makes cross(normal, tangent) × w point the way
/// glTF's normal maps expect +Y: towards decreasing V (V runs down the image). Not bit-identical to MikkTSpace, which
/// glTF recommends, but the same directions.
std::vector<Math::Vec4> computeTangents(const std::vector<Math::Vec3>& positions,
                                        const std::vector<Math::Vec3>& normals, const std::vector<Math::Vec2>& uvs,
                                        const std::vector<std::uint32_t>& indices)
{
    using namespace DirectX;
    std::vector<XMFLOAT3> alongU(positions.size(), XMFLOAT3{0.0F, 0.0F, 0.0F});
    std::vector<XMFLOAT3> alongV(positions.size(), XMFLOAT3{0.0F, 0.0F, 0.0F});
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3)
    {
        const std::uint32_t ia = indices[i];
        const std::uint32_t ib = indices[i + 1];
        const std::uint32_t ic = indices[i + 2];
        const XMVECTOR edge1 = XMVectorSubtract(XMLoadFloat3(&positions[ib]), XMLoadFloat3(&positions[ia]));
        const XMVECTOR edge2 = XMVectorSubtract(XMLoadFloat3(&positions[ic]), XMLoadFloat3(&positions[ia]));
        const float du1 = uvs[ib].x - uvs[ia].x;
        const float dv1 = uvs[ib].y - uvs[ia].y;
        const float du2 = uvs[ic].x - uvs[ia].x;
        const float dv2 = uvs[ic].y - uvs[ia].y;
        const float determinant = du1 * dv2 - du2 * dv1;
        if (std::abs(determinant) < 1e-12F)
        {
            continue; // no UV area: the triangle says nothing about directions
        }
        const float r = 1.0F / determinant;
        const XMVECTOR u = XMVectorScale(XMVectorSubtract(XMVectorScale(edge1, dv2), XMVectorScale(edge2, dv1)), r);
        const XMVECTOR v = XMVectorScale(XMVectorSubtract(XMVectorScale(edge2, du1), XMVectorScale(edge1, du2)), r);
        for (const std::uint32_t corner : {ia, ib, ic})
        {
            XMStoreFloat3(&alongU[corner], XMVectorAdd(XMLoadFloat3(&alongU[corner]), u));
            XMStoreFloat3(&alongV[corner], XMVectorAdd(XMLoadFloat3(&alongV[corner]), v));
        }
    }
    std::vector<Math::Vec4> tangents(positions.size());
    for (std::size_t i = 0; i < positions.size(); ++i)
    {
        const XMVECTOR n = XMLoadFloat3(&normals[i]);
        // Gram-Schmidt: the part of +U perpendicular to the normal.
        XMVECTOR t = XMVectorSubtract(XMLoadFloat3(&alongU[i]),
                                      XMVectorScale(n, XMVectorGetX(XMVector3Dot(n, XMLoadFloat3(&alongU[i])))));
        if (XMVectorGetX(XMVector3LengthSq(t)) < 1e-20F)
        {
            // No usable UVs: any direction perpendicular to the normal.
            const XMVECTOR axis = std::abs(normals[i].x) < 0.9F ? XMVectorSet(1.0F, 0.0F, 0.0F, 0.0F)
                                                                : XMVectorSet(0.0F, 1.0F, 0.0F, 0.0F);
            t = XMVector3Cross(n, axis);
        }
        t = XMVector3Normalize(t);
        // +Y of the normal map points towards decreasing V.
        const float handedness =
            XMVectorGetX(XMVector3Dot(XMVector3Cross(n, t), XMVectorNegate(XMLoadFloat3(&alongV[i])))) < 0.0F ? -1.0F
                                                                                                              : 1.0F;
        XMFLOAT3 stored{};
        XMStoreFloat3(&stored, t);
        tangents[i] = Math::Vec4{stored.x, stored.y, stored.z, handedness};
    }
    return tangents;
}

/// @brief Each vertex's joints and weights from the file's JOINTS_n and WEIGHTS_n: the four largest, scaled to add up
///        to 1, largest first. A vertex without any follows joint 0.
/// @param joints  One accessor per set of four; null where the file has none.
/// @param weights The same.
/// @param count   Vertices.
/// @param dropped Set when a vertex had more than four.
std::vector<ImportedInfluences> importInfluences(const std::vector<const cgltf_accessor*>& joints,
                                                 const std::vector<const cgltf_accessor*>& weights, std::size_t count,
                                                 bool& dropped)
{
    std::vector<std::pair<std::vector<float>, std::vector<float>>> sets;
    for (std::size_t set = 0; set < std::min(joints.size(), weights.size()); ++set)
    {
        if (joints[set] != nullptr && weights[set] != nullptr && joints[set]->count == count &&
            weights[set]->count == count)
        {
            // Joint indices are whole numbers of at most 16 bits, which floats hold exactly.
            sets.emplace_back(unpackFloats(*joints[set], 4), unpackFloats(*weights[set], 4));
        }
    }
    if (sets.empty())
    {
        return {};
    }
    std::vector<ImportedInfluences> out(count);
    std::vector<std::pair<float, std::uint16_t>> found; // weight, joint
    for (std::size_t vertex = 0; vertex < count; ++vertex)
    {
        found.clear();
        for (const auto& [setJoints, setWeights] : sets)
        {
            for (std::size_t i = vertex * 4; i < vertex * 4 + 4; ++i)
            {
                if (setWeights[i] > 0.0F)
                {
                    found.emplace_back(setWeights[i], static_cast<std::uint16_t>(setJoints[i]));
                }
            }
        }
        std::ranges::stable_sort(found, std::greater{}, &std::pair<float, std::uint16_t>::first);
        if (found.size() > 4)
        {
            dropped = true;
            found.resize(4);
        }
        float sum = 0.0F;
        for (const auto& [weight, joint] : found)
        {
            sum += weight;
        }
        ImportedInfluences& influences = out[vertex];
        influences.weights[0] = found.empty() ? 1.0F : 0.0F;
        for (std::size_t i = 0; i < found.size(); ++i)
        {
            influences.weights[i] = found[i].first / sum;
            influences.joints[i] = found[i].second;
        }
    }
    return out;
}

/// @brief One of a morph target's streams, mirrored like the vertices; empty when it's missing.
std::vector<Math::Vec3> importDeltas(const cgltf_morph_target& target, cgltf_attribute_type type, std::size_t count)
{
    for (std::size_t i = 0; i < target.attributes_count; ++i)
    {
        const cgltf_attribute& attribute = target.attributes[i];
        if (attribute.type == type && attribute.index == 0 && attribute.data != nullptr &&
            attribute.data->count == count)
        {
            std::vector<Math::Vec3> deltas = toVec3(unpackFloats(*attribute.data, 3));
            for (Math::Vec3& delta : deltas)
            {
                delta.x = -delta.x;
            }
            return deltas;
        }
    }
    return {};
}

/// @brief Imports one triangle primitive, converted to left-handed space.
/// @param droppedInfluences Set when a vertex had more than four joints.
ImportedPrimitive importPrimitive(const cgltf_primitive& primitive, const cgltf_data& data, bool& droppedInfluences)
{
    ImportedPrimitive out;
    const cgltf_accessor* positions = nullptr;
    const cgltf_accessor* normals = nullptr;
    const cgltf_accessor* tangents = nullptr;
    const cgltf_accessor* uvs = nullptr;
    const cgltf_accessor* colors = nullptr;
    std::vector<const cgltf_accessor*> joints;
    std::vector<const cgltf_accessor*> weights;
    const auto addSet = [](std::vector<const cgltf_accessor*>& sets, const cgltf_attribute& attribute)
    {
        // The index comes from the file; real ones have one or two sets.
        if (attribute.index >= 0 && attribute.index < 8)
        {
            const auto set = static_cast<std::size_t>(attribute.index);
            sets.resize(std::max(sets.size(), set + 1), nullptr);
            sets[set] = attribute.data;
        }
    };
    for (std::size_t i = 0; i < primitive.attributes_count; ++i)
    {
        const cgltf_attribute& attribute = primitive.attributes[i];
        switch (attribute.type)
        {
            case cgltf_attribute_type_position:
                positions = attribute.data;
                break;
            case cgltf_attribute_type_normal:
                normals = attribute.data;
                break;
            case cgltf_attribute_type_tangent:
                tangents = attribute.data;
                break;
            case cgltf_attribute_type_texcoord:
                uvs = attribute.index == 0 ? attribute.data : uvs;
                break;
            case cgltf_attribute_type_color:
                colors = attribute.index == 0 ? attribute.data : colors;
                break;
            case cgltf_attribute_type_joints:
                addSet(joints, attribute);
                break;
            case cgltf_attribute_type_weights:
                addSet(weights, attribute);
                break;
            default:
                break;
        }
    }
    if (positions == nullptr || positions->count == 0)
    {
        return out;
    }
    const std::size_t count = positions->count;
    out.positions = toVec3(unpackFloats(*positions, 3));
    if (normals != nullptr && normals->count == count)
    {
        out.normals = toVec3(unpackFloats(*normals, 3));
    }
    out.uvs = uvs != nullptr && uvs->count == count ? toVec2(unpackFloats(*uvs, 2)) : std::vector<Math::Vec2>(count);
    if (colors != nullptr && colors->count == count)
    {
        // RGB or RGBA; RGB colours are opaque.
        const std::size_t components = cgltf_num_components(colors->type);
        const std::vector<float> floats = unpackFloats(*colors, components);
        out.colors.resize(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            const float* c = &floats[i * components];
            out.colors[i] = Math::Color{c[0], c[1], c[2], components == 4 ? c[3] : 1.0F};
        }
    }
    if (primitive.indices != nullptr)
    {
        out.indices.resize(primitive.indices->count);
        cgltf_accessor_unpack_indices(primitive.indices, out.indices.data(), sizeof(std::uint32_t), out.indices.size());
    }
    else
    {
        out.indices.resize(count);
        for (std::uint32_t i = 0; i < out.indices.size(); ++i)
        {
            out.indices[i] = i;
        }
    }
    out.indices.resize(out.indices.size() / 3 * 3);

    // Missing normals and tangents are made in glTF's space, before the conversion below, so they're converted exactly
    // like ones read from the file.
    if (out.normals.empty())
    {
        out.normals = computeNormals(out.positions, out.indices);
    }
    out.tangents = tangents != nullptr && tangents->count == count
                       ? toVec4(unpackFloats(*tangents, 4))
                       : computeTangents(out.positions, out.normals, out.uvs, out.indices);

    // Right-handed → left-handed: mirror X. The picture on screen stays the same, so front faces still look counter-
    // clockwise there (glTF's rule); the engine's rule is clockwise, so each triangle's winding is swapped. A mirror
    // flips cross products, so the bitangent sign flips too, keeping bitangent = cross(normal, tangent) × w.
    for (Math::Vec3& position : out.positions)
    {
        position.x = -position.x;
    }
    for (Math::Vec3& normal : out.normals)
    {
        normal.x = -normal.x;
    }
    for (Math::Vec4& tangent : out.tangents)
    {
        tangent.x = -tangent.x;
        tangent.w = tangent.w < 0.0F ? 1.0F : -1.0F;
    }
    for (std::size_t i = 0; i + 2 < out.indices.size(); i += 3)
    {
        std::swap(out.indices[i + 1], out.indices[i + 2]);
    }

    Math::Vec3 low{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                   std::numeric_limits<float>::max()};
    Math::Vec3 high{-low.x, -low.y, -low.z};
    for (const Math::Vec3& position : out.positions)
    {
        low = {std::min(low.x, position.x), std::min(low.y, position.y), std::min(low.z, position.z)};
        high = {std::max(high.x, position.x), std::max(high.y, position.y), std::max(high.z, position.z)};
    }
    out.bounds.center = {(low.x + high.x) * 0.5F, (low.y + high.y) * 0.5F, (low.z + high.z) * 0.5F};
    out.bounds.extents = {(high.x - low.x) * 0.5F, (high.y - low.y) * 0.5F, (high.z - low.z) * 0.5F};
    out.material = indexIn(primitive.material, data.materials);
    out.influences = importInfluences(joints, weights, count, droppedInfluences);
    for (std::size_t i = 0; i < primitive.targets_count; ++i)
    {
        out.morphs.push_back({.positions = importDeltas(primitive.targets[i], cgltf_attribute_type_position, count),
                              .normals = importDeltas(primitive.targets[i], cgltf_attribute_type_normal, count),
                              .tangents = importDeltas(primitive.targets[i], cgltf_attribute_type_tangent, count)});
    }
    return out;
}

/// @brief A glTF matrix in left-handed space: S × M × S, where S mirrors X.
Math::Mat4 mirrored(const float* m)
{
    // glTF stores column-major matrices for column vectors; read as rows, that's the row-vector matrix the engine uses.
    Math::Mat4 rows{};
    std::memcpy(&rows.m[0][0], m, sizeof(rows.m));
    for (int row = 0; row < 4; ++row)
    {
        for (int column = 0; column < 4; ++column)
        {
            if ((row == 0) != (column == 0)) // exactly one X: negated by the mirror on one side
            {
                rows.m[row][column] = -rows.m[row][column];
            }
        }
    }
    return rows;
}

/// @brief A node's local transform in left-handed space.
std::optional<Math::Transform> localTransform(const cgltf_node& node)
{
    std::array<float, 16> m{};
    cgltf_node_transform_local(&node, m.data());
    const Math::Mat4 local = mirrored(m.data());
    return Math::fromMatrix(DirectX::XMLoadFloat4x4(&local));
}

/// @brief A skin whose joints are our nodes.
ImportedSkin importSkin(const cgltf_skin& skin, const cgltf_data& data, const std::vector<std::int32_t>& nodeIndexOf,
                        std::vector<std::string>& warnings)
{
    ImportedSkin out;
    out.name = skin.name != nullptr ? skin.name : "";
    std::vector<float> matrices;
    if (skin.inverse_bind_matrices != nullptr)
    {
        matrices = unpackFloats(*skin.inverse_bind_matrices, 16);
    }
    bool outside = false;
    for (std::size_t i = 0; i < skin.joints_count; ++i)
    {
        const std::int32_t joint = nodeIndexOf[static_cast<std::size_t>(skin.joints[i] - data.nodes)];
        outside = outside || joint < 0;
        out.joints.push_back(joint);
        Math::Mat4 inverseBind{};
        DirectX::XMStoreFloat4x4(&inverseBind, DirectX::XMMatrixIdentity()); // the spec's default
        out.inverseBinds.push_back(matrices.size() >= (i + 1) * 16 ? mirrored(&matrices[i * 16]) : inverseBind);
    }
    if (outside)
    {
        warnings.push_back(
            std::format("skin '{}': some of its joints aren't in the scene; they stay at rest", out.name));
    }
    return out;
}

/// @brief A camera in the engine's terms. glTF cameras look along −Z; the node's mirrored transform turns that into
///        the engine's +Z (see ImportedCamera), so only the lens is converted here.
ImportedCamera importCamera(const cgltf_camera& camera)
{
    ImportedCamera out;
    out.name = camera.name != nullptr ? camera.name : "";
    if (camera.type == cgltf_camera_type_orthographic)
    {
        out.perspective = false;
        out.halfHeight = camera.data.orthographic.ymag;
        out.nearZ = camera.data.orthographic.znear;
        out.farZ = camera.data.orthographic.zfar;
    }
    else
    {
        out.verticalFov = camera.data.perspective.yfov;
        out.nearZ = camera.data.perspective.znear;
        out.farZ = camera.data.perspective.has_zfar != 0 ? camera.data.perspective.zfar : 0.0F;
    }
    return out;
}

/// @brief A point or spot light in the engine's terms (ImportedLight says what's kept as it is).
ImportedLight importLight(const cgltf_light& light)
{
    // A light without a range is infinite in glTF. Ours ends where it would add next to nothing to the picture.
    constexpr float c_faintest = 0.02F;
    constexpr float c_longestRange = 1000.0F;
    ImportedLight out;
    out.name = light.name != nullptr ? light.name : "";
    out.spot = light.type == cgltf_light_type_spot;
    out.color = Math::Color{light.color[0], light.color[1], light.color[2], 1.0F};
    out.intensity = std::max(light.intensity, 0.0F);
    out.range =
        light.range > 0.0F ? light.range : std::clamp(std::sqrt(out.intensity / c_faintest), 0.1F, c_longestRange);
    out.innerAngle = light.spot_inner_cone_angle;
    out.outerAngle = light.spot_outer_cone_angle;
    return out;
}

/// @brief An animation's channels on nodes of the imported scene, in left-handed space. Channels on other nodes are
///        skipped.
/// @return The animation, or nothing if no channel is left.
std::optional<ImportedAnimation> importAnimation(const cgltf_animation& animation, const cgltf_data& data,
                                                 const std::vector<std::int32_t>& nodeIndexOf,
                                                 std::vector<std::string>& warnings)
{
    ImportedAnimation out;
    out.name = animation.name != nullptr ? animation.name : "";
    for (std::size_t c = 0; c < animation.channels_count; ++c)
    {
        const cgltf_animation_channel& channel = animation.channels[c];
        const cgltf_animation_sampler* sampler = channel.sampler;
        if (channel.target_node == nullptr || sampler == nullptr || sampler->input == nullptr ||
            sampler->output == nullptr)
        {
            continue;
        }
        const std::int32_t node = nodeIndexOf[static_cast<std::size_t>(channel.target_node - data.nodes)];
        if (node < 0)
        {
            continue; // a node outside the imported scene
        }
        ImportedChannel outChannel;
        outChannel.node = node;
        std::size_t components = 3;
        switch (channel.target_path)
        {
            case cgltf_animation_path_type_translation:
                outChannel.path = AnimationPath::Translation;
                break;
            case cgltf_animation_path_type_rotation:
                outChannel.path = AnimationPath::Rotation;
                components = 4;
                break;
            case cgltf_animation_path_type_scale:
                outChannel.path = AnimationPath::Scale;
                break;
            case cgltf_animation_path_type_weights:
                outChannel.path = AnimationPath::Weights;
                components = 1;
                break;
            default:
                continue; // an extension's
        }
        switch (sampler->interpolation)
        {
            case cgltf_interpolation_type_step:
                outChannel.interpolation = AnimationInterpolation::Step;
                break;
            case cgltf_interpolation_type_cubic_spline:
                outChannel.interpolation = AnimationInterpolation::CubicSpline;
                break;
            default:
                outChannel.interpolation = AnimationInterpolation::Linear;
                break;
        }
        outChannel.times = unpackFloats(*sampler->input, 1);
        std::vector<float> values = unpackFloats(*sampler->output, components);
        const std::size_t perKey = outChannel.interpolation == AnimationInterpolation::CubicSpline ? 3 : 1;
        if (outChannel.path == AnimationPath::Weights && channel.target_node->mesh != nullptr &&
            channel.target_node->mesh->primitives_count > 0)
        {
            components = channel.target_node->mesh->primitives[0].targets_count; // one value per target
        }
        if (outChannel.times.empty() || components == 0 ||
            values.size() != outChannel.times.size() * perKey * components)
        {
            warnings.push_back(
                std::format("animation '{}': channel {} has mismatched keyframes; skipped", out.name, c));
            continue;
        }
        out.duration = std::max(out.duration, outChannel.times.back());
        if (outChannel.path == AnimationPath::Weights)
        {
            outChannel.weights = std::move(values);
            out.channels.push_back(std::move(outChannel));
            continue;
        }
        outChannel.values.reserve(values.size() / components);
        for (std::size_t v = 0; v < values.size(); v += components)
        {
            // Mirroring X (S × M × S, like node transforms): positions negate x; a rotation's axis is mirrored and its
            // angle reversed, which negates the quaternion's y and z. Scale is unchanged. Tangents are linear in the
            // values, so they convert the same way.
            if (outChannel.path == AnimationPath::Rotation)
            {
                outChannel.values.push_back({values[v], -values[v + 1], -values[v + 2], values[v + 3]});
            }
            else if (outChannel.path == AnimationPath::Translation)
            {
                outChannel.values.push_back({-values[v], values[v + 1], values[v + 2], 0.0F});
            }
            else
            {
                outChannel.values.push_back({values[v], values[v + 1], values[v + 2], 0.0F});
            }
        }
        out.channels.push_back(std::move(outChannel));
    }
    if (out.channels.empty())
    {
        return std::nullopt;
    }
    return out;
}

/// @brief The index of refraction standing in for KHR_materials_ior's special 0: reflects 99.6 % face on.
constexpr float c_fullReflectionIor = 1000.0F;

/// @brief From this attenuation distance on, a volume counts as clear.
constexpr float c_clearDistance = 1e9F;

/// @brief Fills a material from cgltf's.
ImportedMaterial importMaterial(const cgltf_material& material, const cgltf_data& data,
                                std::vector<std::string>& warnings)
{
    ImportedMaterial out;
    out.name = material.name != nullptr ? material.name : "";
    const auto textureOf = [&data, &warnings, &out](const cgltf_texture_view& view, std::string_view slot)
    {
        if (view.texture == nullptr || view.texture->image == nullptr)
        {
            return ImportedTexture{};
        }
        if (view.texcoord != 0)
        {
            warnings.push_back(
                std::format("material '{}': {} uses UV set {}; only set 0 is imported", out.name, slot, view.texcoord));
        }
        ImportedTexture texture{.image = indexIn(view.texture->image, data.images),
                                .sampler = indexIn(view.texture->sampler, data.samplers)};
        if (view.has_transform)
        {
            // KHR_texture_transform. UVs aren't touched by the handedness conversion (only positions and normals
            // are), so the values apply as they are.
            const cgltf_texture_transform& transform = view.transform;
            texture.offset = {transform.offset[0], transform.offset[1]};
            texture.rotation = transform.rotation;
            texture.scale = {transform.scale[0], transform.scale[1]};
            if (transform.has_texcoord && transform.texcoord != 0)
            {
                warnings.push_back(std::format("material '{}': {}'s texture transform uses UV set {}; only set 0 is "
                                               "imported",
                                               out.name, slot, transform.texcoord));
            }
        }
        return texture;
    };
    if (material.has_pbr_metallic_roughness)
    {
        const cgltf_pbr_metallic_roughness& pbr = material.pbr_metallic_roughness;
        out.baseColorFactor = {pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2],
                               pbr.base_color_factor[3]};
        out.baseColor = textureOf(pbr.base_color_texture, "base colour");
        out.metallicFactor = pbr.metallic_factor;
        out.roughnessFactor = pbr.roughness_factor;
        out.metallicRoughness = textureOf(pbr.metallic_roughness_texture, "metallic-roughness");
    }
    out.normal = textureOf(material.normal_texture, "normal");
    out.normalScale = material.normal_texture.scale;
    out.occlusion = textureOf(material.occlusion_texture, "occlusion");
    out.occlusionStrength = material.occlusion_texture.scale;
    out.emissive = textureOf(material.emissive_texture, "emissive");
    out.emissiveFactor = {material.emissive_factor[0], material.emissive_factor[1], material.emissive_factor[2], 1.0F};
    out.alphaMode = material.alpha_mode == cgltf_alpha_mode_mask    ? AlphaMode::Mask
                    : material.alpha_mode == cgltf_alpha_mode_blend ? AlphaMode::Blend
                                                                    : AlphaMode::Opaque;
    out.alphaCutoff = material.alpha_cutoff;
    out.doubleSided = material.double_sided != 0;
    if (material.has_emissive_strength)
    {
        // The emissive colour may already be brighter than 1, so the strength needs no value of its own.
        const float strength = std::max(material.emissive_strength.emissive_strength, 0.0F);
        out.emissiveFactor.r *= strength;
        out.emissiveFactor.g *= strength;
        out.emissiveFactor.b *= strength;
    }
    if (material.has_clearcoat)
    {
        const cgltf_clearcoat& coat = material.clearcoat;
        out.clearCoat = Math::saturate(coat.clearcoat_factor);
        out.clearCoatTexture = textureOf(coat.clearcoat_texture, "clear coat");
        out.clearCoatRoughness = Math::saturate(coat.clearcoat_roughness_factor);
        out.clearCoatRoughnessTexture = textureOf(coat.clearcoat_roughness_texture, "clear coat roughness");
        out.clearCoatNormal = textureOf(coat.clearcoat_normal_texture, "clear coat normal");
        out.clearCoatNormalScale = coat.clearcoat_normal_texture.scale;
    }
    if (material.has_sheen)
    {
        const cgltf_sheen& sheen = material.sheen;
        out.sheenColor = {sheen.sheen_color_factor[0], sheen.sheen_color_factor[1], sheen.sheen_color_factor[2], 1.0F};
        out.sheenColorTexture = textureOf(sheen.sheen_color_texture, "sheen colour");
        out.sheenRoughness = Math::saturate(sheen.sheen_roughness_factor);
        out.sheenRoughnessTexture = textureOf(sheen.sheen_roughness_texture, "sheen roughness");
    }
    if (material.has_specular)
    {
        const cgltf_specular& specular = material.specular;
        out.specular = Math::saturate(specular.specular_factor);
        out.specularTexture = textureOf(specular.specular_texture, "specular");
        out.specularColor = {specular.specular_color_factor[0], specular.specular_color_factor[1],
                             specular.specular_color_factor[2], 1.0F};
        out.specularColorTexture = textureOf(specular.specular_color_texture, "specular colour");
    }
    if (material.has_ior)
    {
        // 0 is the extension's way of asking for full reflections (files converted from specular-glossiness).
        out.ior = material.ior.ior <= 0.0F ? c_fullReflectionIor : std::max(material.ior.ior, 1.0F);
    }
    if (material.has_transmission)
    {
        out.transmission = Math::saturate(material.transmission.transmission_factor);
        out.transmissionTexture = textureOf(material.transmission.transmission_texture, "transmission");
    }
    if (material.has_volume)
    {
        const cgltf_volume& volume = material.volume;
        out.thickness = std::max(volume.thickness_factor, 0.0F);
        out.thicknessTexture = textureOf(volume.thickness_texture, "thickness");
        out.attenuationColor = {volume.attenuation_color[0], volume.attenuation_color[1], volume.attenuation_color[2],
                                1.0F};
        // Without a distance, light goes on forever: cgltf says so with the largest float, we with 0.
        const bool clear = volume.attenuation_distance <= 0.0F || volume.attenuation_distance >= c_clearDistance;
        out.attenuationDistance = clear ? 0.0F : volume.attenuation_distance;
    }
    return out;
}
} // namespace

Result<ImportedModel> importGltf(const FileSystem::FileSystem& files, std::string_view path, Log::Logger& log,
                                 Jobs::JobSystem* jobs)
{
    const Memory::MemTagScope tag{Memory::MemTag::Assets};
    Result<std::vector<std::byte>> file = files.readFile(path);
    if (!file)
    {
        return Unexpected<Error>{file.error()};
    }

    cgltf_options options{};
    options.memory.alloc_func = cgltfAllocate;
    options.memory.free_func = cgltfFree;
    options.file.read = readThroughVfs;
    options.file.release = releaseThroughVfs;
    options.file.user_data = const_cast<FileSystem::FileSystem*>(&files); // only read: cgltf's user data isn't const
    cgltf_data* parsed = nullptr;
    // A .glb keeps pointing into `file` for its binary chunk, so `file` outlives `data`.
    if (const cgltf_result result = cgltf_parse(&options, file->data(), file->size(), &parsed);
        result != cgltf_result_success)
    {
        return Unexpected<Error>{toError(result, path)};
    }
    const std::unique_ptr<cgltf_data, CgltfDataDeleter> data{parsed};

    for (std::size_t i = 0; i < data->extensions_required_count; ++i)
    {
        const std::string_view extension = data->extensions_required[i];
        if (std::ranges::find(c_unsupportedRequired, extension) != c_unsupportedRequired.end())
        {
            return fail(ErrorCode::Unsupported, std::format("{}: requires {}, which isn't supported", path, extension));
        }
    }
    const std::string pathString{path};
    if (const cgltf_result result = cgltf_load_buffers(&options, data.get(), pathString.c_str());
        result != cgltf_result_success)
    {
        return Unexpected<Error>{toError(result, path)};
    }
    if (const cgltf_result result = cgltf_validate(data.get()); result != cgltf_result_success)
    {
        return Unexpected<Error>{toError(result, path)};
    }

    ImportedModel model;
    for (std::size_t i = 0; i < data->extensions_required_count; ++i)
    {
        if (std::ranges::find(c_imported, std::string_view{data->extensions_required[i]}) != c_imported.end())
        {
            continue;
        }
        model.warnings.push_back(std::format("requires {}, which is ignored", data->extensions_required[i]));
    }

    const std::string folder = folderOf(path);
    // Reading and decoding the images is most of a big model's import (Sponza: 69 JPEG and PNG files), and each image
    // is independent, so they're decoded in parallel when there's a job system; the results are taken in file order.
    std::vector<Result<Image>> decodedImages(data->images_count, Result<Image>{Unexpected<Error>{Error{}}});
    const auto decodeRange = [&](std::uint32_t begin, std::uint32_t end, std::uint32_t /*thread*/)
    {
        const Memory::MemTagScope imageTag{Memory::MemTag::Assets}; // the tag is per thread
        for (std::uint32_t i = begin; i < end; ++i)
        {
            Result<std::vector<std::byte>> bytes = imageBytes(data->images[i], options, files, folder);
            decodedImages[i] = bytes ? decodeImage(*bytes) : Result<Image>{Unexpected<Error>{bytes.error()}};
        }
    };
    const auto imageCount = static_cast<std::uint32_t>(data->images_count);
    if (jobs != nullptr && imageCount > 1)
    {
        const Jobs::Job decoding = jobs->parallelFor(imageCount, 1, decodeRange);
        jobs->wait(decoding);
    }
    else
    {
        decodeRange(0, imageCount, 0);
    }
    for (std::size_t i = 0; i < data->images_count; ++i)
    {
        const cgltf_image& image = data->images[i];
        const std::string name =
            image.name != nullptr
                ? image.name
                : (image.uri != nullptr && !std::string_view{image.uri}.starts_with("data:") ? image.uri
                                                                                             : std::format("#{}", i));
        Result<Image>& decoded = decodedImages[i];
        if (!decoded)
        {
            // A missing texture shouldn't stop the model: what uses it is drawn as a pink checker.
            model.warnings.push_back(std::format("image '{}': {}", name, decoded.error().message));
            model.images.push_back({});
            continue;
        }
        model.images.push_back(std::move(*decoded));
    }

    for (std::size_t i = 0; i < data->samplers_count; ++i)
    {
        const cgltf_sampler& sampler = data->samplers[i];
        const auto wrap = [](cgltf_wrap_mode mode)
        {
            return mode == cgltf_wrap_mode_clamp_to_edge     ? ImportedWrap::Clamp
                   : mode == cgltf_wrap_mode_mirrored_repeat ? ImportedWrap::Mirror
                                                             : ImportedWrap::Repeat;
        };
        // Nearest only when the file asks for it on magnification; mipmaps unless minification says plain
        // nearest or linear. Undefined (0) means the default: linear with mipmaps.
        model.samplers.push_back({.linear = sampler.mag_filter != cgltf_filter_type_nearest,
                                  .mipmaps = sampler.min_filter != cgltf_filter_type_nearest &&
                                             sampler.min_filter != cgltf_filter_type_linear,
                                  .wrapU = wrap(sampler.wrap_s),
                                  .wrapV = wrap(sampler.wrap_t)});
    }

    for (std::size_t i = 0; i < data->materials_count; ++i)
    {
        model.materials.push_back(importMaterial(data->materials[i], *data, model.warnings));
    }

    std::vector<std::int32_t> meshIndex(data->meshes_count, -1); // file mesh → model mesh
    for (std::size_t i = 0; i < data->meshes_count; ++i)
    {
        const cgltf_mesh& mesh = data->meshes[i];
        ImportedMesh out;
        out.name = mesh.name != nullptr ? mesh.name : "";
        bool droppedInfluences = false;
        for (std::size_t p = 0; p < mesh.primitives_count; ++p)
        {
            const cgltf_primitive& primitive = mesh.primitives[p];
            if (primitive.type != cgltf_primitive_type_triangles)
            {
                model.warnings.push_back(
                    std::format("mesh '{}': a primitive isn't triangles (points, lines or strips), skipped", out.name));
                continue;
            }
            ImportedPrimitive imported = importPrimitive(primitive, *data, droppedInfluences);
            if (imported.indices.empty())
            {
                model.warnings.push_back(std::format("mesh '{}': a primitive has no triangles, skipped", out.name));
                continue;
            }
            out.primitives.push_back(std::move(imported));
        }
        if (droppedInfluences)
        {
            model.warnings.push_back(std::format(
                "mesh '{}': some vertices follow more than four joints; the four strongest are kept", out.name));
        }
        if (!out.primitives.empty())
        {

            meshIndex[i] = static_cast<std::int32_t>(model.meshes.size());
            model.meshes.push_back(std::move(out));
        }
    }

    // The default scene, or the first, or every root node if the file has no scenes. Depth first, so parents come
    // before their children.
    std::vector<const cgltf_node*> roots;
    const cgltf_scene* scene = data->scene != nullptr ? data->scene : (data->scenes_count > 0 ? data->scenes : nullptr);
    if (scene != nullptr)
    {
        roots.assign(scene->nodes, scene->nodes + scene->nodes_count);
    }
    else
    {
        for (std::size_t i = 0; i < data->nodes_count; ++i)
        {
            if (data->nodes[i].parent == nullptr)
            {
                roots.push_back(&data->nodes[i]);
            }
        }
    }
    std::vector<std::pair<const cgltf_node*, std::int32_t>> stack; // node, parent
    // Our index of each of the file's nodes in the imported scene (-1: not in it), for cameras and animations.
    std::vector<std::int32_t> nodeIndexOf(data->nodes_count, -1);
    std::vector<std::int32_t> cameraIndexOf(data->cameras_count, -1);
    std::vector<std::int32_t> lightIndexOf(data->lights_count, -1);
    std::vector<std::int32_t> skinIndexOf(data->skins_count, -1);
    std::vector<const cgltf_skin*> skins; // imported once every node has its index: joints are nodes
    for (auto root = roots.rbegin(); root != roots.rend(); ++root)
    {
        stack.emplace_back(*root, -1);
    }
    while (!stack.empty())
    {
        const auto [node, parent] = stack.back();
        stack.pop_back();
        ImportedNode out;
        out.name = node->name != nullptr ? node->name : "";
        out.parent = parent;
        if (node->mesh != nullptr)
        {
            out.mesh = meshIndex[static_cast<std::size_t>(node->mesh - data->meshes)];
            // A node's own weights replace its mesh's. Every primitive has the same targets (checked by cgltf).
            const std::span<const float> weights = node->weights_count > 0
                                                       ? std::span{node->weights, node->weights_count}
                                                       : std::span{node->mesh->weights, node->mesh->weights_count};
            out.weights.assign(weights.begin(), weights.end());
            out.weights.resize(node->mesh->primitives_count > 0 ? node->mesh->primitives[0].targets_count : 0, 0.0F);
            if (node->skin != nullptr && node->skin->joints_count > 0 && out.mesh >= 0)
            {
                std::int32_t& skin = skinIndexOf[static_cast<std::size_t>(node->skin - data->skins)];
                if (skin < 0)
                {
                    skin = static_cast<std::int32_t>(skins.size());
                    skins.push_back(node->skin);
                }
                out.skin = skin;
            }
        }
        if (const std::optional<Math::Transform> local = localTransform(*node))
        {
            out.local = *local;
        }
        else
        {
            model.warnings.push_back(std::format("node '{}': its matrix isn't a scale, rotation and translation; "
                                                 "using the identity",
                                                 out.name));
        }
        if (node->camera != nullptr)
        {
            const auto fileCamera = static_cast<std::size_t>(node->camera - data->cameras);
            if (cameraIndexOf[fileCamera] < 0)
            {
                cameraIndexOf[fileCamera] = static_cast<std::int32_t>(model.cameras.size());
                model.cameras.push_back(importCamera(*node->camera));
            }
            out.camera = cameraIndexOf[fileCamera];
        }
        if (node->light != nullptr &&
            (node->light->type == cgltf_light_type_point || node->light->type == cgltf_light_type_spot))
        {
            const auto fileLight = static_cast<std::size_t>(node->light - data->lights);
            if (lightIndexOf[fileLight] < 0)
            {
                lightIndexOf[fileLight] = static_cast<std::int32_t>(model.lights.size());
                model.lights.push_back(importLight(*node->light));
            }
            out.light = lightIndexOf[fileLight];
        }
        else if (node->light != nullptr)
        {
            model.warnings.push_back(std::format(
                "node '{}': its directional light is skipped; the sun is set in the scene's settings", out.name));
        }
        const auto index = static_cast<std::int32_t>(model.nodes.size());
        nodeIndexOf[static_cast<std::size_t>(node - data->nodes)] = index;
        model.nodes.push_back(std::move(out));
        for (std::size_t c = node->children_count; c-- > 0;)
        {
            stack.emplace_back(node->children[c], index);
        }
    }

    for (const cgltf_skin* skin : skins)
    {
        model.skins.push_back(importSkin(*skin, *data, nodeIndexOf, model.warnings));
    }

    for (std::size_t i = 0; i < data->animations_count; ++i)
    {
        if (std::optional<ImportedAnimation> animation =
                importAnimation(data->animations[i], *data, nodeIndexOf, model.warnings))
        {
            model.animations.push_back(std::move(*animation));
        }
    }

    for (const std::string& warning : model.warnings)
    {
        MEOW2_LOG_WARN(log, "{}: {}", path, warning);
    }
    return model;
}
} // namespace Meow2::Assets
