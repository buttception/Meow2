# Meow2Engine — static library with all runtime code (techstack.md §3).
add_library(Meow2Engine STATIC)
add_library(Meow2::Engine ALIAS Meow2Engine)

# Headers generated at configure time live in the build tree, never in git.
set(meow2GeneratedDir "${CMAKE_CURRENT_BINARY_DIR}/generated/include")
configure_file(src/Core/Version.h.in "${meow2GeneratedDir}/Meow2/Core/Version.h" @ONLY)

target_sources(Meow2Engine
    PRIVATE
        src/Ai/AiComponents.cpp
        src/Ai/AiScene.cpp
        src/Ai/BehaviorRunner.cpp
        src/Ai/BehaviorTree.cpp
        src/Ai/Blackboard.cpp
        src/Animation/AnimationComponents.cpp
        src/Animation/AnimationLibrary.cpp
        src/Animation/AnimationSystem.cpp
        src/Assets/AssetManager.cpp
        src/Assets/Font/Font.cpp
        src/Assets/Gltf/GltfAnimation.cpp
        src/Assets/Gltf/GltfImporter.cpp
        src/Assets/LibraryMemory.h
        src/Assets/PrefabLibrary.cpp
        src/Assets/SceneFile.cpp
        src/Assets/Material/MaterialFile.cpp
        src/Assets/Shader/ComputeProgram.cpp
        src/Assets/Shader/ShaderAsset.cpp
        src/Assets/Shader/ShaderMeta.cpp
        src/Assets/Texture/BlockCompression.h
        src/Assets/Texture/CookedTexture.cpp
        src/Assets/Texture/DirectXTex/BlockCompressionDirectXTex.cpp
        src/Assets/Texture/Image.cpp
        src/Assets/Texture/TextureCache.cpp
        src/Assets/Texture/TextureSettings.cpp
        src/Core/Assert.cpp
        src/Core/CommandLine.cpp
        src/Core/CommandLine.h
        src/Core/Console.h
        src/Core/Config/Config.cpp
        src/Core/Events/EventBus.cpp
        src/Core/Id/Uuid.cpp
        src/Core/Id/UuidGenerator.cpp
        src/Core/Jobs/Enkits/JobSystemEnkits.cpp
        src/Core/Log/AssertLogging.cpp
        src/Core/Log/ConsoleBuffer.cpp
        src/Core/Log/Logger.cpp
        src/Core/Log/LoggerImpl.h
        src/Core/Log/LogSystem.cpp
        src/Core/Memory/BlockArena.cpp
        src/Core/Memory/FrameArena.cpp
        src/Core/Memory/GlobalTracking.cpp
        src/Core/Memory/LeakCheck.cpp
        src/Core/Memory/MallocResource.cpp
        src/Core/Memory/MemTag.cpp
        src/Core/Memory/TaggedResource.cpp
        src/Core/Memory/TrackingAllocator.cpp
        src/Core/Profiling/Tracy/ProfileTracy.cpp
        src/Core/Time/FixedTimestep.cpp
        src/Core/Text/FileNames.cpp
        src/Core/Text/Regex.cpp
        src/Core/Text/Utf8.cpp
        src/Core/Time/FrameClock.cpp
        src/Core/Time/FrameTimes.cpp
        src/Core/Time/GameLoop.cpp
        src/Core/Time/GameLoopConfig.cpp
        src/Core/Time/TimeScale.cpp
        src/Effects/ComputeScene.cpp
        src/Effects/EffectComponents.cpp
        src/Effects/EffectScene.cpp
        src/Effects/Nebula.cpp
        src/Effects/NebulaField.cpp
        src/Effects/NebulaScene.cpp
        src/Game/GameInput.cpp
        src/Game/GameRenderer.cpp
        src/Game/GameRun.cpp
        src/Game/GpuLoading.cpp
        src/Game/GameSession.cpp
        src/Game/LightOccluders2D.cpp
        src/Game/GameWorld.cpp
        src/Game/AnimationAudience.cpp
        src/Game/MeshPoser.cpp
        src/Game/SceneShapes.cpp
        src/GameUi/UiComponents.cpp
        src/GameUi/UiDraw.cpp
        src/GameUi/UiEffects.cpp
        src/GameUi/UiFollow.cpp
        src/GameUi/UiLayout.cpp
        src/GameUi/UiRectEdit.cpp
        src/GameUi/UiRichText.cpp
        src/GameUi/UiTextLayout.cpp
        src/GameUi/UiWidgets.cpp
        src/GameUi/UiWorld.cpp
        src/Core/Version.cpp
        src/Graphics/Renderer/AutoExposure.cpp
        src/Graphics/Renderer/AntiAliasing.cpp
        src/Graphics/Renderer/Bloom.cpp
        src/Graphics/Renderer/CameraEffects.cpp
        src/Graphics/Renderer/ComputePass.cpp
        src/Graphics/Renderer/Bounce2D.cpp
        src/Graphics/Renderer/FontLibrary.cpp
        src/Graphics/Renderer/FrameCapture.cpp
        src/Graphics/Renderer/FrameFlow.cpp
        src/Graphics/Renderer/FramePacket.cpp
        src/Graphics/Renderer/DebugLines.cpp
        src/Graphics/Renderer/DepthPositionView.cpp
        src/Graphics/Renderer/EffectPass.cpp
        src/Graphics/Renderer/NebulaPass.cpp
        src/Graphics/Renderer/FrameResources.cpp
        src/Graphics/Renderer/GpuScene.cpp
        src/Graphics/Renderer/GpuSceneDeform.cpp
        src/Graphics/Renderer/GpuSceneLightShadows.cpp
        src/Graphics/Renderer/GpuSceneOcclusion.cpp
        src/Graphics/Renderer/GpuSceneProbes.cpp
        src/Graphics/Renderer/GpuSceneRayShadows.cpp
        src/Graphics/Renderer/GpuSceneSamples.cpp
        src/Graphics/Renderer/GpuSceneFog.cpp
        src/Graphics/Renderer/GpuSceneGlass.cpp
        src/Graphics/Renderer/GpuSceneScreenSpace.cpp
        src/Graphics/Renderer/GpuSceneShadows.cpp
        src/Graphics/Renderer/GpuSceneSwarms.cpp
        src/Graphics/Renderer/InfiniteGrid.cpp
        src/Graphics/Renderer/MaterialLibrary.cpp
        src/Graphics/Renderer/MeshProcessing.cpp
        src/Graphics/Renderer/PerformanceOverlay.cpp
        src/Graphics/Renderer/PipelineLibrary.cpp
        src/Graphics/Renderer/RenderDebug.cpp
        src/Graphics/Renderer/RenderDevice.cpp
        src/Graphics/Renderer/RenderGraph.cpp
        src/Graphics/Renderer/SceneModel.cpp
        src/Graphics/Renderer/LightGrid.cpp
        src/Graphics/Renderer/Lights2D.cpp
        src/Graphics/Renderer/ShadowAtlas.cpp
        src/Graphics/Renderer/ShadowCascades.cpp
        src/Graphics/Renderer/SkyAtmosphere.cpp
        src/Graphics/Renderer/SpritePass.cpp
        src/Graphics/Renderer/Sprites.cpp
        src/Graphics/Renderer/Suns.cpp
        src/Graphics/Renderer/ToneMapPass.cpp
        src/Graphics/Renderer/UiPass.cpp
        src/Graphics/Renderer/WorldUiPass.cpp
        src/Graphics/Renderer/Upscaling.cpp
        src/Graphics/Rhi/DestroyQueue.cpp
        src/Graphics/Rhi/DestroyQueue.h
        src/Graphics/Rhi/GpuPassLog.cpp
        src/Graphics/Rhi/GpuPassLog.h
        src/Graphics/Rhi/RenderDocCapture.cpp
        src/Graphics/Rhi/RhiDevice.cpp
        src/Math/CameraRig.cpp
        src/Math/SplinePath.cpp
        src/Packaging/GameExporter.cpp
        src/Packaging/GamePackage.cpp
        src/Packaging/GamePackager.cpp
        src/Packaging/Installer.cpp
        src/Packaging/PackagePlan.h
        src/Packaging/PlayerBuild.cpp
        src/Packaging/ProjectFile.cpp
        src/Platform/FileSystem/FileSystem.cpp
        src/Platform/FileSystem/Package.cpp
        src/Platform/FileSystem/PackageFormat.cpp
        src/Platform/FileSystem/PackageFormat.h
        src/Platform/FileSystem/PackageWriter.cpp
        src/Platform/Input/InputActions.cpp
        src/Platform/Input/InputControls.cpp
        src/Platform/Input/InputSystem.cpp
        src/Platform/Input/Sdl/SdlGamepadSource.cpp
        src/Platform/Input/Sdl/SdlInputSource.cpp
        src/Platform/Sdl/PlatformImplSdl.h
        src/Platform/Sdl/PlatformSdl.cpp
        src/Platform/Window/Sdl/WindowImplSdl.h
        src/Platform/Window/Sdl/WindowSdl.cpp
        src/Platform/Window/WindowConfig.cpp
        src/Scene/Camera.cpp
        src/Scene/CameraShake.cpp
        src/Scene/ComponentRegistry.cpp
        src/Scene/EntityRecord.cpp
        src/Scene/Environment.cpp
        src/Scene/PrefabLink.cpp
        src/Scene/Scene.cpp
        src/Scene/TransformHierarchy.cpp
    PUBLIC
        # A header FILE_SET makes the base dirs PUBLIC include directories and
        # lists the headers in IDEs. Public headers go in include/Meow2/<Subsystem>/[<Module>/].
        FILE_SET HEADERS
        BASE_DIRS
            include
            "${meow2GeneratedDir}"
        FILES
            include/Meow2/Ai/AiComponents.h
            include/Meow2/Ai/AiScene.h
            include/Meow2/Ai/BehaviorRunner.h
            include/Meow2/Ai/BehaviorTree.h
            include/Meow2/Ai/Blackboard.h
            include/Meow2/Animation/AnimationComponents.h
            include/Meow2/Animation/AnimationLibrary.h
            include/Meow2/Animation/AnimationSystem.h
            include/Meow2/Assets/AssetManager.h
            include/Meow2/Assets/Font/Font.h
            include/Meow2/Assets/Gltf/GltfImporter.h
            include/Meow2/Assets/Material/MaterialFile.h
            include/Meow2/Assets/PrefabLibrary.h
            include/Meow2/Assets/SceneFile.h
            include/Meow2/Assets/Shader/ComputeProgram.h
            include/Meow2/Assets/Shader/ShaderAsset.h
            include/Meow2/Assets/Shader/ShaderCooker.h
            include/Meow2/Assets/Shader/ShaderHotReload.h
            include/Meow2/Assets/Shader/ShaderMeta.h
            include/Meow2/Assets/Sound/SoundGroup.h
            include/Meow2/Assets/Sound/SoundSettings.h
            include/Meow2/Assets/Texture/CookedTexture.h
            include/Meow2/Assets/Texture/Image.h
            include/Meow2/Assets/Texture/TextureCache.h
            include/Meow2/Assets/Texture/TextureSettings.h
            include/Meow2/Audio/AudioComponents.h
            include/Meow2/Audio/AudioScene.h
            include/Meow2/Audio/AudioSystem.h
            include/Meow2/Audio/AudioTypes.h
            include/Meow2/Audio/SoundBank.h
            include/Meow2/Core/Assert.h
            include/Meow2/Core/Config/Config.h
            include/Meow2/Core/Crash/CrashHandler.h
            include/Meow2/Core/Debugger.h
            include/Meow2/Core/Events/EventBus.h
            include/Meow2/Core/Id/Uuid.h
            include/Meow2/Core/Id/UuidGenerator.h
            include/Meow2/Core/Jobs/JobSystem.h
            include/Meow2/Core/Log/AssertLogging.h
            include/Meow2/Core/Log/ConsoleBuffer.h
            include/Meow2/Core/Log/Logger.h
            include/Meow2/Core/Log/LogSystem.h
            include/Meow2/Core/Memory/BlockArena.h
            include/Meow2/Core/Memory/DebugFill.h
            include/Meow2/Core/Memory/FrameArena.h
            include/Meow2/Core/Memory/GlobalTracking.h
            include/Meow2/Core/Memory/LeakCheck.h
            include/Meow2/Core/Memory/MallocResource.h
            include/Meow2/Core/Memory/MemTag.h
            include/Meow2/Core/Memory/ResourceAllocator.h
            include/Meow2/Core/Memory/TaggedResource.h
            include/Meow2/Core/Memory/TrackingAllocator.h
            include/Meow2/Core/Platform.h
            include/Meow2/Core/Process.h
            include/Meow2/Core/Profiling/Profile.h
            include/Meow2/Core/Result.h
            include/Meow2/Core/SharedLibrary.h
            include/Meow2/Core/Time/FixedTimestep.h
            include/Meow2/Core/Text/FileNames.h
            include/Meow2/Core/Text/Regex.h
            include/Meow2/Core/Text/Utf8.h
            include/Meow2/Core/Time/FrameClock.h
            include/Meow2/Core/Time/FrameTimes.h
            include/Meow2/Core/Time/GameLoop.h
            include/Meow2/Core/Time/GameLoopConfig.h
            include/Meow2/Core/Time/TimeScale.h
            include/Meow2/Effects/ComputeScene.h
            include/Meow2/Effects/EffectComponents.h
            include/Meow2/Effects/EffectScene.h
            include/Meow2/Effects/Nebula.h
            include/Meow2/Effects/NebulaField.h
            include/Meow2/Effects/NebulaScene.h
            include/Meow2/Game/GameInput.h
            include/Meow2/Game/GameRenderer.h
            include/Meow2/Game/GameRun.h
            include/Meow2/Game/GpuLoading.h
            include/Meow2/Game/GameSession.h
            include/Meow2/Game/LightOccluders2D.h
            include/Meow2/Game/GameWorld.h
            include/Meow2/Game/AnimationAudience.h
            include/Meow2/Game/MeshPoser.h
            include/Meow2/Game/SceneShapes.h
            include/Meow2/Game/ViewportCamera.h
            include/Meow2/GameUi/UiComponents.h
            include/Meow2/GameUi/UiDraw.h
            include/Meow2/GameUi/UiEffects.h
            include/Meow2/GameUi/UiFollow.h
            include/Meow2/GameUi/UiLayout.h
            include/Meow2/GameUi/UiRectEdit.h
            include/Meow2/GameUi/UiRichText.h
            include/Meow2/GameUi/UiTextLayout.h
            include/Meow2/GameUi/UiWidgets.h
            include/Meow2/GameUi/UiWorld.h
            include/Meow2/Graphics/Renderer/FontLibrary.h
            include/Meow2/Graphics/Renderer/FrameCapture.h
            include/Meow2/Graphics/Renderer/FrameFlow.h
            include/Meow2/Graphics/Renderer/FramePacket.h
            include/Meow2/Graphics/Renderer/DebugLines.h
            include/Meow2/Graphics/Renderer/AutoExposure.h
            include/Meow2/Graphics/Renderer/AntiAliasing.h
            include/Meow2/Graphics/Renderer/Bloom.h
            include/Meow2/Graphics/Renderer/CameraEffects.h
            include/Meow2/Graphics/Renderer/ComputePass.h
            include/Meow2/Graphics/Renderer/Bounce2D.h
            include/Meow2/Graphics/Renderer/DepthPositionView.h
            include/Meow2/Graphics/Renderer/EffectPass.h
            include/Meow2/Graphics/Renderer/NebulaPass.h
            include/Meow2/Graphics/Renderer/FrameResources.h
            include/Meow2/Graphics/Renderer/GpuScene.h
            include/Meow2/Graphics/Renderer/InfiniteGrid.h
            include/Meow2/Graphics/Renderer/MaterialLibrary.h
            include/Meow2/Graphics/Renderer/MeshProcessing.h
            include/Meow2/Graphics/Renderer/PerformanceOverlay.h
            include/Meow2/Graphics/Renderer/PipelineLibrary.h
            include/Meow2/Graphics/Renderer/RenderDebug.h
            include/Meow2/Graphics/Renderer/RenderDevice.h
            include/Meow2/Graphics/Renderer/RenderGraph.h
            include/Meow2/Graphics/Renderer/SceneModel.h
            include/Meow2/Graphics/Renderer/LightGrid.h
            include/Meow2/Graphics/Renderer/Lights2D.h
            include/Meow2/Graphics/Renderer/ShadowAtlas.h
            include/Meow2/Graphics/Renderer/ShadowCascades.h
            include/Meow2/Graphics/Renderer/SkyAtmosphere.h
            include/Meow2/Graphics/Renderer/Suns.h
            include/Meow2/Graphics/Renderer/SpritePass.h
            include/Meow2/Graphics/Renderer/Sprites.h
            include/Meow2/Graphics/Renderer/ToneMapPass.h
            include/Meow2/Graphics/Renderer/UiPass.h
            include/Meow2/Graphics/Renderer/WorldUiPass.h
            include/Meow2/Graphics/Renderer/Upscaling.h
            include/Meow2/Graphics/Rhi/IRhiCommandList.h
            include/Meow2/Graphics/Rhi/IRhiDevice.h
            include/Meow2/Graphics/Rhi/IRhiSwapchain.h
            include/Meow2/Graphics/Rhi/IRhiUpscaler.h
            include/Meow2/Graphics/Rhi/RenderDocCapture.h
            include/Meow2/Graphics/Rhi/RhiHandle.h
            include/Meow2/Graphics/Rhi/RhiTypes.h
            include/Meow2/Graphics/Shader/BindlessLayout.h
            include/Meow2/Graphics/Shader/ShaderCompiler.h
            include/Meow2/Math/Batch.h
            include/Meow2/Math/Bounds.h
            include/Meow2/Math/Camera.h
            include/Meow2/Math/CameraRig.h
            include/Meow2/Math/Color.h
            include/Meow2/Math/Easing.h
            include/Meow2/Math/Packing.h
            include/Meow2/Math/Projection.h
            include/Meow2/Math/Quaternion.h
            include/Meow2/Math/Random.h
            include/Meow2/Math/Ray.h
            include/Meow2/Math/Scalar.h
            include/Meow2/Math/Spline.h
            include/Meow2/Math/Transform.h
            include/Meow2/Math/Types.h
            include/Meow2/Navigation/FlightScene.h
            include/Meow2/Navigation/NavCrowd.h
            include/Meow2/Navigation/NavGeometry.h
            include/Meow2/Navigation/NavMesh.h
            include/Meow2/Navigation/NavigationComponents.h
            include/Meow2/Navigation/NavigationScene.h
            include/Meow2/Packaging/GameExporter.h
            include/Meow2/Packaging/GamePackage.h
            include/Meow2/Packaging/GamePackager.h
            include/Meow2/Packaging/Installer.h
            include/Meow2/Packaging/PlayerBuild.h
            include/Meow2/Packaging/ProjectFile.h
            include/Meow2/Physics/CollisionLayers.h
            include/Meow2/Physics/CollisionMeshes.h
            include/Meow2/Physics/PhysicsComponents.h
            include/Meow2/Physics/PhysicsLibrary.h
            include/Meow2/Physics/PhysicsScene.h
            include/Meow2/Physics/PhysicsTypes.h
            include/Meow2/Physics/PhysicsWorld.h
            include/Meow2/Physics2D/PhysicsComponents2D.h
            include/Meow2/Physics2D/PhysicsLibrary2D.h
            include/Meow2/Physics2D/PhysicsScene2D.h
            include/Meow2/Physics2D/PhysicsTypes2D.h
            include/Meow2/Physics2D/PhysicsWorld2D.h
            include/Meow2/Platform/FileSystem/FileSystem.h
            include/Meow2/Platform/FileSystem/Package.h
            include/Meow2/Platform/FileSystem/PackageWriter.h
            include/Meow2/Platform/Input/InputActions.h
            include/Meow2/Platform/Input/InputControls.h
            include/Meow2/Platform/Input/InputEvents.h
            include/Meow2/Platform/Input/InputSystem.h
            include/Meow2/Platform/Input/InputTypes.h
            include/Meow2/Platform/Input/SdlGamepadSource.h
            include/Meow2/Platform/Input/SdlInputSource.h
            include/Meow2/Platform/Platform.h
            include/Meow2/Platform/Window/Window.h
            include/Meow2/Platform/Window/WindowConfig.h
            include/Meow2/Platform/Window/WindowEvents.h
            include/Meow2/Scene/Camera.h
            include/Meow2/Scene/CameraShake.h
            include/Meow2/Scene/ComponentRegistry.h
            include/Meow2/Scene/EntityRecord.h
            include/Meow2/Scene/Environment.h
            include/Meow2/Scene/Light.h
            include/Meow2/Scene/PrefabLink.h
            include/Meow2/Scene/Scene.h
            include/Meow2/Scene/Star.h
            include/Meow2/Scene/TransformHierarchy.h
            include/Meow2/Scripting/DotNetRuntimeFiles.h
            include/Meow2/Scripting/SaveFiles.h
            include/Meow2/Scripting/ScriptApi.h
            include/Meow2/Scripting/ScriptComponents.h
            include/Meow2/Scripting/ScriptScene.h
            "${meow2GeneratedDir}/Meow2/Core/Version.h")

# OS-specific implementations (AGENTS.md: only in Win32/Linux/Android backend folders).
# Android uses the Linux sources: same kernel interfaces (/proc).
if(WIN32)
    target_sources(Meow2Engine PRIVATE
        src/Core/Crash/Win32/CrashHandlerWin32.cpp
        src/Core/Win32/ChildProcessWin32.cpp
        src/Core/Win32/ConsoleWin32.cpp
        src/Core/Win32/DebuggerWin32.cpp
        src/Core/Win32/ProcessWin32.cpp
        src/Core/Win32/SharedLibraryWin32.cpp)
    target_link_libraries(Meow2Engine PRIVATE dbghelp) # MiniDumpWriteDump
else()
    target_sources(Meow2Engine PRIVATE
        src/Core/Crash/Linux/CrashHandlerLinux.cpp
        src/Core/Linux/ChildProcessLinux.cpp
        src/Core/Linux/ConsoleLinux.cpp
        src/Core/Linux/DebuggerLinux.cpp
        src/Core/Linux/ProcessLinux.cpp
        src/Core/Linux/SharedLibraryLinux.cpp)
    target_link_libraries(Meow2Engine PRIVATE ${CMAKE_DL_LIBS}) # dlopen
endif()

# The backends of the RHI (techstack.md §11): both can be built in, and the choice is made at runtime.
if(MEOW2_RHI_VULKAN)
    target_sources(Meow2Engine PRIVATE
        src/Graphics/Rhi/Vulkan/AccelerationStructuresVulkan.cpp
        src/Graphics/Rhi/Vulkan/RhiCommandListVulkan.cpp
        src/Graphics/Rhi/Vulkan/RhiDeviceVulkan.cpp
        src/Graphics/Rhi/Vulkan/RhiDeviceVulkan.h
        src/Graphics/Rhi/Vulkan/RhiGpuProfilerVulkan.cpp
        src/Graphics/Rhi/Vulkan/RhiGpuProfilerVulkan.h
        src/Graphics/Rhi/Vulkan/RhiGpuTimerVulkan.cpp
        src/Graphics/Rhi/Vulkan/RhiGpuTimerVulkan.h
        src/Graphics/Rhi/Vulkan/RhiResourcesVulkan.cpp
        src/Graphics/Rhi/Vulkan/RhiSwapchainVulkan.cpp
        src/Graphics/Rhi/Vulkan/RhiSwapchainVulkan.h
        src/Graphics/Rhi/Vulkan/UpscalerVulkan.cpp
        src/Graphics/Rhi/Vulkan/VulkanDeviceFault.cpp
        src/Graphics/Rhi/Vulkan/VulkanDeviceFault.h
        src/Graphics/Rhi/Vulkan/VulkanRequirements.cpp
        src/Graphics/Rhi/Vulkan/VulkanRequirements.h)
    target_link_libraries(Meow2Engine PRIVATE meow2_vma)
    # Vulkan structs have no default member initializers, and setting only some fields is how they're meant to be
    # filled in: the rest are zero. GCC and Clang warn about that for designated initializers.
    if(NOT MSVC)
        set_source_files_properties(
            src/Graphics/Rhi/Vulkan/AccelerationStructuresVulkan.cpp
            src/Graphics/Rhi/Vulkan/RhiCommandListVulkan.cpp
            src/Graphics/Rhi/Vulkan/RhiDeviceVulkan.cpp
            src/Graphics/Rhi/Vulkan/RhiGpuProfilerVulkan.cpp
            src/Graphics/Rhi/Vulkan/RhiGpuTimerVulkan.cpp
            src/Graphics/Rhi/Vulkan/RhiResourcesVulkan.cpp
            src/Graphics/Rhi/Vulkan/RhiSwapchainVulkan.cpp
            src/Graphics/Rhi/Vulkan/VulkanDeviceFault.cpp
            PROPERTIES COMPILE_OPTIONS "-Wno-missing-field-initializers")
    endif()
    target_compile_definitions(Meow2Engine PUBLIC MEOW2_RHI_VULKAN=1)
else()
    target_compile_definitions(Meow2Engine PUBLIC MEOW2_RHI_VULKAN=0)
endif()
if(MEOW2_RHI_D3D12)
    target_sources(Meow2Engine PRIVATE
        src/Graphics/Rhi/D3D12/AccelerationStructuresD3D12.cpp
        src/Graphics/Rhi/D3D12/D3D12Requirements.cpp
        src/Graphics/Rhi/D3D12/D3D12Requirements.h
        src/Graphics/Rhi/D3D12/RhiCommandListD3D12.cpp
        src/Graphics/Rhi/D3D12/RhiDeviceD3D12.cpp
        src/Graphics/Rhi/D3D12/RhiDeviceD3D12.h
        src/Graphics/Rhi/D3D12/RhiGpuProfilerD3D12.cpp
        src/Graphics/Rhi/D3D12/RhiGpuProfilerD3D12.h
        src/Graphics/Rhi/D3D12/RhiGpuTimerD3D12.cpp
        src/Graphics/Rhi/D3D12/RhiGpuTimerD3D12.h
        src/Graphics/Rhi/D3D12/RhiResourcesD3D12.cpp
        src/Graphics/Rhi/D3D12/RhiSwapchainD3D12.cpp
        src/Graphics/Rhi/D3D12/RhiSwapchainD3D12.h
        src/Graphics/Rhi/D3D12/UpscalerD3D12.cpp)
    target_link_libraries(Meow2Engine PRIVATE meow2_d3d12ma)
    target_compile_definitions(Meow2Engine PUBLIC MEOW2_RHI_D3D12=1)
else()
    target_compile_definitions(Meow2Engine PUBLIC MEOW2_RHI_D3D12=0)
endif()

# AMD FSR behind IRhiUpscaler: headers only, the DLLs are loaded at runtime (cmake/Meow2Fsr.cmake).
if(MEOW2_FSR)
    target_sources(Meow2Engine PRIVATE
        src/Graphics/Rhi/Ffx/FfxUpscaler.cpp
        src/Graphics/Rhi/Ffx/FfxUpscaler.h)
    target_link_libraries(Meow2Engine PRIVATE meow2_fsr_api)
    target_compile_definitions(Meow2Engine PUBLIC MEOW2_FSR=1)
else()
    target_compile_definitions(Meow2Engine PUBLIC MEOW2_FSR=0)
endif()

# The shader compiler: DXC's headers only, the library is loaded at runtime (techstack.md §12).
if(MEOW2_SHADER_TOOLS)
    target_sources(Meow2Engine PRIVATE src/Graphics/Shader/Dxc/ShaderCompilerDxc.cpp
        src/Assets/Shader/ShaderCooker.cpp
        src/Assets/Shader/ShaderHotReload.cpp)
    target_link_libraries(Meow2Engine PRIVATE Dxc::Headers)
    target_compile_definitions(Meow2Engine PUBLIC MEOW2_SHADER_TOOLS=1) # whether ShaderCooker and hot reload exist
    set_source_files_properties(src/Graphics/Shader/Dxc/ShaderCompilerDxc.cpp PROPERTIES
        COMPILE_DEFINITIONS "MEOW2_DXC_VERSION=\"${meow2DxcVersion}\"")
else()
    target_sources(Meow2Engine PRIVATE src/Graphics/Shader/ShaderCompilerNone.cpp)
    target_compile_definitions(Meow2Engine PUBLIC MEOW2_SHADER_TOOLS=0)
endif()

# Physics (techstack.md §14): the backend MEOW2_PHYSICS_BACKEND picks (cmake/Meow2External.cmake), behind
# Meow2/Physics; the checks every backend shares are always built.
target_sources(Meow2Engine PRIVATE
    src/Physics/CollisionLayers.cpp
    src/Physics/CollisionMeshes.cpp
    src/Physics/PhysicsComponents.cpp
    src/Physics/PhysicsScene.cpp
    src/Physics/PhysicsValidation.cpp
    src/Physics/PhysicsValidation.h)
if(MEOW2_PHYSICS_BACKEND STREQUAL "Jolt")
    target_sources(Meow2Engine PRIVATE
        src/Physics/Jolt/JoltJobSystem.cpp
        src/Physics/Jolt/JoltJobSystem.h
        src/Physics/Jolt/PhysicsLibraryJolt.cpp
        src/Physics/Jolt/PhysicsWorldJolt.cpp)
    target_link_libraries(Meow2Engine PRIVATE Jolt)
else()
    target_sources(Meow2Engine PRIVATE src/Physics/None/PhysicsNone.cpp)
endif()

# Navigation (techstack.md §3): the backend is chosen at build time, MEOW2_NAVIGATION_BACKEND
# (cmake/Meow2External.cmake), behind Meow2/Navigation.
target_sources(Meow2Engine PRIVATE
    src/Navigation/FlightScene.cpp
    src/Navigation/MoveEntity.h
    src/Navigation/NavGeometry.cpp
    src/Navigation/NavigationComponents.cpp
    src/Navigation/NavigationScene.cpp)
if(MEOW2_NAVIGATION_BACKEND STREQUAL "Recast")
    target_sources(Meow2Engine PRIVATE
        src/Navigation/Recast/NavCrowdRecast.cpp
        src/Navigation/Recast/NavMeshRecast.cpp
        src/Navigation/Recast/NavMeshRecast.h)
    target_link_libraries(Meow2Engine PRIVATE meow2_recast)
else()
    target_sources(Meow2Engine PRIVATE src/Navigation/None/NavigationNone.cpp)
endif()

# 2D physics (techstack.md §14): its own module and backend, MEOW2_PHYSICS2D_BACKEND (cmake/Meow2External.cmake),
# behind Meow2/Physics2D; the checks every backend shares are always built.
target_sources(Meow2Engine PRIVATE
    src/Physics2D/PhysicsScene2D.cpp
    src/Physics2D/PhysicsValidation2D.cpp
    src/Physics2D/PhysicsValidation2D.h)
if(MEOW2_PHYSICS2D_BACKEND STREQUAL "Box2D")
    target_sources(Meow2Engine PRIVATE
        src/Physics2D/Box2D/PhysicsLibrary2DBox2D.cpp
        src/Physics2D/Box2D/PhysicsWorld2DBox2D.cpp)
    target_link_libraries(Meow2Engine PRIVATE meow2_box2d)
else()
    target_sources(Meow2Engine PRIVATE src/Physics2D/None/Physics2DNone.cpp)
endif()


# Audio (M11, techstack.md §3): the shared parts are always built; the library MEOW2_AUDIO_BACKEND picks
# (cmake/Meow2External.cmake) behind Meow2/Audio.
target_sources(Meow2Engine PRIVATE
    src/Assets/Sound/SoundGroup.cpp
    src/Assets/Sound/SoundSettings.cpp
    src/Audio/AudioComponents.cpp
    src/Audio/AudioScene.cpp
    src/Audio/AudioTypes.cpp
    src/Audio/KeptSounds.cpp
    src/Audio/SoundBank.cpp)
if(MEOW2_AUDIO_BACKEND STREQUAL "Miniaudio")
    target_sources(Meow2Engine PRIVATE src/Audio/Miniaudio/AudioSystemMiniaudio.cpp)
    target_link_libraries(Meow2Engine PRIVATE meow2_miniaudio)
else()
    target_sources(Meow2Engine PRIVATE src/Audio/None/AudioNone.cpp)
endif()
# Scripting (M10): the shared core is always built; each language under its option (cmake/Meow2External.cmake),
# all of them side by side, picked per script by file extension.
target_sources(Meow2Engine PRIVATE
    src/Scripting/SaveFiles.cpp
    src/Scripting/ScriptApi.cpp
    src/Scripting/ScriptComponents.cpp
    src/Scripting/ScriptScene.cpp)
if(MEOW2_SCRIPTING_LUA)
    target_sources(Meow2Engine PRIVATE
        src/Scripting/Lua/LuaRuntime.cpp
        src/Scripting/Lua/LuaRuntime.h)
    target_link_libraries(Meow2Engine PRIVATE meow2_lua)
    if(MSVC)
        # sol2 instantiates its type checks with handlers that never return, so their "return false" is unreachable
        # (C4702). In Release (/GL) that warning is raised at link-time code generation, where a #pragma around the
        # include no longer applies, so it is turned off for the one file that includes sol2.
        set_source_files_properties(src/Scripting/Lua/LuaRuntime.cpp PROPERTIES COMPILE_OPTIONS "/wd4702")
    endif()
endif()
target_compile_definitions(Meow2Engine PRIVATE MEOW2_SCRIPTING_LUA=$<BOOL:${MEOW2_SCRIPTING_LUA}>)
# C# (cmake/Meow2DotNet.cmake): hostfxr is loaded at runtime, so these build without the .NET SDK; with the option
# off, DotNetLibrary::start() fails with Unsupported. The managed host (Managed/) is built by meow2_scripting_dotnet.
target_sources(Meow2Engine PRIVATE
    src/Scripting/DotNet/DotNetHost.cpp
    src/Scripting/DotNet/DotNetHost.h
    src/Scripting/DotNet/DotNetRuntime.cpp
    src/Scripting/DotNet/DotNetRuntime.h
    src/Scripting/DotNet/DotNetRuntimeFiles.cpp
    src/Scripting/DotNet/DotNetValues.cpp
    src/Scripting/DotNet/DotNetValues.h)
target_compile_definitions(Meow2Engine PRIVATE MEOW2_SCRIPTING_DOTNET=$<BOOL:${MEOW2_SCRIPTING_DOTNET}>)

# Meow2Shared.hlsli, the structs shared with HLSL, is included by Meow2/Graphics/Shader/BindlessLayout.h.
target_include_directories(Meow2Engine PUBLIC "${PROJECT_SOURCE_DIR}/shaders")
target_include_directories(Meow2Engine PRIVATE src)
# RenderDoc's in-app API: one header, copied in unchanged (external/renderdoc/README.md).
target_include_directories(Meow2Engine SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/external/renderdoc")

# Build metadata for getVersionString() ("0.1.0+g1a2b3c4", techstack.md §21). The git commit is read on every build,
# not only at configure time, so the version never names an old commit; GitVersion.cmake rewrites the private header
# only when it changes, so a build of the same commit recompiles nothing.
set(meow2PrivateGeneratedDir "${CMAKE_CURRENT_BINARY_DIR}/generated/private")
add_custom_target(meow2_git_version
    COMMAND ${CMAKE_COMMAND}
        "-DMEOW2_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DMEOW2_VERSION=${PROJECT_VERSION}"
        "-DMEOW2_OUTPUT=${meow2PrivateGeneratedDir}/Core/BuildMetadata.h"
        -P "${PROJECT_SOURCE_DIR}/cmake/GitVersion.cmake"
    BYPRODUCTS "${meow2PrivateGeneratedDir}/Core/BuildMetadata.h"
    COMMENT "Reading the git commit for the version string"
    VERBATIM)
set_target_properties(meow2_git_version PROPERTIES FOLDER "Tools")
add_dependencies(Meow2Engine meow2_git_version)
target_include_directories(Meow2Engine PRIVATE "${meow2PrivateGeneratedDir}")

# Third-party libraries are PRIVATE: none of their headers appear in Meow2's public headers.
# Exception: tl::expected is PUBLIC, because Result<T> (Meow2/Core/Result.h) is public API.
target_link_libraries(Meow2Engine
    PUBLIC
        DirectXMath::DirectXMath
        Meow2CpuCheck
        EnTT::EnTT
        tl::expected
    PRIVATE
        SDL3::SDL3-static
        meow2_cgltf
        meow2_directxtex
        meow2_meshoptimizer
        meow2_stb_image
        meow2_zstd
        enkiTS
        Tracy::TracyClient
        spdlog::spdlog
        tomlplusplus::tomlplusplus)

# Build configuration for Meow2/Core/Platform.h. PUBLIC: everything linking the
# engine sees the same values. $<CONFIG:...> is evaluated per configuration, so
# this also works with multi-config generators (Visual Studio).
target_compile_definitions(Meow2Engine PUBLIC
    MEOW2_CONFIG_DEBUG=$<CONFIG:Debug>
    MEOW2_CONFIG_RELWITHDEBINFO=$<CONFIG:RelWithDebInfo>
    MEOW2_CONFIG_RELEASE=$<CONFIG:Release,MinSizeRel>
    MEOW2_PROFILING=$<IF:${meow2ProfilingEnabled},1,0>) # Tracy zones (Profile.h); set in cmake/Meow2External.cmake
target_compile_features(Meow2Engine PUBLIC cxx_std_20)
meow2_set_warnings(Meow2Engine)
set_target_properties(Meow2Engine PROPERTIES FOLDER "Engine")
meow2_source_groups(Meow2Engine) # after all target_sources()

# API reference over the public headers (incl. the generated ones): `docs` target and
# the Docs.PublicApi.IsDocumented test (cmake/Meow2Docs.cmake).
meow2_add_api_docs(
    INPUTS "${CMAKE_CURRENT_SOURCE_DIR}/include" "${meow2GeneratedDir}" "${PROJECT_SOURCE_DIR}/Meow2CpuCheck/include"
    STRIP "${CMAKE_CURRENT_SOURCE_DIR}/include" "${meow2GeneratedDir}" "${PROJECT_SOURCE_DIR}/Meow2CpuCheck/include")

# meow2_track_global_new(<target>)
#   Compiles the replacement global operator new/delete (src/Core/Memory/GlobalNewDelete.cpp) into an
#   executable, so every C++ heap allocation goes through Meow2::Memory::globalTracker() in Debug and
#   RelWithDebInfo (the file compiles to nothing in Release). It's added to each executable instead of
#   the static library because the linker drops library objects nothing refers to by name, and nothing
#   refers to operator new that way. Call it before meow2_source_groups(<target>).
function(meow2_track_global_new target)
    target_sources(${target} PRIVATE "${PROJECT_SOURCE_DIR}/Meow2Engine/src/Core/Memory/GlobalNewDelete.cpp")
endfunction()

if(MEOW2_BUILD_TESTS)
    add_subdirectory(tests)
endif()
