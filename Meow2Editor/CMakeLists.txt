# Meow2Editor — Qt editor (techstack.md §2, §20). Qt >= 6.8 (Widgets), tested with 6.12; see docs/wiki/Editor.md.
#
# Without Qt the editor is skipped with a warning, so the engine, Player and Renderer still build. In CI (CI=true)
# a missing Qt is an error instead, so CI never silently stops building the editor.
if(DEFINED ENV{CI})
    set(meow2QtFailMode FATAL_ERROR)
else()
    set(meow2QtFailMode WARNING)
endif()

find_package(Qt6 6.8 QUIET COMPONENTS Widgets)
if(NOT Qt6_FOUND)
    message(${meow2QtFailMode}
        "Qt >= 6.8 (Widgets) not found: Meow2Editor is skipped.\n"
        "Point CMake at Qt's MSVC kit, e.g. -DCMAKE_PREFIX_PATH=C:/Qt/6.12.0/msvc2022_64 or the CMAKE_PREFIX_PATH "
        "environment variable (docs/wiki/Building.md#qt), or pass -DMEOW2_BUILD_EDITOR=OFF to silence this.")
    return()
endif()
message(STATUS "Qt ${Qt6_VERSION}: ${Qt6_DIR}")

# meow2_deploy_qt(<target>)
#   Windows: after each build, windeployqt copies the Qt DLLs and plugins <target> needs next to it (bin/), so it
#   runs from the build tree and from Visual Studio without PATH changes. qoffscreen is added for the tests and smoke
#   runs (platform.videoDriver = "offscreen"). Not the Windows SDK's shader compiler, which it would put in the place of
#   our pinned one (cmake/Meow2Dxc.cmake). Linux finds Qt through the RPATH CMake sets; nothing to do.
function(meow2_deploy_qt target)
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND Qt6::windeployqt --verbose 0 --no-translations --no-system-d3d-compiler --no-system-dxc-compiler
                    --no-opengl-sw --no-compiler-runtime --include-plugins qoffscreen "$<TARGET_FILE:${target}>"
            COMMENT "Deploying Qt next to ${target}"
            VERBATIM)
    endif()
endfunction()

# Everything but main(), so the tests can use the same code.
add_library(Meow2EditorCore STATIC
    src/Commands/CommandSchema.cpp
    src/Commands/CommandSchema.h
    src/Commands/EditorCommandRegistry.cpp
    src/Commands/EditorCommandRegistry.h
    src/Commands/EditorCommands.cpp
    src/Commands/EditorCommands.h
    src/Commands/EditorSettings.cpp
    src/Commands/EditorSettings.h
    src/Commands/UndoStack.cpp
    src/Commands/UndoStack.h
    src/Editing/AnimationCommands.cpp
    src/Editing/AssetCommands.cpp
    src/Editing/AssetCommands.h
    src/Editing/InputCommands.cpp
    src/Editing/InputCommands.h
    src/Editing/LayerCommands.cpp
    src/Editing/LayerCommands.h
    src/Editing/AudioLines.cpp
    src/Editing/AudioLines.h
    src/Editing/CameraIcons.cpp
    src/Editing/CameraIcons.h
    src/Editing/ClickSelection.cpp
    src/Editing/ClickSelection.h
    src/Editing/ColliderLines.cpp
    src/Editing/ColliderLines.h
    src/Editing/EntityIcons.cpp
    src/Editing/EntityIcons.h
    src/Editing/ComputeCommands.cpp
    src/Editing/FontCommands.cpp
    src/Editing/Gizmo.cpp
    src/Editing/Gizmo.h
    src/Editing/EffectIcons.cpp
    src/Editing/EffectIcons.h
    src/Editing/EffectPresets.cpp
    src/Editing/EffectPresets.h
    src/Editing/LightIcons.cpp
    src/Editing/LightIcons.h
    src/Editing/NebulaIcons.cpp
    src/Editing/NebulaIcons.h
    src/Editing/NebulaPresets.cpp
    src/Editing/NebulaPresets.h
    src/Editing/StarIcons.cpp
    src/Editing/StarIcons.h
    src/Editing/StarPresets.cpp
    src/Editing/StarPresets.h
    src/Editing/MaterialPreview.cpp
    src/Editing/MaterialPreview.h
    src/Editing/NavigationCommands.cpp
    src/Editing/NavigationCommands.h
    src/Editing/NavigationLines.cpp
    src/Editing/NavigationLines.h
    src/Editing/PlayMode.cpp
    src/Editing/PlayMode.h
    src/Editing/PrefabCommands.cpp
    src/Editing/PrefabCommands.h
    src/Editing/RectTool.cpp
    src/Editing/RectTool.h
    src/Editing/SceneEditor.cpp
    src/Editing/SceneEditor.h
    src/Editing/BehaviorCommands.cpp
    src/Editing/BehaviorEdit.cpp
    src/Editing/BehaviorEdit.h
    src/Editing/BehaviorEditCommands.cpp
    src/Editing/BehaviorJson.h
    src/Editing/SoundCommands.cpp
    src/Editing/TextureChannels.cpp
    src/Editing/TextureChannels.h
    src/Editing/TilePainter.cpp
    src/Editing/TilePainter.h
    src/Editing/TilemapCommands.cpp
    src/Editing/TilemapCommands.h
    src/Editing/UiCommands.cpp
    src/EditorMainWindow.cpp
    src/EditorMainWindow.h
    src/EditorTheme.cpp
    src/EditorTheme.h
    src/Mcp/EditorArguments.cpp
    src/Mcp/EditorArguments.h
    src/Mcp/McpHttpServer.cpp
    src/Mcp/McpHttpServer.h
    src/Mcp/McpProtocol.cpp
    src/Mcp/McpProtocol.h
    src/Panels/AnchorPresetButton.cpp
    src/Panels/AnchorPresetButton.h
    src/Panels/AssetsDock.cpp
    src/Panels/AssetsDock.h
    src/Panels/AnimationDock.cpp
    src/Panels/AnimationDock.h
    src/Panels/AnimationTimeline.cpp
    src/Panels/AnimationTimeline.h
    src/Panels/AudioDock.cpp
    src/Panels/AudioDock.h
    src/Panels/InputDock.cpp
    src/Panels/InputDock.h
    src/Panels/LayersDock.cpp
    src/Panels/LayersDock.h
    src/Panels/BehaviorGraphView.cpp
    src/Panels/BehaviorGraphView.h
    src/Panels/BehaviorTreeDock.cpp
    src/Panels/BehaviorTreeDock.h
    src/Panels/ColorPicker.cpp
    src/Panels/ColorPicker.h
    src/Panels/ConsoleDock.cpp
    src/Panels/ConsoleDock.h
    src/Panels/DebugDock.cpp
    src/Panels/DebugDock.h
    src/Panels/ExportDialog.cpp
    src/Panels/ExportDialog.h
    src/Panels/FieldWidgets.h
    src/Panels/FittingScrollArea.cpp
    src/Panels/FittingScrollArea.h
    src/Panels/FlowView.cpp
    src/Panels/FlowView.h
    src/Panels/HierarchyDock.cpp
    src/Panels/HierarchyDock.h
    src/Panels/InspectorDock.cpp
    src/Panels/InspectorDock.h
    src/Panels/MaterialEditorDock.cpp
    src/Panels/MaterialEditorDock.h
    src/Panels/NumberScrub.cpp
    src/Panels/NumberScrub.h
    src/Panels/RenderGraphDock.cpp
    src/Panels/RenderGraphDock.h
    src/Panels/SceneSettingsDock.cpp
    src/Panels/SceneSettingsDock.h
    src/Panels/SettingsDialog.cpp
    src/Panels/SettingsDialog.h
    src/Panels/SoundGroupEditorDock.cpp
    src/Panels/SoundGroupEditorDock.h
    src/Panels/StatsDock.cpp
    src/Panels/StatsDock.h
    src/Panels/TextureViewerDock.cpp
    src/Panels/TextureViewerDock.h
    src/Panels/TilePaletteDock.cpp
    src/Panels/TilePaletteDock.h
    src/Panels/TreeBranches.h
    src/Panels/WheelGuard.cpp
    src/Panels/WheelGuard.h
    src/Project/ExportCommands.cpp
    src/Project/ExportCommands.h
    src/Project/ProjectShaders.cpp
    src/Project/ProjectShaders.h
    src/Project/SceneDocument.cpp
    src/Project/SceneDocument.h
    src/ViewportWidget.cpp
    src/ViewportWidget.h
    src/Viewports/AspectFrame.cpp
    src/Viewports/AspectFrame.h
    src/Viewports/CaptureTools.cpp
    src/Viewports/CaptureTools.h
    src/Viewports/DebugTools.cpp
    src/Viewports/DebugTools.h
    src/Viewports/EditorCamera.cpp
    src/Viewports/EditorCamera.h
    src/Viewports/GameTypes.h
    src/Viewports/GameViewportDock.cpp
    src/Viewports/GameViewportDock.h
    src/Viewports/PanelPicks.cpp
    src/Viewports/PanelPicks.h
    src/Viewports/QtInputSource.cpp
    src/Viewports/QtInputSource.h
    src/Viewports/ViewportController.cpp
    src/Viewports/ViewportController.h
    src/WindowPlacement.cpp
    src/WindowPlacement.h)
target_include_directories(Meow2EditorCore PUBLIC src)
target_link_libraries(Meow2EditorCore PUBLIC Meow2::Engine Qt6::Widgets)
# The MCP server's HTTP transport (techstack.md §20); only McpHttpServer.cpp includes it.
target_link_libraries(Meow2EditorCore PRIVATE httplib::httplib)
# The asset icons (assets/icons/assets/*.svg, docs/wiki/Theme.md) built into the editor as resources
# (:/icons/<Name>.svg). Drawing SVG needs Qt's Svg module, part of a standard Qt install; without it the Assets dock
# falls back to Qt's own file icons.
find_package(Qt6 QUIET COMPONENTS Svg)
if(TARGET Qt6::Svg)
    target_link_libraries(Meow2EditorCore PUBLIC Qt6::Svg)
    target_compile_definitions(Meow2EditorCore PUBLIC MEOW2_EDITOR_SVG_ICONS=1)
else()
    message(STATUS "Qt Svg not found: the editor's Assets dock uses Qt's own file icons")
endif()
file(GLOB meow2AssetIcons CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/assets/icons/assets/*.svg")
qt_add_resources(Meow2EditorCore "assetIcons" PREFIX "/icons" BASE "${PROJECT_SOURCE_DIR}/assets/icons/assets"
                 FILES ${meow2AssetIcons})
# The theme's own small icons (:/ui/<Name>.svg), named by the style sheet.
file(GLOB meow2UiIcons CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/assets/icons/ui/*.svg")
qt_add_resources(Meow2EditorCore "uiIcons" PREFIX "/ui" BASE "${PROJECT_SOURCE_DIR}/assets/icons/ui"
                 FILES ${meow2UiIcons})
meow2_set_warnings(Meow2EditorCore)
set_target_properties(Meow2EditorCore PROPERTIES FOLDER "Apps")
meow2_source_groups(Meow2EditorCore)

add_executable(Meow2Editor src/main.cpp)
target_link_libraries(Meow2Editor PRIVATE Meow2EditorCore)
meow2_set_warnings(Meow2Editor)
set_target_properties(Meow2Editor PROPERTIES FOLDER "Apps")
# No meow2_track_global_new(): on Windows each DLL binds operator new/delete itself, and Qt's DLLs delete objects
# our exe allocated (a parent widget deletes its children), so a replaced operator new would mix allocators and
# corrupt the heap. The editor uses the normal heap; library allocator hooks are still tracked (techstack.md §6).
meow2_deploy_qt(Meow2Editor)
if(TARGET Meow2Shaders)
    add_dependencies(Meow2Editor Meow2Shaders) # the viewports draw with the cooked shaders next to the exe
endif()
if(TARGET meow2_scripting_dotnet)
    add_dependencies(Meow2Editor meow2_scripting_dotnet) # C# scripts: the managed host in dotnet/ next to the exe
endif()
if(MEOW2_RHI_D3D12)
    meow2_use_agility(Meow2Editor) # the D3D12 runtime in D3D12/ next to the exe
endif()
meow2_use_fsr(Meow2Editor) # AMD FSR in FSR/ next to the exe; does nothing without MEOW2_FSR
if(MEOW2_SHADER_TOOLS)
    # Compiles a project's compute shaders (docs/wiki/ComputeShaders.md): in the release zip too, with its licences.
    meow2_copy_dxc_runtime(Meow2Editor)
    install(FILES ${meow2DxcRuntime} DESTINATION ${MEOW2_INSTALL_DIR})
    if(WIN32)
        install(FILES "${meow2DxcDir}/LICENSE-LLVM.txt" "${meow2DxcDir}/LICENCE-MIT.txt" DESTINATION DXC)
    endif()
endif()
meow2_gui_subsystem_in_release(Meow2Editor) # no console window in Release

# Release zip (cmake/Meow2Packaging.cmake): the editor, then Qt's deploy script, which runs windeployqt on the
# installed exe and copies Qt's DLLs, plugins and a qt.conf next to it. qoffscreen is included so the packaged editor
# can be smoke-tested without a desktop (cmake/TestPackage.cmake). This lives here, not in the packaging module,
# because Qt's CMake functions only exist where find_package(Qt6) ran.
meow2_install_app(Meow2Editor)
meow2_app_icon(Meow2Editor Meow2Editor)        # the cat with an E badge
meow2_app_fonts(Meow2Editor)
qt_generate_deploy_app_script(
    TARGET Meow2Editor
    OUTPUT_SCRIPT meow2EditorDeployScript
    NO_TRANSLATIONS
    NO_UNSUPPORTED_PLATFORM_ERROR
    DEPLOY_TOOL_OPTIONS --include-plugins qoffscreen --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw)
install(CODE "set(QT_DEPLOY_BIN_DIR \"${MEOW2_INSTALL_DIR}\")") # the script defaults to bin/
install(SCRIPT "${meow2EditorDeployScript}")
meow2_source_groups(Meow2Editor)
# Started from the Visual Studio solution, log into the repository's (git-ignored) logs/ folder and keep the
# settings in its (git-ignored) config/ folder.
set_target_properties(Meow2Editor PROPERTIES VS_DEBUGGER_COMMAND_ARGUMENTS
    "--log-dir \"${PROJECT_SOURCE_DIR}/logs\" --config \"${PROJECT_SOURCE_DIR}/config/Meow2Editor.toml\"")

# Smoke runs use Qt's offscreen platform (no desktop needed, e.g. Linux CI), run 3 frames and exit. They use their own
# config file in the build tree, so they never touch the settings next to the exe.
set(meow2SmokeArgs
    --config "${CMAKE_CURRENT_BINARY_DIR}/smoke/$<CONFIG>/Meow2Editor.toml"
    --set platform.videoDriver=offscreen --set app.quitAfterFrames=3)
meow2_add_smoke_test(Smoke.Editor.Runs Meow2Editor "Meow2Editor.*${PROJECT_VERSION}" ARGS ${meow2SmokeArgs})
meow2_add_smoke_test(Smoke.Editor.OpensWindow Meow2Editor "Ran 3 frames" ARGS ${meow2SmokeArgs})

if(MEOW2_BUILD_TESTS)
    add_subdirectory(tests)
endif()
