/// @file
/// @brief A small skinned, morphing, animated glTF model written by tests, so none has to be downloaded.

#pragma once

#include "Assets/TestFiles.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

namespace Meow2::Assets::Testing
{
/// @brief A bar standing on the origin, 1 wide (X), 2 high (Y) and 0.5 deep (Z), as a `.gltf` with its data inside.
///
/// - Nodes: "Bar" (the mesh, moved 5 along X, which a skin must ignore), and the joints "Bottom" at the origin and its
///   child "Top" at (0, 1, 0). The lower ring follows Bottom, the upper one Top, the middle one both.
/// - One morph target, "wide", doubles its width.
/// - Animations: "Bend" turns Top by 90° about glTF's Z in 1 s, so the upper half ends pointing along glTF's −X, the
///   engine's +X. "Grow" takes the morph weight from 0 to 1 in 2 s.
/// @param fiveInfluences Gives every vertex a second set of joints, as files with more than four per vertex have.
inline std::string skinnedBarGltf(bool fiveInfluences = false)
{
    std::vector<float> positions;
    std::vector<std::uint16_t> joints;
    std::vector<float> weights;
    std::vector<float> deltas;
    std::vector<std::uint16_t> indices;
    const auto vertex = [&](float x, float y, float z)
    {
        positions.insert(positions.end(), {x, y, z});
        deltas.insert(deltas.end(), {x, 0.0F, 0.0F});
        joints.insert(joints.end(), {0, 1, 0, 0});
        const float top = y * 0.5F;
        weights.insert(weights.end(), {1.0F - top, top, 0.0F, 0.0F});
    };
    // Counter-clockwise seen from outside, a, b, c, d around the face.
    const auto face = [&]
    {
        const auto first = static_cast<std::uint16_t>(positions.size() / 3 - 4);
        for (const std::uint16_t corner : std::array<std::uint16_t, 6>{0, 1, 2, 0, 2, 3})
        {
            indices.push_back(static_cast<std::uint16_t>(first + corner));
        }
    };
    constexpr std::array<std::array<float, 2>, 4> c_corners{
        {{-0.5F, 0.25F}, {0.5F, 0.25F}, {0.5F, -0.25F}, {-0.5F, -0.25F}}}; // counter-clockwise from above
    for (std::size_t side = 0; side < 4; ++side)
    {
        const std::array<float, 2> a = c_corners[side];
        const std::array<float, 2> b = c_corners[(side + 1) % 4];
        for (const float y : {0.0F, 1.0F})
        {
            vertex(a[0], y, a[1]);
            vertex(b[0], y, b[1]);
            vertex(b[0], y + 1.0F, b[1]);
            vertex(a[0], y + 1.0F, a[1]);
            face();
        }
    }
    for (const std::array<float, 2> corner : c_corners)
    {
        vertex(corner[0], 2.0F, corner[1]);
    }
    face();
    for (std::size_t i = 4; i-- > 0;)
    {
        vertex(c_corners[i][0], 0.0F, c_corners[i][1]);
    }
    face();
    const std::size_t count = positions.size() / 3;

    std::vector<std::byte> buffer;
    std::string views;
    std::string accessors;
    const auto add = [&](const std::vector<std::byte>& bytes, int componentType, std::size_t elements, const char* type,
                         const char* extra = "")
    {
        views += std::format(R"({}{{"buffer": 0, "byteOffset": {}, "byteLength": {}}})", views.empty() ? "" : ", ",
                             buffer.size(), bytes.size());
        const auto view = static_cast<int>(std::ranges::count(accessors, '{'));
        accessors += std::format(R"({}{{"bufferView": {}, "componentType": {}, "count": {}, "type": "{}"{}}})",
                                 accessors.empty() ? "" : ", ", view, componentType, elements, type, extra);
        buffer.insert(buffer.end(), bytes.begin(), bytes.end());
        buffer.resize((buffer.size() + 3) / 4 * 4);
    };
    constexpr int c_float = 5126;
    constexpr int c_ushort = 5123;
    add(bytesOf<float>(positions), c_float, count, "VEC3", R"(, "min": [-0.5, 0, -0.25], "max": [0.5, 2, 0.25])"); // 0
    add(bytesOf<std::uint16_t>(joints), c_ushort, count, "VEC4");                                                  // 1
    add(bytesOf<float>(weights), c_float, count, "VEC4");                                                          // 2
    add(bytesOf<std::uint16_t>(indices), c_ushort, indices.size(), "SCALAR");                                      // 3
    add(bytesOf<float>(deltas), c_float, count, "VEC3", R"(, "min": [-0.5, 0, 0], "max": [0.5, 0, 0])");           // 4
    const std::array<float, 32> inverseBinds{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0,  0, 1,
                                             1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 1};
    add(bytesOf<float>(inverseBinds), c_float, 2, "MAT4");                                            // 5
    add(bytesOf<float>(std::array{0.0F, 1.0F}), c_float, 2, "SCALAR", R"(, "min": [0], "max": [1])"); // 6: times
    add(bytesOf<float>(std::array{0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.70710678F, 0.70710678F}), c_float, 2,
        "VEC4");                                                                                      // 7: rotations
    add(bytesOf<float>(std::array{0.0F, 2.0F}), c_float, 2, "SCALAR", R"(, "min": [0], "max": [2])"); // 8: times
    add(bytesOf<float>(std::array{0.0F, 1.0F}), c_float, 2, "SCALAR");                                // 9: weights
    std::string more;
    if (fiveInfluences)
    {
        std::vector<std::uint16_t> moreJoints;
        std::vector<float> moreWeights;
        for (std::size_t i = 0; i < count; ++i)
        {
            moreJoints.insert(moreJoints.end(), {1, 0, 1, 0});
            moreWeights.insert(moreWeights.end(), {3.0F, 0.25F, 0.125F, 0.0625F});
        }
        add(bytesOf<std::uint16_t>(moreJoints), c_ushort, count, "VEC4"); // 10
        add(bytesOf<float>(moreWeights), c_float, count, "VEC4");         // 11
        more = R"(, "JOINTS_1": 10, "WEIGHTS_1": 11)";
    }
    return std::format(R"({{
  "asset": {{"version": "2.0"}},
  "buffers": [{{"uri": "data:application/octet-stream;base64,{}", "byteLength": {}}}],
  "bufferViews": [{}],
  "accessors": [{}],
  "materials": [{{"name": "Bar", "pbrMetallicRoughness": {{"metallicFactor": 0, "roughnessFactor": 1}}}}],
  "meshes": [{{"name": "Bar", "weights": [0], "primitives": [{{
    "attributes": {{"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2{}}}, "indices": 3, "material": 0,
    "targets": [{{"POSITION": 4}}]}}]}}],
  "nodes": [{{"name": "Bar", "mesh": 0, "skin": 0, "translation": [5, 0, 0]}},
            {{"name": "Bottom", "children": [2]}},
            {{"name": "Top", "translation": [0, 1, 0]}}],
  "skins": [{{"name": "Bones", "joints": [1, 2], "inverseBindMatrices": 5}}],
  "animations": [
    {{"name": "Bend", "channels": [{{"sampler": 0, "target": {{"node": 2, "path": "rotation"}}}}],
      "samplers": [{{"input": 6, "output": 7}}]}},
    {{"name": "Grow", "channels": [{{"sampler": 0, "target": {{"node": 0, "path": "weights"}}}}],
      "samplers": [{{"input": 8, "output": 9}}]}}],
  "scenes": [{{"nodes": [0, 1]}}],
  "scene": 0
}})",
                       base64(buffer), buffer.size(), views, accessors, more);
}
} // namespace Meow2::Assets::Testing
