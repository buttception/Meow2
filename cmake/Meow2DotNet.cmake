# C# scripts on .NET (techstack.md §3, M10 PR 3).
#
# The engine hosts the .NET runtime itself through hostfxr (src/Scripting/DotNet/), so it builds without any .NET
# headers or libraries. What needs the .NET SDK is the managed host, Meow2.Scripting.dll (generated API bindings, the
# Roslyn compiler that compiles scripts), built here with `dotnet build` into `dotnet/` next to the executables, where
# DotNetLibrary::defaultFolder() looks, and installed into the release zip the same way.
#
#   MEOW2_SCRIPTING_DOTNET   ON by default; OFF in sanitizer builds (the CLR isn't built for ASan or TSan). Without a
#                            .NET 10 SDK it's turned off with a warning (an error in CI).
#
# The target `meow2_scripting_dotnet` builds the host; apps and tests that run C# depend on it.

if(MEOW2_SANITIZER STREQUAL "")
    set(meow2DotNetDefault ON)
else()
    set(meow2DotNetDefault OFF)
endif()
option(MEOW2_SCRIPTING_DOTNET "C# scripts (.cs): .NET 10, hosted through hostfxr" ${meow2DotNetDefault})

set(MEOW2_DOTNET_REQUIRED_SDK 10)

if(MEOW2_SCRIPTING_DOTNET)
    find_program(MEOW2_DOTNET_EXECUTABLE dotnet
        HINTS "$ENV{DOTNET_ROOT}" "$ENV{ProgramFiles}/dotnet" "$ENV{HOME}/.dotnet"
        DOC "The dotnet driver that builds the C# scripting host")
    set(meow2DotNetProblem "")
    if(NOT MEOW2_DOTNET_EXECUTABLE)
        set(meow2DotNetProblem "the dotnet command isn't installed")
    else()
        execute_process(COMMAND "${MEOW2_DOTNET_EXECUTABLE}" --list-sdks
            OUTPUT_VARIABLE meow2DotNetSdks
            RESULT_VARIABLE meow2DotNetResult
            ERROR_QUIET)
        if(NOT meow2DotNetResult EQUAL 0 OR NOT meow2DotNetSdks MATCHES "(^|\n)${MEOW2_DOTNET_REQUIRED_SDK}\\.")
            set(meow2DotNetProblem "no .NET ${MEOW2_DOTNET_REQUIRED_SDK} SDK (dotnet --list-sdks: ${meow2DotNetSdks})")
        endif()
    endif()
    if(NOT meow2DotNetProblem STREQUAL "")
        set(meow2DotNetHelp "Install the .NET ${MEOW2_DOTNET_REQUIRED_SDK} SDK (https://dotnet.microsoft.com/download), "
                            "or configure with -DMEOW2_SCRIPTING_DOTNET=OFF.")
        if(DEFINED ENV{CI})
            message(FATAL_ERROR "C# scripting: ${meow2DotNetProblem}. ${meow2DotNetHelp}")
        endif()
        message(WARNING "C# scripting is off: ${meow2DotNetProblem}. ${meow2DotNetHelp}")
        set(MEOW2_SCRIPTING_DOTNET OFF) # shadows the cache entry for this run; a later configure checks again
    endif()
endif()
message(STATUS "Scripting: C# ${MEOW2_SCRIPTING_DOTNET}")

if(NOT MEOW2_SCRIPTING_DOTNET)
    return()
endif()

# Next to the executables (multi-config generators put those in bin/<Config>/, as the cooked shaders).
get_property(meow2DotNetMultiConfig GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(meow2DotNetMultiConfig)
    set(MEOW2_DOTNET_DIR "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/dotnet")
    set(meow2DotNetStamp "${CMAKE_BINARY_DIR}/dotnet/$<CONFIG>.stamp")
else()
    set(MEOW2_DOTNET_DIR "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/dotnet")
    set(meow2DotNetStamp "${CMAKE_BINARY_DIR}/dotnet/host.stamp")
endif()

set(meow2DotNetProjectDir "${PROJECT_SOURCE_DIR}/Meow2Engine/src/Scripting/DotNet/Managed")
file(GLOB meow2DotNetSources CONFIGURE_DEPENDS "${meow2DotNetProjectDir}/*.cs" "${meow2DotNetProjectDir}/*.csproj")

# The host is always built in Release: scripts carry their own debug information, and the host's code isn't debugged
# with the engine. obj/ and bin/ go into the build folder (--artifacts-path), never into the source tree. No build
# server is left running (nodeReuse, UseSharedCompilation), so a build doesn't leave processes behind on CI runners.
# The stamp is touched after: MSBuild doesn't rewrite outputs that didn't change, so they can't be the OUTPUT.
add_custom_command(
    OUTPUT "${meow2DotNetStamp}"
    COMMAND "${CMAKE_COMMAND}" -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 DOTNET_SKIP_FIRST_TIME_EXPERIENCE=1
            "${MEOW2_DOTNET_EXECUTABLE}" build "${meow2DotNetProjectDir}/Meow2.Scripting.csproj"
            --configuration Release
            --output "${MEOW2_DOTNET_DIR}"
            --artifacts-path "${CMAKE_BINARY_DIR}/dotnet/artifacts"
            --nologo --verbosity quiet
            -nodeReuse:false -p:UseSharedCompilation=false
    COMMAND "${CMAKE_COMMAND}" -E touch "${meow2DotNetStamp}"
    DEPENDS ${meow2DotNetSources}
    COMMENT "Building the C# scripting host (Meow2.Scripting.dll)"
    VERBATIM)
add_custom_target(meow2_scripting_dotnet ALL DEPENDS "${meow2DotNetStamp}" SOURCES ${meow2DotNetSources})
set_target_properties(meow2_scripting_dotnet PROPERTIES FOLDER "Engine")
source_group(TREE "${meow2DotNetProjectDir}" PREFIX "Scripting\\DotNet\\Managed" FILES ${meow2DotNetSources})

# Into the release zip, next to the executables.
install(DIRECTORY "${MEOW2_DOTNET_DIR}" DESTINATION ${MEOW2_INSTALL_DIR})
