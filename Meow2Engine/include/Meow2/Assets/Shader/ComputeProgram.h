#pragma once

/// @file
/// @brief A game's own compute shader: the `.m2compute` file that names its buffers, values and steps.
///
/// The file sits beside the `.hlsl` it describes:
/// @code{.toml}
/// version = 1
/// shader = "Boids.hlsl"
///
/// [[buffer]]           # kept on the GPU between frames
/// name = "boids"
/// stride = 48          # bytes per element: the size of the shader's struct
/// count = 4096
///
/// [[buffer]]
/// name = "caught"
/// stride = 4
/// count = 1
/// read = "uint"        # scripts can read it
///
/// [[value]]            # set in the Inspector and by scripts
/// name = "speed"
/// type = "float"
/// default = 8.0
///
/// [[step]]             # run once, when it starts
/// entry = "csSpawn"
/// over = "boids"       # one thread per element
/// once = true
///
/// [[step]]
/// entry = "csMove"
/// over = "boids"
///
/// [draw]               # each element starts with an Instance: where the mesh is drawn
/// buffer = "boids"
/// @endcode
/// The shader needs no bindings of its own: computePrelude() is put in front of it, which has a variable per buffer
/// (`boids.read<Boid>(i)`, `boids.write(i, boid)`, `caught.add(0, 1)`) and `inputs()` with the time and the values.
/// @see docs/wiki/ComputeShaders.md

#include <Meow2/Assets/Shader/ShaderMeta.h>
#include <Meow2/Core/Result.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Assets
{
/// @brief The file extension of compute programs.
inline constexpr std::string_view c_computeExtension = ".m2compute";

/// @brief How a cooked compute program's text starts, in the place of a shader's `.meta` (CookedShader::metaText).
inline constexpr std::string_view c_cookedComputeMark = "# m2compute\n";

/// @brief The mount a project's shaders are cooked into while it's edited; a packed game has them among the engine's.
inline constexpr std::string_view c_projectCacheMount = "projectcache";

/// @brief The newest `.m2compute` version this build reads.
inline constexpr std::int64_t c_computeVersion = 1;

inline constexpr std::size_t c_maxComputeBuffers = 8;                    ///< Most buffers in a program.
inline constexpr std::size_t c_maxComputeSteps = 16;                     ///< Most steps in a program.
inline constexpr std::uint32_t c_maxComputeStride = 1024;                ///< Most bytes per element.
inline constexpr std::uint64_t c_maxComputeBytes = 256ULL * 1024 * 1024; ///< Most bytes in one buffer.
inline constexpr std::uint32_t c_maxComputeNumbers = 1024;               ///< Most numbers in all values together.
inline constexpr std::uint32_t c_maxComputeReadNumbers = 1024;           ///< Most numbers in a buffer scripts read.
inline constexpr std::uint32_t c_maxComputeWriteNumbers = 65536;         ///< Most numbers scripts write in a frame.
inline constexpr std::uint32_t c_maxComputeGroups = 65535;               ///< Most thread groups in one direction.
inline constexpr std::uint32_t c_computeInstanceBytes = 32;              ///< The prelude's `Instance`.
inline constexpr std::uint32_t c_computeBindingBytes = 32;               ///< Heap indices before the shader's Inputs.
inline constexpr std::uint32_t c_computeInputBytes = 32;                 ///< The inputs every program has.

/// @brief What the numbers of a buffer are, for scripts that read or write it.
enum class ComputeRead : std::uint8_t
{
    None,  ///< Scripts can't.
    Float, ///< 32-bit floats.
    Int,   ///< 32-bit signed integers.
    UInt,  ///< 32-bit unsigned integers.
};

/// @brief What a value is in the shader.
enum class ComputeValueType : std::uint8_t
{
    Float,  ///< `float`.
    Float2, ///< `float2`.
    Float3, ///< `float3`.
    Float4, ///< `float4`.
    Int,    ///< `int`.
};

/// @brief A buffer on the GPU. Plain data.
struct ComputeBuffer
{
    std::string name;                      ///< Its name in the shader and for scripts.
    std::uint32_t stride = 4;              ///< Bytes per element, a multiple of 4.
    std::uint32_t count = 1;               ///< Elements.
    bool keep = true;                      ///< Keeps its contents between frames; else every frame starts with zeros.
    ComputeRead read = ComputeRead::None;  ///< Whether scripts can read it, and as what.
    ComputeRead write = ComputeRead::None; ///< Whether scripts can write elements of it, and as what.

    /// @brief Equal when every field is.
    friend bool operator==(const ComputeBuffer&, const ComputeBuffer&) = default;
};

/// @brief A value the shader gets, from the component or a script. Plain data.
struct ComputeValue
{
    std::string name;                                ///< Its name in the shader's Inputs and for scripts.
    ComputeValueType type = ComputeValueType::Float; ///< Its type.
    std::uint32_t count = 1;                         ///< More than 1: an array in the shader.
    std::vector<double> defaults;                    ///< Its numbers when nobody sets it: components × count.

    /// @brief Equal when every field is.
    friend bool operator==(const ComputeValue&, const ComputeValue&) = default;
};

/// @brief One dispatch of an entry point. Plain data.
struct ComputeStep
{
    std::string entry;                            ///< The HLSL function.
    std::optional<std::uint32_t> over{};          ///< Index of the buffer it runs over, one thread per element;
    std::array<std::uint32_t, 3> groups{1, 1, 1}; ///< without one, this many thread groups.
    bool once = false;                            ///< Only in the first frame after it starts.

    /// @brief Equal when every field is.
    friend bool operator==(const ComputeStep&, const ComputeStep&) = default;
};

/// @brief What a `.m2compute` file says. Plain data.
struct ComputeProgram
{
    std::string shader;                 ///< The `.hlsl` file, relative to the `.m2compute`'s folder.
    std::vector<ComputeBuffer> buffers; ///< Its buffers.
    std::vector<ComputeValue> values;   ///< Its values.
    std::vector<ComputeStep> steps;     ///< What runs every frame, in order; at least one.
    std::optional<std::uint32_t> draw;  ///< Index of the buffer drawn as instances of a mesh.

    /// @brief Equal when every field is.
    friend bool operator==(const ComputeProgram&, const ComputeProgram&) = default;
};

/// @brief Reads a `.m2compute` file and checks that it can run.
/// @param text The file's text.
/// @param path Its path, for error messages.
/// @return The program; ErrorCode::ParseError with what's wrong and where otherwise.
[[nodiscard]] Result<ComputeProgram> parseComputeProgram(std::string_view text, std::string_view path);

/// @brief How many numbers one element of a value has.
/// @param type The type.
/// @return 1 to 4.
[[nodiscard]] std::uint32_t componentsOf(ComputeValueType type);

/// @brief The name of a value's type, as in the file and in HLSL.
/// @param type The type.
/// @return E.g. "float3".
[[nodiscard]] std::string_view computeValueTypeName(ComputeValueType type);

/// @brief Reads a value's numbers from text, as the component holds them: numbers separated by commas.
/// @param value The value, for its type and count.
/// @param text  E.g. "1, 0, 2.5".
/// @return Exactly as many numbers as the value has; ErrorCode::InvalidArgument when there are others or too many or
///         few.
[[nodiscard]] Result<std::vector<double>> parseComputeNumbers(const ComputeValue& value, std::string_view text);

/// @brief Checks numbers for a value: finite, whole for an int.
/// @param value   The value.
/// @param numbers Exactly as many as it has.
/// @return Nothing, or ErrorCode::InvalidArgument naming the value and what's wrong.
[[nodiscard]] Result<void> checkComputeNumbers(const ComputeValue& value, std::span<const double> numbers);

/// @brief A value's numbers as text, the way parseComputeNumbers() reads them.
/// @param numbers The numbers.
/// @return E.g. "1, 0, 2.5".
[[nodiscard]] std::string computeNumbersText(std::span<const double> numbers);

/// @brief Where a value starts in the shader's Inputs.
/// @param program The program.
/// @param value   Index into its values.
/// @return Bytes from the start of Inputs.
[[nodiscard]] std::uint32_t computeValueOffset(const ComputeProgram& program, std::size_t value);

/// @brief How large the shader's Inputs are.
/// @param program The program.
/// @return Bytes.
[[nodiscard]] std::uint32_t computeInputsSize(const ComputeProgram& program);

/// @brief The HLSL put in front of a program's shader: its buffers, `inputs()`, `Instance`, and at the end the include
///        of the `.hlsl` itself, so errors name that file and its own lines.
/// @param program The program.
/// @return HLSL text.
[[nodiscard]] std::string computePrelude(const ComputeProgram& program);

/// @brief The settings its shader is cooked with: an entry per step, in the form of a shader's `.meta`.
/// @param program The program.
/// @return TOML text for parseShaderMeta().
[[nodiscard]] std::string computeMetaText(const ComputeProgram& program);

/// @brief The virtual path of a program's `.hlsl`.
/// @param program     The program.
/// @param programPath The `.m2compute`'s virtual path.
/// @return The path.
[[nodiscard]] std::string computeShaderPath(const ComputeProgram& program, std::string_view programPath);

/// @brief The thread-group size of a compute shader, `[numthreads(x, y, z)]`.
/// @param spirv The compiled SPIR-V module.
/// @return x, y and z; ErrorCode::ParseError when it isn't a compute shader's module.
[[nodiscard]] Result<std::array<std::uint32_t, 3>> computeGroupSize(std::span<const std::byte> spirv);

/// @brief The thread groups a step needs.
/// @param program The program.
/// @param step    One of its steps.
/// @param size    Its entry point's thread-group size (computeGroupSize()).
/// @return Groups in x, y and z; ErrorCode::InvalidArgument when a step over a buffer isn't `numthreads(n, 1, 1)`, or
///         n is too small for that many elements.
[[nodiscard]] Result<std::array<std::uint32_t, 3>> computeGroups(const ComputeProgram& program, const ComputeStep& step,
                                                                 const std::array<std::uint32_t, 3>& size);
} // namespace Meow2::Assets
