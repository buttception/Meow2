# Third-party libraries from external/ (git submodules, techstack.md §4) used by the engine.
# GoogleTest is set up separately in Meow2Tests.cmake (tests only).
#
# Every library is added with EXCLUDE_FROM_ALL (only built when something links it) and SYSTEM
# (its headers are system headers, so our strict warnings never fire on its code). Their targets
# never get meow2_set_warnings(). They are linked PRIVATE: no third-party header appears in
# Meow2's public headers (AGENTS.md §3). The exceptions are tl::expected (Result<T> is part of
# the public API until C++23 std::expected), DirectXMath (Meow2/Math) and EnTT (its registry and
# views are the Scene API, techstack.md §25).

# meow2_require_submodule(<name> <dir>)
#   Stops with a helpful message when a submodule folder is empty (cloned without
#   --recurse-submodules).
function(meow2_require_submodule name dir)
    if(NOT EXISTS "${dir}/CMakeLists.txt")
        message(FATAL_ERROR
            "${name} is missing (${dir} is empty).\n"
            "Fetch the submodules with:\n"
            "  git submodule update --init --recursive")
    endif()
endfunction()

# ---- tl::expected (Result<T>, techstack.md §3) ---------------------------------------------------
# Header-only. Its own CMakeLists.txt includes CTest and enables its tests (downloading Catch2),
# which would add CDash targets to our build, so we define a small INTERFACE target over its
# include folder instead of add_subdirectory(). Include it only through <Meow2/Core/Result.h>.
set(meow2ExpectedDir "${PROJECT_SOURCE_DIR}/external/expected")
meow2_require_submodule(tl::expected "${meow2ExpectedDir}")

add_library(meow2_tl_expected INTERFACE)
target_include_directories(meow2_tl_expected SYSTEM INTERFACE "${meow2ExpectedDir}/include")
add_library(tl::expected ALIAS meow2_tl_expected)

# ---- spdlog (logging, techstack.md §7) ----------------------------------------------------------
set(meow2SpdlogDir "${PROJECT_SOURCE_DIR}/external/spdlog")
meow2_require_submodule(spdlog "${meow2SpdlogDir}")

set(SPDLOG_BUILD_SHARED OFF)            # static library, linked into Meow2Engine
set(SPDLOG_BUILD_EXAMPLE OFF)
set(SPDLOG_BUILD_TESTS OFF)
set(SPDLOG_BUILD_BENCH OFF)
set(SPDLOG_INSTALL OFF)
set(SPDLOG_DISABLE_DEFAULT_LOGGER ON)   # no global default logger: loggers are injected (§18)
set(SPDLOG_PREVENT_CHILD_FD ON)         # child processes (tools we launch, death tests) don't inherit log files
if(WIN32)
    # File names as wchar_t on Windows, so log folders with non-ASCII characters work
    # (the narrow Windows file APIs use the ANSI code page, not UTF-8).
    set(SPDLOG_WCHAR_FILENAMES ON)
endif()

add_subdirectory("${meow2SpdlogDir}" "${PROJECT_BINARY_DIR}/external/spdlog" EXCLUDE_FROM_ALL SYSTEM)
set_target_properties(spdlog PROPERTIES FOLDER "External/spdlog") # IDE solution folder

# ---- toml++ (config files, techstack.md §3) -----------------------------------------------------
# Header-only. As with tl::expected, its own CMakeLists.txt is skipped (it would add install and test
# targets); a small INTERFACE target over its include folder is enough. Only src/Core/Config/Config.cpp
# includes it. TOML_EXCEPTIONS=0: parse errors come back as a value we turn into Result<T>, not as a throw.
set(meow2TomlDir "${PROJECT_SOURCE_DIR}/external/tomlplusplus")
meow2_require_submodule(toml++ "${meow2TomlDir}")

add_library(meow2_tomlplusplus INTERFACE)
target_include_directories(meow2_tomlplusplus SYSTEM INTERFACE "${meow2TomlDir}/include")
target_compile_definitions(meow2_tomlplusplus INTERFACE TOML_EXCEPTIONS=0)
add_library(tomlplusplus::tomlplusplus ALIAS meow2_tomlplusplus)

# ---- DirectXMath (math, techstack.md §10) ---------------------------------------------------------
# Header-only; its own CMakeLists.txt is skipped (install and test targets). Linked PUBLIC by Meow2Engine:
# Meow2/Math exposes its types (the public-header exception). DirectXMath includes "sal.h", which only the
# Windows SDK has, so GCC/Clang get a shim that defines the annotations as nothing.
set(meow2DirectXMathDir "${PROJECT_SOURCE_DIR}/external/DirectXMath")
meow2_require_submodule(DirectXMath "${meow2DirectXMathDir}")

add_library(meow2_directxmath INTERFACE)
target_include_directories(meow2_directxmath SYSTEM INTERFACE "${meow2DirectXMathDir}/Inc")
if(NOT WIN32)
    target_include_directories(meow2_directxmath SYSTEM INTERFACE "${PROJECT_SOURCE_DIR}/Meow2Engine/shims")
endif()
add_library(DirectXMath::DirectXMath ALIAS meow2_directxmath)

# ---- EnTT (entities and components, techstack.md §25) --------------------------------------------
# Header-only. Its own CMakeLists.txt is skipped like the others (install, test and testbed targets); a
# small INTERFACE target over src/ is enough. Linked PUBLIC by Meow2Engine: Meow2/Scene/Scene.h exposes
# the registry and views (the owner-approved public-header exception).
set(meow2EnttDir "${PROJECT_SOURCE_DIR}/external/entt")
meow2_require_submodule(EnTT "${meow2EnttDir}")

add_library(meow2_entt INTERFACE)
target_include_directories(meow2_entt SYSTEM INTERFACE "${meow2EnttDir}/src")
add_library(EnTT::EnTT ALIAS meow2_entt)

# ---- SDL3 (window, input, gamepads; techstack.md §9) ---------------------------------------------
# Static library, linked into Meow2Engine; only src/Platform/**/Sdl/ include its headers. Subsystems the
# engine doesn't use are off: rendering goes through our own RHI (no SDL_Render/SDL_GPU), and audio and
# camera come back with their own features. Joystick/HIDAPI/haptic stay on for gamepads (M2 input).
set(meow2SdlDir "${PROJECT_SOURCE_DIR}/external/SDL")
meow2_require_submodule(SDL3 "${meow2SdlDir}")

set(SDL_SHARED OFF)
set(SDL_STATIC ON)
set(SDL_TEST_LIBRARY OFF)
set(SDL_TESTS OFF)
set(SDL_EXAMPLES OFF)
set(SDL_INSTALL OFF)
set(SDL_DISABLE_INSTALL ON)
set(SDL_AUDIO OFF)
set(SDL_CAMERA OFF)
set(SDL_GPU OFF)
set(SDL_RENDER OFF)
set(SDL_DIALOG OFF)
set(SDL_TRAY OFF)
set(SDL_OFFSCREEN ON) # the "offscreen" video driver: tests and smoke runs without a desktop (Linux CI)

add_subdirectory("${meow2SdlDir}" "${PROJECT_BINARY_DIR}/external/SDL" EXCLUDE_FROM_ALL SYSTEM)
foreach(meow2SdlTarget IN ITEMS SDL3-static SDL_uclibc)
    if(TARGET ${meow2SdlTarget})
        set_target_properties(${meow2SdlTarget} PROPERTIES FOLDER "External/SDL3") # IDE solution folder
    endif()
endforeach()
if(MSVC)
    # SDL compiles SDL_mslibc.c with /GL- (it must not be link-time optimised), which clashes with its precompiled
    # header in builds with LTO (warning C4652 in Release). Skipping the PCH for that file only removes the clash.
    set_source_files_properties("${meow2SdlDir}/src/stdlib/SDL_mslibc.c" DIRECTORY "${meow2SdlDir}"
        PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()

# ---- enkiTS (job system, techstack.md §19) -----------------------------------------------------------------------
# Static library; only src/Core/Jobs/Enkits/ includes it. The C interface, examples and install rules are off.
set(meow2EnkitsDir "${PROJECT_SOURCE_DIR}/external/enkiTS")
meow2_require_submodule(enkiTS "${meow2EnkitsDir}")

set(ENKITS_BUILD_C_INTERFACE OFF)
set(ENKITS_BUILD_EXAMPLES OFF)
set(ENKITS_BUILD_SHARED OFF)
set(ENKITS_INSTALL OFF)
add_subdirectory("${meow2EnkitsDir}" "${PROJECT_BINARY_DIR}/external/enkiTS" EXCLUDE_FROM_ALL SYSTEM)
set_target_properties(enkiTS PROPERTIES FOLDER "External/enkiTS")

# ---- Tracy client (profiler, techstack.md §3/§4) ------------------------------------------------------------------
# Static client library; only src/Core/Profiling/Tracy/ includes it. Profiling is on in Debug and RelWithDebInfo and
# compiled out of Release (and of sanitizer builds via MEOW2_PROFILING=OFF): TRACY_ENABLE is added per configuration
# below instead of with Tracy's own (configuration-wide) option.
#   - TRACY_ON_DEMAND: nothing is recorded until a viewer connects, so an unprofiled run costs next to nothing.
#   - TRACY_ONLY_LOCALHOST + TRACY_NO_BROADCAST: the client listens on 127.0.0.1 only and never announces itself on
#     the network.
#   - TRACY_NO_CRASH_HANDLER: our CrashHandler owns the crash hooks (techstack.md §8).
option(MEOW2_PROFILING "Tracy profiling in Debug and RelWithDebInfo builds" ON)
set(meow2TracyDir "${PROJECT_SOURCE_DIR}/external/tracy")
meow2_require_submodule(Tracy "${meow2TracyDir}")

set(TRACY_STATIC ON)
set(TRACY_ENABLE OFF)
set(TRACY_ON_DEMAND ON)
set(TRACY_ONLY_LOCALHOST ON)
set(TRACY_NO_BROADCAST ON)
set(TRACY_NO_CRASH_HANDLER ON)
add_subdirectory("${meow2TracyDir}" "${PROJECT_BINARY_DIR}/external/tracy" EXCLUDE_FROM_ALL SYSTEM)
set(meow2ProfilingEnabled "$<AND:$<BOOL:${MEOW2_PROFILING}>,$<NOT:$<CONFIG:Release,MinSizeRel>>>")
target_compile_definitions(TracyClient PUBLIC "$<${meow2ProfilingEnabled}:TRACY_ENABLE>")
set_target_properties(TracyClient PROPERTIES FOLDER "External/Tracy")

# ---- glTF, images and fonts (cgltf, stb_image, stb_truetype; techstack.md §4, §13) --------------------
# All are single headers whose implementation is compiled once, in its own library, so the engine's warnings don't
# apply to it. Only src/Assets/Gltf/, src/Assets/Texture/ and src/Assets/Font/ include them. Their memory goes
# through the engine's allocator hooks (MemTag::Assets): cgltf's through its options, stb_image's and
# stb_truetype's through the meow2Stb* functions the engine defines.
set(meow2CgltfDir "${PROJECT_SOURCE_DIR}/external/cgltf")
if(NOT EXISTS "${meow2CgltfDir}/cgltf.h")
    message(FATAL_ERROR "cgltf is missing (${meow2CgltfDir} is empty).\n"
                        "Fetch the submodules with:\n  git submodule update --init --recursive")
endif()
add_library(meow2_cgltf STATIC "${PROJECT_SOURCE_DIR}/Meow2Engine/src/Assets/Gltf/Cgltf.cpp")
target_include_directories(meow2_cgltf SYSTEM PUBLIC "${meow2CgltfDir}")
if(MSVC)
    target_compile_definitions(meow2_cgltf PRIVATE _CRT_SECURE_NO_WARNINGS) # fopen and strncpy in its file loader
endif()
set_target_properties(meow2_cgltf PROPERTIES FOLDER "External")

add_library(meow2_stb_image STATIC "${PROJECT_SOURCE_DIR}/Meow2Engine/src/Assets/Texture/StbImage.cpp"
    "${PROJECT_SOURCE_DIR}/Meow2Engine/src/Assets/Texture/StbImageWrite.cpp" # PNG writing too (golden images)
    "${PROJECT_SOURCE_DIR}/Meow2Engine/src/Assets/Font/StbTruetype.cpp") # and font rasterising (game UI, M12)
target_include_directories(meow2_stb_image SYSTEM PUBLIC "${PROJECT_SOURCE_DIR}/external/stb")
# Its allocation hooks (meow2StbMalloc, meow2StbFree) are defined in the engine (src/Assets/Texture/Image.cpp). A
# program that cooks fonts but never decodes images wouldn't otherwise pull that file in: GNU ld reads static
# libraries once, in order. Linking the engine after this library (link only: no flags or includes) resolves it.
target_link_libraries(meow2_stb_image PRIVATE "$<LINK_ONLY:Meow2Engine>")
set_target_properties(meow2_stb_image PROPERTIES FOLDER "External")

# ---- meshoptimizer (mesh optimisation and meshlets; techstack.md §4, §11) ----------------------------
# Built from its sources, without its CMake project (which adds install rules and options of its own), outside the
# engine's warnings. Only the parts the engine calls: vertex cache, overdraw and fetch ordering, the index remap and
# the clusterizer. Its memory goes through operator new, so the engine's global tracking counts it under the tag of a
# MemTagScope around each call. Only src/Graphics/Renderer/ includes it.
set(meow2MeshoptimizerDir "${PROJECT_SOURCE_DIR}/external/meshoptimizer")
meow2_require_submodule(meshoptimizer "${meow2MeshoptimizerDir}")
add_library(meow2_meshoptimizer STATIC
    "${meow2MeshoptimizerDir}/src/allocator.cpp" "${meow2MeshoptimizerDir}/src/clusterizer.cpp"
    "${meow2MeshoptimizerDir}/src/indexanalyzer.cpp" "${meow2MeshoptimizerDir}/src/indexgenerator.cpp"
    "${meow2MeshoptimizerDir}/src/meshletutils.cpp"
    "${meow2MeshoptimizerDir}/src/overdrawoptimizer.cpp" "${meow2MeshoptimizerDir}/src/vcacheoptimizer.cpp"
    "${meow2MeshoptimizerDir}/src/simplifier.cpp"
    "${meow2MeshoptimizerDir}/src/vfetchoptimizer.cpp")
target_include_directories(meow2_meshoptimizer SYSTEM PUBLIC "${meow2MeshoptimizerDir}/src")
set_target_properties(meow2_meshoptimizer PROPERTIES FOLDER "External")

# ---- Dear ImGui (Meow2Renderer's UI; techstack.md §2, §4) ------------------------------------------
# Built only with the Renderer, which is its one user; never part of the engine or the player. Its own backends aren't
# compiled: Meow2Renderer draws it through the RHI and feeds it engine input events.
if(MEOW2_BUILD_RENDERER)
    set(meow2ImguiDir "${PROJECT_SOURCE_DIR}/external/imgui")
    if(NOT EXISTS "${meow2ImguiDir}/imgui.h")
        message(FATAL_ERROR "Dear ImGui is missing (${meow2ImguiDir} is empty).\n"
                            "Fetch the submodules with:\n  git submodule update --init --recursive")
    endif()
    add_library(meow2_imgui STATIC
        "${meow2ImguiDir}/imgui.cpp" "${meow2ImguiDir}/imgui_demo.cpp" "${meow2ImguiDir}/imgui_draw.cpp"
        "${meow2ImguiDir}/imgui_tables.cpp" "${meow2ImguiDir}/imgui_widgets.cpp")
    target_include_directories(meow2_imgui SYSTEM PUBLIC "${meow2ImguiDir}")
    # Only today's API: renamed and removed functions don't compile, so upgrades show what changed.
    target_compile_definitions(meow2_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
    set_target_properties(meow2_imgui PROPERTIES FOLDER "External")
endif()

# ---- Vulkan (headers, volk, VMA; techstack.md §4, §11) --------------------------------------------
# The app never links the Vulkan loader: volk finds it at runtime, so a machine without Vulkan gets a clear error
# (and D3D12 can still run). Only src/Graphics/Rhi/Vulkan/ includes these headers.
if(MEOW2_RHI_VULKAN)
    enable_language(C) # volk.c
    set(meow2VulkanHeadersDir "${PROJECT_SOURCE_DIR}/external/Vulkan-Headers")
    set(meow2VolkDir "${PROJECT_SOURCE_DIR}/external/volk")
    set(meow2VmaDir "${PROJECT_SOURCE_DIR}/external/VulkanMemoryAllocator")
    meow2_require_submodule(Vulkan-Headers "${meow2VulkanHeadersDir}")
    meow2_require_submodule(volk "${meow2VolkDir}")
    meow2_require_submodule(VulkanMemoryAllocator "${meow2VmaDir}")

    add_library(meow2_volk STATIC "${meow2VolkDir}/volk.c")
    target_include_directories(meow2_volk SYSTEM PUBLIC "${meow2VulkanHeadersDir}/include" "${meow2VolkDir}")
    target_compile_definitions(meow2_volk PUBLIC VK_NO_PROTOTYPES)
    if(WIN32)
        target_compile_definitions(meow2_volk PUBLIC VK_USE_PLATFORM_WIN32_KHR)
    else()
        target_compile_definitions(meow2_volk PUBLIC VK_USE_PLATFORM_XLIB_KHR VK_USE_PLATFORM_WAYLAND_KHR)
    endif()
    target_link_libraries(meow2_volk PUBLIC ${CMAKE_DL_LIBS})
    set_target_properties(meow2_volk PROPERTIES FOLDER "External")

    # VMA's implementation, in its own library so the engine's warnings don't apply to it.
    add_library(meow2_vma STATIC "${PROJECT_SOURCE_DIR}/Meow2Engine/src/Graphics/Rhi/Vulkan/VulkanMemoryAllocator.cpp")
    target_include_directories(meow2_vma SYSTEM PUBLIC "${meow2VmaDir}/include")
    target_link_libraries(meow2_vma PUBLIC meow2_volk)
    if(WIN32)
        target_compile_definitions(meow2_vma PUBLIC NOMINMAX) # VMA includes <windows.h>
    endif()
    set_target_properties(meow2_vma PROPERTIES FOLDER "External")
endif()

# ---- D3D12 (DirectX-Headers, D3D12MA; techstack.md §4, §11) -----------------------------------------
# The headers match the Agility SDK (cmake/Meow2Agility.cmake) version for version, so the code sees the same API as
# the runtime it loads. They come before the Windows SDK's own d3d12.h on the include path. Only
# src/Graphics/Rhi/D3D12/ includes them.
if(MEOW2_RHI_D3D12)
    set(meow2DirectXHeadersDir "${PROJECT_SOURCE_DIR}/external/DirectX-Headers")
    set(meow2D3d12maDir "${PROJECT_SOURCE_DIR}/external/D3D12MemoryAllocator")
    meow2_require_submodule(DirectX-Headers "${meow2DirectXHeadersDir}")
    meow2_require_submodule(D3D12MemoryAllocator "${meow2D3d12maDir}")

    add_library(meow2_directx_headers INTERFACE)
    target_include_directories(meow2_directx_headers SYSTEM BEFORE INTERFACE
        "${meow2DirectXHeadersDir}/include/directx" "${meow2DirectXHeadersDir}/include")
    target_compile_definitions(meow2_directx_headers INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(meow2_directx_headers INTERFACE d3d12 dxgi dxguid)

    # D3D12MA's implementation, in its own library so the engine's warnings don't apply to it.
    add_library(meow2_d3d12ma STATIC "${meow2D3d12maDir}/src/D3D12MemAlloc.cpp")
    target_include_directories(meow2_d3d12ma SYSTEM PUBLIC "${meow2D3d12maDir}/include")
    target_compile_definitions(meow2_d3d12ma PUBLIC D3D12MA_USING_DIRECTX_HEADERS)
    target_link_libraries(meow2_d3d12ma PUBLIC meow2_directx_headers)
    set_target_properties(meow2_d3d12ma PROPERTIES FOLDER "External")
endif()

# ---- DirectXTex (texture cooking: BC7 and BC5 compression; techstack.md §4, §13a) ----------------------------------
# Microsoft's texture library, compiled here from its sources rather than through its CMakeLists.txt: that one always
# adds install rules (its library, headers and CMake package would land in our release zip) and exports its target,
# which then can't link to ours. Its tools, sample and GPU (D3D11) compression aren't built, and it doesn't use
# OpenMP: the cooker spreads work over the job system instead. Only src/Assets/Texture/ includes it.
set(meow2DirectXTexDir "${PROJECT_SOURCE_DIR}/external/DirectXTex")
meow2_require_submodule(DirectXTex "${meow2DirectXTexDir}")
set(meow2DirectXTexSources
    BC.cpp BC4BC5.cpp BC6HBC7.cpp DirectXTexCompress.cpp DirectXTexConvert.cpp DirectXTexDDS.cpp DirectXTexHDR.cpp
    DirectXTexImage.cpp DirectXTexMipmaps.cpp DirectXTexMisc.cpp DirectXTexNormalMaps.cpp DirectXTexPMAlpha.cpp
    DirectXTexResize.cpp DirectXTexTGA.cpp DirectXTexUtil.cpp)
if(WIN32)
    list(APPEND meow2DirectXTexSources DirectXTexFlipRotate.cpp DirectXTexWIC.cpp) # as its own build does
endif()
list(TRANSFORM meow2DirectXTexSources PREPEND "${meow2DirectXTexDir}/DirectXTex/")
add_library(meow2_directxtex STATIC ${meow2DirectXTexSources})
target_include_directories(meow2_directxtex SYSTEM PUBLIC "${meow2DirectXTexDir}/DirectXTex")
target_link_libraries(meow2_directxtex PUBLIC meow2_directxmath)
if(WIN32)
    target_link_libraries(meow2_directxtex PUBLIC ole32) # CoCreateInstance, for WIC
else()
    # dxgiformat.h and the Windows types it needs, from DirectX-Headers' stubs for non-Windows builds.
    set(meow2DirectXHeadersDir "${PROJECT_SOURCE_DIR}/external/DirectX-Headers")
    meow2_require_submodule(DirectX-Headers "${meow2DirectXHeadersDir}")
    target_include_directories(meow2_directxtex SYSTEM PUBLIC
        "${meow2DirectXHeadersDir}/include" "${meow2DirectXHeadersDir}/include/wsl/stubs")
    target_compile_definitions(meow2_directxtex PUBLIC USING_DIRECTX_HEADERS)
    # DirectXTex's sources include DirectX-Headers' d3d12.h before anything includes sal.h, and the WSL stubs only
    # define some of its annotations; on Windows the SDK's headers bring sal.h in first. So our shim (all the
    # annotations these libraries use, as nothing) is included ahead of every DirectXTex source.
    target_compile_options(meow2_directxtex PRIVATE -include "${PROJECT_SOURCE_DIR}/Meow2Engine/shims/sal.h")
endif()
if(MEOW2_SANITIZER STREQUAL "address")
    # UBSan finds undefined behaviour inside DirectXTex's BC7 encoder (BC6HBC7.cpp), in code we don't edit:
    # - ComputeError reads its byte-aligned LDRColorA through DirectXMath's 4-byte-aligned XMUBYTE4 (misaligned load);
    # - Quantize shifts by 7 - uPrec, which is -1 for 8-bit precision (a negative shift).
    # Both give the right result on x64 and arm64 (unaligned loads are allowed; the shift count is masked), and the
    # tests check the encoded colours. UBSan stops at the first one it meets, so it's off for this library only;
    # AddressSanitizer still checks it for out-of-bounds and use-after-free, and the engine keeps every check.
    target_compile_options(meow2_directxtex PRIVATE -fno-sanitize=undefined)
endif()
set_target_properties(meow2_directxtex PROPERTIES FOLDER "External")
add_library(DirectXTex::DirectXTex ALIAS meow2_directxtex)

# ---- cpp-httplib (the editor's MCP server, techstack.md §20) --------------------------------------------------------
# Header-only (one httplib.h); its own CMakeLists.txt is skipped (install rules, OpenSSL/zlib/brotli options we don't
# use: the server is plain HTTP on 127.0.0.1). Only Meow2Editor/src/Mcp/McpHttpServer.cpp includes it. Its sockets need
# ws2_32 on Windows and its thread pool a threads library elsewhere.
set(meow2HttplibDir "${PROJECT_SOURCE_DIR}/external/cpp-httplib")
meow2_require_submodule(cpp-httplib "${meow2HttplibDir}")
find_package(Threads REQUIRED)

add_library(meow2_httplib INTERFACE)
target_include_directories(meow2_httplib SYSTEM INTERFACE "${meow2HttplibDir}")
target_link_libraries(meow2_httplib INTERFACE Threads::Threads)
if(WIN32)
    target_link_libraries(meow2_httplib INTERFACE ws2_32)
endif()
add_library(httplib::httplib ALIAS meow2_httplib)

# ---- Physics backend (techstack.md §14) ----------------------------------------------------------------------------
# MEOW2_PHYSICS_BACKEND picks which src/Physics/<Backend>/ the engine compiles: Jolt (default), or None (the engine
# without physics; PhysicsWorld::create() then reports Unsupported). Box3D can be added as another value later.
set(MEOW2_PHYSICS_BACKEND "Jolt" CACHE STRING "Physics library: Jolt or None")
set_property(CACHE MEOW2_PHYSICS_BACKEND PROPERTY STRINGS Jolt None)
if(NOT MEOW2_PHYSICS_BACKEND MATCHES "^(Jolt|None)$")
    message(FATAL_ERROR "MEOW2_PHYSICS_BACKEND must be Jolt or None, not '${MEOW2_PHYSICS_BACKEND}'")
endif()
message(STATUS "Physics: ${MEOW2_PHYSICS_BACKEND}")

# ---- Jolt Physics (the physics backend) -----------------------------------------------------------------------------
# Built from Jolt's own Jolt.cmake (it lists the sources and sets Jolt's public defines), not its Build/CMakeLists.txt
# (samples, unit tests, install rules). Jolt.cmake sets CMAKE_CXX_STANDARD 17 at the scope it's included in, so it's
# included inside a function: the setting stays there, and only the Jolt target (global, as targets are) comes out.
# SIMD: its USE_* options are left off; Jolt's Core.h detects AVX2/FMA/F16C from the compiler flags MEOW2_SIMD already
# sets for every target (cmake/Meow2Simd.cmake), so Jolt and the engine always agree on them.
# Off: the debug renderer (we draw shapes ourselves), its profiler, object streams, floating-point exceptions, GPU
# compute. Asserts on in Debug and RelWithDebInfo, routed to ours (src/Physics/Jolt/PhysicsLibraryJolt.cpp).
function(meow2_add_jolt)
    set(PHYSICS_REPO_ROOT "${PROJECT_SOURCE_DIR}/external/JoltPhysics")
    meow2_require_submodule(JoltPhysics "${PHYSICS_REPO_ROOT}/Build") # its CMakeLists.txt is there
    set(USE_ASSERTS OFF)
    set(DOUBLE_PRECISION OFF)
    set(CROSS_PLATFORM_DETERMINISTIC OFF)
    set(ENABLE_OBJECT_STREAM OFF)
    set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF)
    set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF)
    set(DEBUG_RENDERER_IN_DISTRIBUTION OFF)
    set(PROFILER_IN_DEBUG_AND_RELEASE OFF)
    set(PROFILER_IN_DISTRIBUTION OFF)
    set(JPH_BUILD_SHARED_LIBS OFF)
    include("${PHYSICS_REPO_ROOT}/Jolt/Jolt.cmake")
    target_compile_definitions(Jolt PUBLIC "$<$<CONFIG:Debug,RelWithDebInfo>:JPH_ENABLE_ASSERTS>")
    # With AVX2, Jolt also uses the LZCNT and TZCNT (BMI1) instructions. MSVC compiles their intrinsics as they are;
    # GCC and Clang only with -mlzcnt and -mbmi, which our AVX2 flags don't include. PUBLIC: the engine's Jolt files
    # inline the same functions from Jolt's headers. Every AVX2 CPU has both (Intel since Haswell, AMD since before
    # its first AVX2 parts), so this doesn't raise the baseline the startup CPU check enforces.
    if(NOT MSVC AND meow2SimdIsX64 AND MEOW2_SIMD STREQUAL "AVX2")
        target_compile_options(Jolt PUBLIC -mlzcnt -mbmi)
    endif()
    # Its headers are third-party: our warnings (meow2_set_warnings) don't apply to them in engine files.
    set_target_properties(Jolt PROPERTIES SYSTEM TRUE FOLDER "External")
endfunction()
if(MEOW2_PHYSICS_BACKEND STREQUAL "Jolt")
    meow2_add_jolt()
endif()

# ---- 2D physics backend (techstack.md §14) -------------------------------------------------------------------------
# MEOW2_PHYSICS2D_BACKEND picks which src/Physics2D/<Backend>/ the engine compiles: Box2D (default), or None (the
# engine without 2D physics; PhysicsWorld2D::create() then reports Unsupported). Independent of the 3D backend.
set(MEOW2_PHYSICS2D_BACKEND "Box2D" CACHE STRING "2D physics library: Box2D or None")
set_property(CACHE MEOW2_PHYSICS2D_BACKEND PROPERTY STRINGS Box2D None)
if(NOT MEOW2_PHYSICS2D_BACKEND MATCHES "^(Box2D|None)$")
    message(FATAL_ERROR "MEOW2_PHYSICS2D_BACKEND must be Box2D or None, not '${MEOW2_PHYSICS2D_BACKEND}'")
endif()
message(STATUS "Physics 2D: ${MEOW2_PHYSICS2D_BACKEND}")

# ---- Box2D (the 2D physics backend) ---------------------------------------------------------------------------------
# A C17 library, built from its sources without its CMake project (install rules, samples, unit tests and a Tracy it
# fetches itself), outside the engine's warnings. Its SIMD paths follow the flags MEOW2_SIMD sets for every target;
# its 8-wide contact solver needs AVX2 on MSVC, as its own build does, and Box2D picks it at runtime only on a CPU
# that has AVX2. Asserts in Debug (no NDEBUG) and, as in Box2D's own build, RelWithDebInfo; they go to ours
# (src/Physics2D/Box2D/PhysicsLibrary2DBox2D.cpp). Only src/Physics2D/Box2D/ includes it.
if(MEOW2_PHYSICS2D_BACKEND STREQUAL "Box2D")
    enable_language(C)
    set(meow2Box2dDir "${PROJECT_SOURCE_DIR}/external/box2d")
    meow2_require_submodule(box2d "${meow2Box2dDir}/src")
    file(GLOB meow2Box2dSources CONFIGURE_DEPENDS "${meow2Box2dDir}/src/*.c")
    add_library(meow2_box2d STATIC ${meow2Box2dSources})
    target_include_directories(meow2_box2d SYSTEM PUBLIC "${meow2Box2dDir}/include")
    target_include_directories(meow2_box2d PRIVATE "${meow2Box2dDir}/src")
    target_compile_definitions(meow2_box2d PUBLIC "$<$<CONFIG:RelWithDebInfo>:B2_ENABLE_ASSERT>")
    set_target_properties(meow2_box2d PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS ON
                                                 FOLDER "External")
    if(MSVC AND meow2SimdIsX64)
        set_source_files_properties("${meow2Box2dDir}/src/contact_solver_w8.c" PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    endif()
    if(UNIX)
        target_link_libraries(meow2_box2d PUBLIC m)
    endif()
endif()

# ---- Navigation backend (techstack.md §3, M15) ----------------------------------------------------------------------
# MEOW2_NAVIGATION_BACKEND picks which src/Navigation/<Backend>/ the engine compiles: Recast (default), or None (the
# engine without navigation meshes; NavMesh::build() then reports Unsupported).
set(MEOW2_NAVIGATION_BACKEND "Recast" CACHE STRING "Navigation library: Recast or None")
set_property(CACHE MEOW2_NAVIGATION_BACKEND PROPERTY STRINGS Recast None)
if(NOT MEOW2_NAVIGATION_BACKEND MATCHES "^(Recast|None)$")
    message(FATAL_ERROR "MEOW2_NAVIGATION_BACKEND must be Recast or None, not '${MEOW2_NAVIGATION_BACKEND}'")
endif()
message(STATUS "Navigation: ${MEOW2_NAVIGATION_BACKEND}")

# ---- Recast Navigation (the navigation backend) ---------------------------------------------------------------------
# Three of its libraries in one target, built from their sources without its CMake project (a demo, tests, install
# rules), outside the engine's warnings: Recast (builds meshes), Detour (finds paths) and DetourCrowd (moves groups).
# Its own asserts are on without NDEBUG and go to ours (src/Navigation/Recast/). Only src/Navigation/Recast/
# includes it.
if(MEOW2_NAVIGATION_BACKEND STREQUAL "Recast")
    set(meow2RecastDir "${PROJECT_SOURCE_DIR}/external/recastnavigation")
    meow2_require_submodule(recastnavigation "${meow2RecastDir}/Recast")
    file(GLOB meow2RecastSources CONFIGURE_DEPENDS "${meow2RecastDir}/Recast/Source/*.cpp"
                                                   "${meow2RecastDir}/Detour/Source/*.cpp"
                                                   "${meow2RecastDir}/DetourCrowd/Source/*.cpp")
    add_library(meow2_recast STATIC ${meow2RecastSources})
    target_include_directories(meow2_recast SYSTEM PUBLIC "${meow2RecastDir}/Recast/Include"
                                                          "${meow2RecastDir}/Detour/Include"
                                                          "${meow2RecastDir}/DetourCrowd/Include")
    set_target_properties(meow2_recast PROPERTIES FOLDER "External")
endif()

# ---- Audio backend (techstack.md §3, M11) ---------------------------------------------------------------------------
# MEOW2_AUDIO_BACKEND picks which src/Audio/<Backend>/ the engine compiles: Miniaudio (default), or None (the engine
# without sound; AudioSystem::create() then reports Unsupported).
set(MEOW2_AUDIO_BACKEND "Miniaudio" CACHE STRING "Audio library: Miniaudio or None")
set_property(CACHE MEOW2_AUDIO_BACKEND PROPERTY STRINGS Miniaudio None)
if(NOT MEOW2_AUDIO_BACKEND MATCHES "^(Miniaudio|None)$")
    message(FATAL_ERROR "MEOW2_AUDIO_BACKEND must be Miniaudio or None, not '${MEOW2_AUDIO_BACKEND}'")
endif()
message(STATUS "Audio: ${MEOW2_AUDIO_BACKEND}")

# ---- miniaudio (the audio backend) ----------------------------------------------------------------------------------
# One C file (miniaudio.h with MINIAUDIO_IMPLEMENTATION), built as its own library outside the engine's warnings, with
# stb_vorbis from its extras/ for OGG Vorbis (miniaudio decodes WAV, MP3 and FLAC itself). The implementation file is
# ours (src/Audio/Miniaudio/MiniaudioLibrary.c), because stb_vorbis must be included around miniaudio's
# implementation in a set order. No encoders (MA_NO_ENCODING): the engine only plays sound. No resource manager
# (MA_NO_RESOURCE_MANAGER): the engine keeps its sounds itself (src/Audio/Miniaudio/), so no job thread of the
# library's runs, and a stream is decoded on the mixing thread as it plays. The sound backends are
# loaded at run time (WASAPI, DirectSound; ALSA, PulseAudio, JACK), so nothing extra is linked or needed to build.
# Only src/Audio/Miniaudio/ includes it.
if(MEOW2_AUDIO_BACKEND STREQUAL "Miniaudio")
    enable_language(C)
    set(meow2MiniaudioDir "${PROJECT_SOURCE_DIR}/external/miniaudio")
    meow2_require_submodule(miniaudio "${meow2MiniaudioDir}")
    add_library(meow2_miniaudio STATIC "${PROJECT_SOURCE_DIR}/Meow2Engine/src/Audio/Miniaudio/MiniaudioLibrary.c")
    target_include_directories(meow2_miniaudio SYSTEM PUBLIC "${meow2MiniaudioDir}")
    target_compile_definitions(meow2_miniaudio PUBLIC MA_NO_ENCODING MA_NO_RESOURCE_MANAGER)
    set_target_properties(meow2_miniaudio PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON FOLDER "External")
    if(UNIX)
        target_link_libraries(meow2_miniaudio PUBLIC ${CMAKE_DL_LIBS} m Threads::Threads)
    endif()
endif()

# ---- Scripting languages (techstack.md §3, M10) ---------------------------------------------------------------------
# Every language compiled in runs side by side, picked per script by its file's extension (owner decision 2026-12-05:
# the editor has them all; an exported game turns off the ones it doesn't use). Lua is the first.
option(MEOW2_SCRIPTING_LUA "Lua scripts (.lua): Lua 5.4 through sol2" ON)
message(STATUS "Scripting: Lua ${MEOW2_SCRIPTING_LUA}")

# ---- Lua 5.4 and sol2 (the Lua scripting runtime) -------------------------------------------------------------------
# Lua's own repository has no CMake project, so its library sources are listed here (not lua.c, the standalone
# interpreter, nor ltests.c, its internal test hooks). They're compiled as C++: Lua then raises errors as C++
# exceptions instead of longjmp, so an error in a script unwinds our C++ frames (sol2's and ours) with their
# destructors, instead of jumping over them. sol2 is header-only and sees the same Lua (SOL_USING_CXX_LUA). Both
# are outside the engine's warnings; only src/Scripting/Lua/ includes them.
if(MEOW2_SCRIPTING_LUA)
    set(meow2LuaDir "${PROJECT_SOURCE_DIR}/external/lua")
    if(NOT EXISTS "${meow2LuaDir}/lapi.c")
        message(FATAL_ERROR "Lua is missing (${meow2LuaDir} is empty).\n"
                            "Fetch the submodules with:\n  git submodule update --init --recursive")
    endif()
    meow2_require_submodule(sol2 "${PROJECT_SOURCE_DIR}/external/sol2")
    file(GLOB meow2LuaSources CONFIGURE_DEPENDS "${meow2LuaDir}/l*.c")
    list(FILTER meow2LuaSources EXCLUDE REGEX "/(lua|luac|ltests)\.c$")
    set_source_files_properties(${meow2LuaSources} PROPERTIES LANGUAGE CXX)
    add_library(meow2_lua STATIC ${meow2LuaSources})
    target_include_directories(meow2_lua SYSTEM PUBLIC "${meow2LuaDir}" "${PROJECT_SOURCE_DIR}/external/sol2/include")
    target_compile_definitions(meow2_lua PUBLIC SOL_USING_CXX_LUA=1 SOL_ALL_SAFETIES_ON=1)
    if(UNIX)
        target_compile_definitions(meow2_lua PRIVATE LUA_USE_POSIX)
    endif()
    set_target_properties(meow2_lua PROPERTIES LINKER_LANGUAGE CXX FOLDER "External")
endif()

# ---- zstd (game package compression; techstack.md §4, §15) ----------------------------------------------------------
# Built from its sources, without its CMake project (install rules, programs and options of its own), outside the
# engine's warnings. Only the library: no dictionary builder, no legacy formats, no multithreading (the packager
# compresses files in parallel on our JobSystem instead). ZSTD_DISABLE_ASM leaves out its x86-64 assembly decoder, so
# every compiler builds the same C code. Its memory goes through the engine's tracker by its custom allocator
# functions (MemTag::Assets). Only src/Platform/FileSystem/ includes it.
set(meow2ZstdDir "${PROJECT_SOURCE_DIR}/external/zstd/lib")
meow2_require_submodule(zstd "${PROJECT_SOURCE_DIR}/external/zstd")
file(GLOB meow2ZstdSources CONFIGURE_DEPENDS
    "${meow2ZstdDir}/common/*.c" "${meow2ZstdDir}/compress/*.c" "${meow2ZstdDir}/decompress/*.c")
add_library(meow2_zstd STATIC ${meow2ZstdSources})
target_include_directories(meow2_zstd SYSTEM PUBLIC "${meow2ZstdDir}")
target_compile_definitions(meow2_zstd PUBLIC ZSTD_DISABLE_ASM=1)
set_target_properties(meow2_zstd PROPERTIES FOLDER "External")
