# Meow2Engine unit tests — one test executable per module.
meow2_add_test_suite(
    TARGET  Meow2EngineCoreTests
    MODULE  Core
    SOURCES
        Core/AssertTests.cpp
        Core/Config/ConfigTests.cpp
        Core/CpuFeaturesTests.cpp
        Core/Events/EventBusTests.cpp
        Core/Id/UuidTests.cpp
        Core/Jobs/JobSystemTests.cpp
        Core/Log/ConsoleBufferTests.cpp
        Core/Log/LogTests.cpp
        Core/Memory/BlockArenaTests.cpp
        Core/Memory/CountingResource.h
        Core/Memory/FrameArenaTests.cpp
        Core/Memory/MallocResourceTests.cpp
        Core/Memory/TaggedResourceTests.cpp
        Core/Memory/TrackingAllocatorTests.cpp
        Core/PlatformTests.cpp
        Core/ProcessTests.cpp
        Core/Profiling/ProfileTests.cpp
        Core/ResultTests.cpp
        Core/Text/RegexTests.cpp
        Core/Text/Utf8Tests.cpp
        Core/Time/FixedTimestepTests.cpp
        Core/Time/FrameClockTests.cpp
        Core/Time/GameLoopTests.cpp
        Core/Time/TimeScaleTests.cpp
        Core/VersionTests.cpp)

# The expected version comes straight from CMake, independently of the generated
# header, so the test proves configure_file wired the numbers through correctly.
target_compile_definitions(Meow2EngineCoreTests PRIVATE
    MEOW2_TEST_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    MEOW2_TEST_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    MEOW2_TEST_VERSION_PATCH=${PROJECT_VERSION_PATCH})

# What the build system says we are building, to check Platform.h against.
target_compile_definitions(Meow2EngineCoreTests PRIVATE
    MEOW2_TEST_SYSTEM_NAME="${CMAKE_SYSTEM_NAME}"
    MEOW2_TEST_BUILD_TYPE="$<CONFIG>")

# Crash handler (Windows only for now): a probe program crashes on purpose in a fresh folder, and
# cmake/RunCrashProbe.cmake checks that a valid .dmp and a log line appeared (techstack.md §8).
if(WIN32)
    add_executable(Meow2CrashProbe Core/Crash/CrashProbe.cpp)
    target_link_libraries(Meow2CrashProbe PRIVATE Meow2::Engine)
    meow2_set_warnings(Meow2CrashProbe)
    set_target_properties(Meow2CrashProbe PROPERTIES FOLDER "Tests")
    meow2_source_groups(Meow2CrashProbe)

    # meow2_add_crash_test(<name> <mode> <expect crash: ON|OFF|genex> [extra -D arguments...])
    # (No backslashes in the -D patterns: CTest escapes them again. Use . to match a parenthesis.)
    function(meow2_add_crash_test name mode expectCrash)
        add_test(NAME Core.CrashHandler.${name}
            COMMAND ${CMAKE_COMMAND}
                "-DMEOW2_PROBE=$<TARGET_FILE:Meow2CrashProbe>"
                "-DMEOW2_DIR=${CMAKE_CURRENT_BINARY_DIR}/crash-tests/$<CONFIG>/${name}"
                "-DMEOW2_MODE=${mode}"
                "-DMEOW2_EXPECT_CRASH=${expectCrash}"
                ${ARGN}
                -P "${PROJECT_SOURCE_DIR}/cmake/RunCrashProbe.cmake")
        set_tests_properties(Core.CrashHandler.${name} PROPERTIES LABELS "integration;windows" TIMEOUT 120)
    endfunction()

    meow2_add_crash_test(NoCrashNoDump none OFF)
    meow2_add_crash_test(AccessViolationWritesDump access-violation ON
        "-DMEOW2_EXPECT_LOG=unhandled exception 0xC0000005")
    meow2_add_crash_test(StackOverflowWritesDump stack-overflow ON
        "-DMEOW2_EXPECT_LOG=unhandled exception 0xC00000FD")
    meow2_add_crash_test(AbortWritesDump abort ON "-DMEOW2_EXPECT_LOG=Crash .abort.*: dump written")
    meow2_add_crash_test(TerminateWritesDump terminate ON "-DMEOW2_EXPECT_LOG=Crash .std::terminate")
    meow2_add_crash_test(CppExceptionWritesDump cpp-exception ON)
    meow2_add_crash_test(InvalidParameterWritesDump invalid-parameter ON
        "-DMEOW2_EXPECT_LOG=CRT invalid parameter")
    meow2_add_crash_test(FatalLogWritesDump fatal ON "-DMEOW2_EXPECT_LOG=<fatal> Probe: probe fatal error 7")
    # Asserts are compiled out of Release: there the probe exits normally.
    meow2_add_crash_test(FailedAssertWritesDump assert "$<IF:$<CONFIG:Release,MinSizeRel>,OFF,ON>"
        "-DMEOW2_EXPECT_LOG=Assertion failed: value == 2")
endif()

# Global operator new/delete replacement: its own executable, built with meow2_track_global_new(), so every `new`
# in it goes through the tracker without changing how the other test suites allocate.
meow2_add_test_suite(
    TARGET  Meow2EngineGlobalNewTests
    MODULE  Core
    SOURCES
        Core/Memory/CountingResource.h
        Core/Memory/GlobalNewTests.cpp)
meow2_track_global_new(Meow2EngineGlobalNewTests)

# Packaging: the project file, the package manifest and packing a project into a game package.
meow2_add_test_suite(
    TARGET    Meow2EnginePackagingTests
    MODULE    Packaging
    SOURCES   Packaging/GameExporterTests.cpp Packaging/PackagingTests.cpp)
if(MEOW2_SHADER_TOOLS)
    meow2_copy_dxc_runtime(Meow2EnginePackagingTests) # packing compiles a project's compute shaders
endif()

# Platform (window) over SDL3. The tests use SDL's "offscreen" video driver, so they run without a desktop; they
# include SDL themselves only to simulate OS events (e.g. a close request).
meow2_add_test_suite(
    TARGET    Meow2EnginePlatformTests
    MODULE    Platform
    SOURCES
        Platform/FileSystem/FileSystemTests.cpp
        Platform/FileSystem/PackageTests.cpp
        Platform/Input/InputActionsTests.cpp
        Platform/Input/InputSystemTests.cpp
        Platform/Input/SdlInputSourceTests.cpp
        Platform/WindowConfigTests.cpp
        Platform/WindowTests.cpp
    LIBRARIES SDL3::SDL3-static)

# The frame packet, the render graph and mesh processing.
meow2_add_test_suite(
    TARGET    Meow2EngineRendererTests
    MODULE    Renderer
    SOURCES   Graphics/Renderer/AutoExposureTests.cpp Graphics/Renderer/CameraEffectsSettingsTests.cpp
              Graphics/Renderer/FramePacketTests.cpp Graphics/Renderer/LightGridTests.cpp Graphics/Renderer/SunsTests.cpp
              Graphics/Renderer/Lights2DTests.cpp
              Graphics/Renderer/MeshProcessingTests.cpp
              Graphics/Renderer/PerformanceOverlayTests.cpp
              Graphics/Renderer/RenderGraphTests.cpp Graphics/Renderer/SceneModelTests.cpp
              Graphics/Renderer/ShadowAtlasTests.cpp Graphics/Renderer/ShadowCascadesTests.cpp Graphics/Renderer/SpritesTests.cpp
              Graphics/Renderer/UpscalingTests.cpp)
target_compile_definitions(Meow2EngineRendererTests PRIVATE
    MEOW2_TEST_FONT="${PROJECT_SOURCE_DIR}/assets/fonts/BarlowSemiCondensed/BarlowSemiCondensed-Regular.ttf")

# RHI: handles and the requirements checks need no GPU, and read the backends' private headers.
set(meow2RhiTestSources "")
if(MEOW2_RHI_VULKAN)
    list(APPEND meow2RhiTestSources Graphics/Rhi/RhiTests.cpp)
endif()
if(MEOW2_RHI_D3D12)
    list(APPEND meow2RhiTestSources Graphics/Rhi/RhiD3D12Tests.cpp)
endif()
if(meow2RhiTestSources)
    meow2_add_test_suite(
        TARGET    Meow2EngineRhiTests
        MODULE    Rhi
        SOURCES   ${meow2RhiTestSources})
    target_include_directories(Meow2EngineRhiTests PRIVATE "${PROJECT_SOURCE_DIR}/Meow2Engine/src")
    if(MEOW2_RHI_VULKAN)
        target_link_libraries(Meow2EngineRhiTests PRIVATE meow2_volk)
    endif()
    if(MEOW2_RHI_D3D12)
        target_link_libraries(Meow2EngineRhiTests PRIVATE meow2_directx_headers)
    endif()
endif()

# RHI on a real GPU: off by default, because hosted CI has neither a GPU nor a desktop. The same sources are built once
# per backend (Graphics/Rhi/RhiTestBackend.h), so every behaviour is checked on both: RhiGpu.* on Vulkan,
# RhiGpuD3D12.* on D3D12.
set(meow2RhiGpuTestSources
    Graphics/Renderer/BloomTests.cpp
    Graphics/Renderer/Bounce2DTests.cpp
    Graphics/Renderer/CameraEffectsTests.cpp
    Graphics/Renderer/ComputePassTests.cpp Graphics/Renderer/ComputeTestProgram.h
    Graphics/Renderer/EffectPassTests.cpp
    Graphics/Renderer/FrameCaptureTests.cpp
    Graphics/Renderer/FrameResourcesTests.cpp Graphics/Renderer/GpuSceneTests.cpp
    Graphics/Renderer/RenderDeviceTests.cpp Graphics/Renderer/SkyAtmosphereTests.cpp
    Graphics/Renderer/SpritePassTests.cpp Graphics/Renderer/ToneMapPassTests.cpp Graphics/Renderer/UiPassTests.cpp
    Graphics/Renderer/WorldUiPassTests.cpp
    Graphics/Renderer/UpscalingGpuTests.cpp
    Game/AntiAliasingGpuTests.cpp
    Graphics/Rhi/RhiDrawTests.cpp Graphics/Rhi/RhiGpuTests.cpp)
if(MEOW2_RHI_VULKAN AND MEOW2_GPU_TESTS AND MEOW2_SHADER_TOOLS)
    meow2_add_test_suite(
        TARGET    Meow2EngineRhiGpuTests
        MODULE    RhiGpu
        LABELS    gpu
        SOURCES   ${meow2RhiGpuTestSources})
    add_dependencies(Meow2EngineRhiGpuTests Meow2Shaders)
    meow2_use_fsr(Meow2EngineRhiGpuTests)
    meow2_copy_dxc_runtime(Meow2EngineRhiGpuTests) # some compile a project's compute shaders
    target_include_directories(Meow2EngineRhiGpuTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(Meow2EngineRhiGpuTests PRIVATE MEOW2_COOKED_DIR="${MEOW2_COOKED_DIR}" MEOW2_TEST_D3D12=0)
endif()
if(MEOW2_RHI_D3D12 AND MEOW2_GPU_TESTS AND MEOW2_SHADER_TOOLS)
    meow2_add_test_suite(
        TARGET    Meow2EngineRhiGpuD3D12Tests
        MODULE    RhiGpuD3D12
        LABELS    gpu windows
        SOURCES   ${meow2RhiGpuTestSources} Graphics/Rhi/RhiD3D12GpuTests.cpp)
    add_dependencies(Meow2EngineRhiGpuD3D12Tests Meow2Shaders)
    target_include_directories(Meow2EngineRhiGpuD3D12Tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/Meow2Engine/src")
    target_link_libraries(Meow2EngineRhiGpuD3D12Tests PRIVATE meow2_d3d12ma)
    target_compile_definitions(Meow2EngineRhiGpuD3D12Tests PRIVATE
        MEOW2_COOKED_DIR="${MEOW2_COOKED_DIR}" MEOW2_TEST_D3D12=1)
    meow2_use_agility(Meow2EngineRhiGpuD3D12Tests)
    meow2_use_fsr(Meow2EngineRhiGpuD3D12Tests)
    meow2_copy_dxc_runtime(Meow2EngineRhiGpuD3D12Tests)
endif()

# Shader compiler (needs DXC, which lands next to the test executable).
if(MEOW2_SHADER_TOOLS)
    meow2_add_test_suite(
        TARGET    Meow2EngineShaderTests
        MODULE    Shader
        SOURCES
            Graphics/Shader/BindlessTests.cpp
            Graphics/Shader/ComputeCookTests.cpp
            Graphics/Shader/ShaderCompilerTests.cpp
            Graphics/Shader/ShaderCookerTests.cpp
            Graphics/Shader/ShaderHotReloadTests.cpp)
    meow2_copy_dxc_runtime(Meow2EngineShaderTests)
    target_compile_definitions(Meow2EngineShaderTests PRIVATE MEOW2_SHADERS_DIR="${PROJECT_SOURCE_DIR}/shaders"
                                                              MEOW2_EXTERNAL_DIR="${PROJECT_SOURCE_DIR}/external")
    # Optional locally (Vulkan SDK), installed in Linux CI.
    find_program(MEOW2_SPIRV_VAL spirv-val HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")
    if(MEOW2_SPIRV_VAL)
        target_compile_definitions(Meow2EngineShaderTests PRIVATE MEOW2_SPIRV_VAL="${MEOW2_SPIRV_VAL}")
    endif()
endif()

# Assets (the asset core, shader assets, images and glTF import).
meow2_add_test_suite(
    TARGET    Meow2EngineAssetsTests
    MODULE    Assets
    SOURCES
        Assets/AssetManagerTests.cpp
        Assets/CookedTextureTests.cpp
        Assets/FontTests.cpp
        Assets/GltfImporterTests.cpp
        Assets/ImageTests.cpp
        Assets/MaterialFileTests.cpp
        Assets/PrefabTests.cpp
        Assets/SceneFileTests.cpp
        Assets/ComputeProgramTests.cpp
        Assets/ShaderAssetTests.cpp
        Assets/ShaderMetaTests.cpp
        Assets/TextureSettingsTests.cpp
        Assets/TestFiles.h)
target_include_directories(Meow2EngineAssetsTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/Meow2Engine/src")
target_compile_definitions(Meow2EngineAssetsTests PRIVATE
    MEOW2_TEST_FONT="${PROJECT_SOURCE_DIR}/assets/fonts/BarlowSemiCondensed/BarlowSemiCondensed-Regular.ttf")

# Cooked shaders load with no DXC anywhere near the executable.
add_test(NAME Assets.ShaderAsset.LoadsFromAFolderWithoutDxc
    COMMAND ${CMAKE_COMMAND}
        "-DMEOW2_TEST_EXE=$<TARGET_FILE:Meow2EngineAssetsTests>"
        "-DMEOW2_FILTER=ShaderAsset.LoadsWithoutACompiler"
        "-DMEOW2_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/no-dxc"
        -P "${PROJECT_SOURCE_DIR}/cmake/RunWithoutDxc.cmake")
set_tests_properties(Assets.ShaderAsset.LoadsFromAFolderWithoutDxc PROPERTIES LABELS "integration")

# Game UI: layout, text, quads and the components in scene files (no GPU).
meow2_add_test_suite(
    TARGET    Meow2EngineGameUiTests
    MODULE    GameUi
    SOURCES
        GameUi/UiComponentsTests.cpp
        GameUi/UiDrawTests.cpp
        GameUi/UiEffectsTests.cpp
        GameUi/UiFollowTests.cpp
        GameUi/UiInputTests.cpp
        GameUi/UiLayoutTests.cpp
        GameUi/UiRectEditTests.cpp
        GameUi/UiTestScene.h
        GameUi/UiRichTextTests.cpp
        GameUi/UiTextTests.cpp
        GameUi/UiWidgetsTests.cpp
        GameUi/UiWorldTests.cpp)
target_include_directories(Meow2EngineGameUiTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

# Animation: clips bound to entities, sampled, and joints turned into matrices.
meow2_add_test_suite(
    TARGET    Meow2EngineAnimationTests
    MODULE    Animation
    SOURCES   Animation/AnimationSystemTests.cpp)
target_include_directories(Meow2EngineAnimationTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

# Effects: when particles are made, where trails and beams lead (the GPU half is in the RHI tests).
meow2_add_test_suite(
    TARGET    Meow2EngineEffectsTests
    MODULE    Effects
    SOURCES   Effects/ComputeSceneTests.cpp Effects/EffectSceneTests.cpp Effects/NebulaFieldTests.cpp Effects/NebulaSceneTests.cpp)

# Audio: AudioSystem on its Manual output, sound settings, the components and AudioScene; skipped without sound.
meow2_add_test_suite(
    TARGET    Meow2EngineAudioTests
    MODULE    Audio
    SOURCES   Audio/AudioTests.cpp)

# Math (DirectXMath types and helpers).
meow2_add_test_suite(
    TARGET    Meow2EngineMathTests
    MODULE    Math
    SOURCES
        Math/BatchTests.cpp
        Math/BoundsTests.cpp
        Math/CameraRigTests.cpp
        Math/CameraTests.cpp
        Math/ColorTests.cpp
        Math/EasingTests.cpp
        Math/MathPrinters.h
        Math/PackingTests.cpp
        Math/ProjectionTests.cpp
        Math/QuaternionTests.cpp
        Math/RandomTests.cpp
        Math/RayTests.cpp
        Math/ScalarTests.cpp
        Math/SplineTests.cpp
        Math/TransformTests.cpp
        Math/TypesTests.cpp)

# Physics: the contract every backend (MEOW2_PHYSICS_BACKEND) must pass; skipped in a build without physics.
meow2_add_test_suite(
    TARGET    Meow2EnginePhysicsTests
    MODULE    Physics
    SOURCES   Physics/CollisionLayersTests.cpp Physics/PhysicsSceneTests.cpp Physics/PhysicsWorldTests.cpp)

# 2D physics: the contract every backend (MEOW2_PHYSICS2D_BACKEND) must pass; skipped in a build without it.
meow2_add_test_suite(
    TARGET    Meow2EnginePhysics2DTests
    MODULE    Physics2D
    SOURCES   Physics2D/PhysicsScene2DTests.cpp Physics2D/PhysicsWorld2DTests.cpp)

# Ai: behaviour trees.
meow2_add_test_suite(
    TARGET    Meow2EngineAiTests
    MODULE    Ai
    SOURCES   Ai/BehaviorRunnerTests.cpp Ai/BehaviorTreeTests.cpp)

# Navigation: meshes, paths and agents; skipped in a build without a navigation library.
meow2_add_test_suite(
    TARGET    Meow2EngineNavigationTests
    MODULE    Navigation
    SOURCES   Navigation/FlightSceneTests.cpp Navigation/NavGeometryTests.cpp Navigation/NavMeshTests.cpp Navigation/NavigationSceneTests.cpp)

# Scripting: the shared core, and the contract every language must pass (Lua and C#).
meow2_add_test_suite(
    TARGET    Meow2EngineScriptingTests
    MODULE    Scripting
    SOURCES   Scripting/SaveFilesTests.cpp Scripting/ScriptingTests.cpp)
target_compile_definitions(Meow2EngineScriptingTests PRIVATE
    MEOW2_SCRIPTING_LUA=$<BOOL:${MEOW2_SCRIPTING_LUA}>
    MEOW2_SCRIPTING_DOTNET=$<BOOL:${MEOW2_SCRIPTING_DOTNET}>)
if(MSVC)
    target_compile_options(Meow2EngineScriptingTests PRIVATE /bigobj) # many templates: over 65 279 sections
endif()
if(MEOW2_SCRIPTING_DOTNET)
    add_dependencies(Meow2EngineScriptingTests meow2_scripting_dotnet) # the C# host next to the test executable
endif()

# Scene (entities and components on EnTT).
meow2_add_test_suite(
    TARGET    Meow2EngineSceneTests
    MODULE    Scene
    SOURCES
        Scene/CameraShakeTests.cpp
        Scene/CameraTests.cpp
        Scene/ComponentRegistryTests.cpp
        Scene/SceneTests.cpp
        Scene/TransformHierarchyTests.cpp)

# Game: the world, renderer and session the editor's Play and Meow2Player share.
meow2_add_test_suite(
    TARGET    Meow2EngineGameTests
    MODULE    Game
    SOURCES   Game/GameRunTests.cpp Game/GameSessionTests.cpp Game/LightOccluders2DTests.cpp
              Game/WorldUiTests.cpp)
target_include_directories(Meow2EngineGameTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
if(MEOW2_SCRIPTING_DOTNET)
    add_dependencies(Meow2EngineGameTests meow2_scripting_dotnet) # the C# host next to the test executable
endif()
