# Meow2Editor tests: the editor's Qt code, on Qt's offscreen platform (no desktop needed).
meow2_add_test_suite(
    TARGET    Meow2EditorTests
    MODULE    Editor
    SOURCES
        AssetEditorsTests.cpp
        BehaviorEditTests.cpp
        BehaviorTreeDockTests.cpp
        CameraIconsTests.cpp
        EffectCommandsTests.cpp
        NebulaCommandsTests.cpp
        StarCommandsTests.cpp
        CaptureToolsTests.cpp
        ComputeCommandsTests.cpp
        ClickSelectionTests.cpp
        ConsoleDockTests.cpp
        DebugToolsTests.cpp
        EditingDocksTests.cpp
        EditorCommandRegistryTests.cpp
        EditorCameraTests.cpp
        EditorCommandsTests.cpp
        EditorTestRig.h
        EditorThemeTests.cpp
        ExportTests.cpp
        GizmoTests.cpp
        InputCommandsTests.cpp
        LayerCommandsTests.cpp
        MainWindowTests.cpp
        McpTests.cpp
        NavigationCommandsTests.cpp
        PanelPicksTests.cpp
        PlayModeTests.cpp
        PrefabCommandsTests.cpp
        QtInputSourceTests.cpp
        QtTestApplication.h
        RectToolTests.cpp
        SceneDocumentTests.cpp
        SceneEditorTests.cpp
        SettingsDialogTests.cpp
        TilePainterTests.cpp
        UndoStackTests.cpp
        ViewportCommandsTests.cpp
        ViewportWidgetTests.cpp
        WheelGuardTests.cpp
        WindowPlacementTests.cpp
    LIBRARIES Meow2EditorCore)
# The theme tests load the bundled font from the source tree.
target_include_directories(Meow2EditorTests PRIVATE "${PROJECT_SOURCE_DIR}/Meow2Engine/tests") # Assets/SkinnedBar.h
target_compile_definitions(Meow2EditorTests PRIVATE MEOW2_FONTS_DIR="${PROJECT_SOURCE_DIR}/assets/fonts")
# The MCP tests talk HTTP to the server (an httplib client), and start the editor itself headless.
target_link_libraries(Meow2EditorTests PRIVATE httplib::httplib)
target_compile_definitions(Meow2EditorTests PRIVATE MEOW2_EDITOR_EXE="$<TARGET_FILE:Meow2Editor>")
# Deploy after the editor: both copy the same Qt DLLs into bin/, and two copies at once would collide.
add_dependencies(Meow2EditorTests Meow2Editor)
meow2_deploy_qt(Meow2EditorTests)

# The editor's renderer on a real GPU (offscreen viewports, no window): off by default like the engine's GPU tests.
if(MEOW2_GPU_TESTS AND MEOW2_SHADER_TOOLS)
    meow2_add_test_suite(
        TARGET    Meow2EditorGpuTests
        MODULE    EditorGpu
        LABELS    gpu
        SOURCES   EditorRendererTests.cpp
        LIBRARIES Meow2EditorCore)
    target_compile_definitions(Meow2EditorGpuTests PRIVATE MEOW2_COOKED_DIR="${MEOW2_COOKED_DIR}"
        MEOW2_TEST_FONT="${PROJECT_SOURCE_DIR}/assets/fonts/BarlowSemiCondensed/BarlowSemiCondensed-Regular.ttf")
    # It uses no Qt itself (windeployqt refuses such an exe); Qt's DLLs, if any part needs them, are already in bin/
    # from the editor's deploy.
    add_dependencies(Meow2EditorGpuTests Meow2Editor Meow2Shaders)
    target_include_directories(Meow2EditorGpuTests PRIVATE "${PROJECT_SOURCE_DIR}/Meow2Engine/tests") # ComputeTestProgram.h
    if(MEOW2_SHADER_TOOLS)
        meow2_copy_dxc_runtime(Meow2EditorGpuTests) # one test compiles a project's compute shader
    endif()
endif()
