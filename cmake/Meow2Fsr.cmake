# AMD FSR (techstack.md §4, §11): the upscaler that rebuilds a full-size picture from a smaller one. AMD ships it as
# signed DLLs, which the RHI loads while the app runs (src/Graphics/Rhi/Ffx/), so an app without them still starts and
# uses the engine's own temporal anti-aliasing.
#
# The SDK has no package to download and its repository is over 500 MB, so configure fetches only the files used, from
# the commit of the release tag, each checked by its SHA-256:
#
#   build/_fsr/<version>/bin/        the loader and the upscaler, for each backend that's built
#   build/_fsr/<version>/include/    the API's headers (MIT), in the SDK's own layout: they include each other by it
#   build/_fsr/<version>/LICENSE.md  AMD's licence, which has to travel with the DLLs
#
# MEOW2_FSR=OFF builds without it; MEOW2_FSR_DIR=<folder with that layout> uses files already there.
# meow2_use_fsr(<target>) copies the DLLs into FSR/ next to an executable. The release zip gets them and the licence.
include(CMakeDependentOption)
cmake_dependent_option(MEOW2_FSR "AMD FSR upscaling (Windows only: AMD ships Windows DLLs)" ON
                       "WIN32;MEOW2_RHI_VULKAN OR MEOW2_RHI_D3D12" OFF)

if(NOT MEOW2_FSR)
    function(meow2_use_fsr target)
    endfunction()
    return()
endif()
include(Meow2Download)

set(MEOW2_FSR_DIR "" CACHE PATH "A folder with the FSR files (bin/, include/, LICENSE.md) to use instead of downloading")
set(meow2FsrVersion "2.4.0")
set(meow2FsrCommit "7539ae8b6568ad29ed78a753404351daf3b5cca7") # tag v2.4.0
set(meow2FsrUrl
    "https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/${meow2FsrCommit}/Kits/FidelityFX")

# <path in the SDK>|<path here>|<SHA-256>
set(meow2FsrFiles
    "docs/license.md|LICENSE.md|32357259b965d6a8001e9e508ba60eda6034027c5923a7d226ffbaff813c2bfb"
    "api/include/ffx_api.h|include/api/include/ffx_api.h|4d9dcf243ef5efbf03340a02f16b51a22053243a22e8a9a0b3ce91c26982b4bf"
    "api/include/ffx_api_types.h|include/api/include/ffx_api_types.h|53f07c113a9ba493f297656e4481b6539aed0afc9f3cc8da682aa477d270c46c"
    "upscalers/include/ffx_upscale.h|include/upscalers/include/ffx_upscale.h|13091e7fe5fd9c82b1fb7c044b9f08f664d9653f599d2ea500738709236fca4d")
set(meow2FsrDlls "")
if(MEOW2_RHI_D3D12)
    list(APPEND meow2FsrFiles
        "api/include/dx12/ffx_api_dx12.h|include/api/include/dx12/ffx_api_dx12.h|c9afbc3c4c673723e9e5369a666f0ff54560543b5a93537f8ff453bf1c3bf530"
        "signedbin/amd_fidelityfx_loader_dx12.dll|bin/amd_fidelityfx_loader_dx12.dll|e2191d3c0828be45eb8affd4e3ec0378f2293adc345b772a7170edcf3b021ecb"
        "signedbin/amd_fidelityfx_upscaler_dx12.dll|bin/amd_fidelityfx_upscaler_dx12.dll|aad4fccccb29084a655f9a4f9f613bd22c8c03fb4a0f8840148cc6543b4ccace")
    list(APPEND meow2FsrDlls amd_fidelityfx_loader_dx12.dll amd_fidelityfx_upscaler_dx12.dll)
endif()
if(MEOW2_RHI_VULKAN)
    list(APPEND meow2FsrFiles
        "api/include/vk/ffx_api_vk.h|include/api/include/vk/ffx_api_vk.h|09ac1855bc4c2f711243d6982909385072ca3f8d30db44d1a82ee5bd637832ad"
        "signedbin/amd_fidelityfx_loader_vk.dll|bin/amd_fidelityfx_loader_vk.dll|38a56a01fb3565c0757d9f5c1e4e69de4b65e5f2e5769b323b200dc1f142bab9"
        "signedbin/amd_fidelityfx_upscaler_vk.dll|bin/amd_fidelityfx_upscaler_vk.dll|4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7")
    list(APPEND meow2FsrDlls amd_fidelityfx_loader_vk.dll amd_fidelityfx_upscaler_vk.dll)
endif()

if(MEOW2_FSR_DIR)
    set(meow2FsrDir "${MEOW2_FSR_DIR}")
else()
    set(meow2FsrDir "${PROJECT_SOURCE_DIR}/build/_fsr/${meow2FsrVersion}")
    foreach(entry IN LISTS meow2FsrFiles)
        string(REPLACE "|" ";" entry "${entry}")
        list(GET entry 0 from)
        list(GET entry 1 to)
        list(GET entry 2 hash)
        # A stamp per file, written after its hash was checked: turning a backend on later fetches only what's missing,
        # and an interrupted download is redone.
        set(stamp "${meow2FsrDir}/.complete/${hash}")
        if(NOT EXISTS "${stamp}" OR NOT EXISTS "${meow2FsrDir}/${to}")
            meow2_download(NAME "FSR ${meow2FsrVersion}" URL "${meow2FsrUrl}/${from}" FILE "${meow2FsrDir}/${to}"
                           SHA256 ${hash}
                           HINT "Without internet, pass -DMEOW2_FSR_DIR=<folder with the files> or -DMEOW2_FSR=OFF.")
            file(WRITE "${stamp}" "${to}\n")
        endif()
    endforeach()
endif()
list(TRANSFORM meow2FsrDlls PREPEND "${meow2FsrDir}/bin/" OUTPUT_VARIABLE meow2FsrDllPaths)
foreach(file IN LISTS meow2FsrDllPaths ITEMS "${meow2FsrDir}/LICENSE.md")
    if(NOT EXISTS "${file}")
        message(FATAL_ERROR "FSR: ${file} is missing")
    endif()
endforeach()
message(STATUS "FSR: SDK ${meow2FsrVersion} in ${meow2FsrDir}")

# The headers, as a system target: they're outside the engine's warnings.
add_library(meow2_fsr_api INTERFACE)
target_include_directories(meow2_fsr_api SYSTEM INTERFACE "${meow2FsrDir}/include")

# meow2_use_fsr(<target>)
#   Copies the DLLs and AMD's licence into FSR/ next to an executable after each build. The loader looks for the
#   upscaler beside itself.
function(meow2_use_fsr target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${target}>/FSR"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${meow2FsrDllPaths} "${meow2FsrDir}/LICENSE.md"
                "$<TARGET_FILE_DIR:${target}>/FSR"
        VERBATIM)
endfunction()

install(FILES ${meow2FsrDllPaths} "${meow2FsrDir}/LICENSE.md" DESTINATION FSR)
