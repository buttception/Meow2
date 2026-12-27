# Meow2Player — Standalone game runtime bundled by the editor on export (techstack.md §15).
add_executable(Meow2Player src/main.cpp)
target_link_libraries(Meow2Player PRIVATE Meow2::Engine)
meow2_set_warnings(Meow2Player)
set_target_properties(Meow2Player PROPERTIES FOLDER "Apps")
meow2_track_global_new(Meow2Player) # every new/delete through the memory tracker (Debug/RWDI)
if(MEOW2_RHI_D3D12)
    meow2_use_agility(Meow2Player) # the D3D12 runtime in D3D12/ next to the exe
endif()
meow2_use_fsr(Meow2Player) # AMD FSR in FSR/ next to the exe; does nothing without MEOW2_FSR
meow2_gui_subsystem_in_release(Meow2Player) # no console window in Release
meow2_install_app(Meow2Player)               # into the release zip (cmake/Meow2Packaging.cmake)
meow2_app_icon(Meow2Player Meow2)             # the plain cat: exported games ship it
meow2_app_fonts(Meow2Player)                  # fonts/ next to the exe: the game UI's default font
if(TARGET meow2_scripting_dotnet)
    add_dependencies(Meow2Player meow2_scripting_dotnet) # runs C# games through the managed host
endif()
meow2_source_groups(Meow2Player)
# Started from the Visual Studio solution, log into the repository's (git-ignored) logs/ folder and keep the
# settings in its (git-ignored) config/ folder.
set_target_properties(Meow2Player PROPERTIES VS_DEBUGGER_COMMAND_ARGUMENTS
    "--log-dir \"${PROJECT_SOURCE_DIR}/logs\" --config \"${PROJECT_SOURCE_DIR}/config/Meow2Player.toml\"")

# Smoke runs open the window with SDL's offscreen driver (no desktop needed, e.g. Linux CI), run 3 frames and exit.
# They use their own config file in the build tree, so they never touch the settings next to the exe.
set(meow2SmokeArgs
    --config "${CMAKE_CURRENT_BINARY_DIR}/smoke/$<CONFIG>/Meow2Player.toml"
    --set platform.videoDriver=offscreen --set app.quitAfterFrames=3)
meow2_add_smoke_test(Smoke.Player.Runs Meow2Player "Meow2Player.*${PROJECT_VERSION}" ARGS ${meow2SmokeArgs})
meow2_add_smoke_test(Smoke.Player.OpensWindow Meow2Player "Ran 3 frames" ARGS ${meow2SmokeArgs})
# Debug/RWDI: every allocation is tracked, and the app must end with nothing leaked. Release and sanitizer builds
# have no tracking (in sanitizer builds LeakSanitizer checks leaks instead), so there it only checks that the app runs.
meow2_add_smoke_test(Smoke.Player.NoLeaks Meow2Player "$<IF:$<OR:$<CONFIG:Release,MinSizeRel>,$<BOOL:${MEOW2_SANITIZER}>>,Meow2Player,No memory leaks>"
    ARGS ${meow2SmokeArgs})

# Packed games (#294): the fixture projects in tests/fixtures/ (made with the editor over MCP) are packed by
# Meow2Packer as test fixtures, then played by the Player with the offscreen driver. Each game's script checks that its
# body falls and writes into a UI label; a failed check stops the script, which the Player reports at exit. A C# game
# must run its scripts as compiled at pack time, without loading the compiler.
set(meow2PlayerFixtures "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
set(meow2PlayerPackages "${CMAKE_CURRENT_BINARY_DIR}/packages/$<CONFIG>")
set(meow2PlayerGames LuaGame)
if(MEOW2_SCRIPTING_DOTNET)
    list(APPEND meow2PlayerGames CSharpGame)
endif()
# Fails a test when the packer reports a leak. Not for C# off Windows: there the app's operator new also serves the .NET
# runtime's own libraries, whose memory lives until the process ends and would be reported.
function(meow2_packer_must_not_leak test game)
    if(WIN32 OR NOT game STREQUAL "CSharpGame")
        set_tests_properties(${test} PROPERTIES FAIL_REGULAR_EXPRESSION "Memory leaks")
    endif()
endfunction()
foreach(game IN LISTS meow2PlayerGames)
    add_test(NAME Player.Pack.${game}
        COMMAND Meow2Packer "${meow2PlayerFixtures}/${game}" --output "${meow2PlayerPackages}/${game}.m2pak")
    set_tests_properties(Player.Pack.${game} PROPERTIES LABELS "smoke" FIXTURES_SETUP Player${game})
    meow2_packer_must_not_leak(Player.Pack.${game} ${game})
endforeach()
# The fixture games save, start their scene again through a loading screen, and check what they kept. Each run saves in
# a folder of its own in the build folder: never in the user's saved games.
set(meow2PlayerSaves "${CMAKE_CURRENT_BINARY_DIR}/smoke/$<CONFIG>/Saves")
set(meow2GameEnd "Scene: game/Scenes/Main.m2scene after 2 changes.*Scripts: 1 running, 0 stopped")
set(meow2GameArgs
    --config "${CMAKE_CURRENT_BINARY_DIR}/smoke/$<CONFIG>/Meow2Player.toml"
    --set platform.videoDriver=offscreen --set app.quitAfterFrames=60)
meow2_add_smoke_test(Smoke.Player.RunsLuaPackage Meow2Player
    "Game: LuaGame.*${meow2GameEnd}.*C# compiler loaded: no"
    ARGS --package "${meow2PlayerPackages}/LuaGame.m2pak" ${meow2GameArgs} --set "player.saveFolder=${meow2PlayerSaves}/Lua")
set_tests_properties(Smoke.Player.RunsLuaPackage PROPERTIES FIXTURES_REQUIRED PlayerLuaGame)
if(MEOW2_SCRIPTING_DOTNET)
    meow2_add_smoke_test(Smoke.Player.RunsCSharpPackage Meow2Player
        "Game: CSharpGame.*${meow2GameEnd}.*C# compiler loaded: no"
        ARGS --package "${meow2PlayerPackages}/CSharpGame.m2pak" ${meow2GameArgs} --set "player.saveFolder=${meow2PlayerSaves}/CSharp")
    set_tests_properties(Smoke.Player.RunsCSharpPackage PROPERTIES FIXTURES_REQUIRED PlayerCSharpGame)
endif()
# A file that isn't a package: refused with the reason, and the empty window still opens and closes cleanly.
meow2_add_smoke_test(Smoke.Player.RefusesBrokenPackage Meow2Player "No game to run: .*Ran 3 frames"
    ARGS --package "${meow2PlayerFixtures}/Broken.m2pak" ${meow2SmokeArgs})

# Exported games (#296): the same projects exported by Meow2Packer --export as the editor does, then started from their
# own folder: the game's own executable finds its package, font and (C#) the .NET runtime beside it. The C# game must
# run on that runtime, not on the one installed here.
set(meow2PlayerExports "${CMAKE_CURRENT_BINARY_DIR}/exports/$<CONFIG>")
# An installer needs the ID that ties a game's versions together; the packer says how to add one, and writes nothing.
add_test(NAME Player.Export.InstallerNeedsGameId
    COMMAND Meow2Packer "${meow2PlayerFixtures}/LuaGame" --export "${meow2PlayerExports}/NoId" --installer)
set_tests_properties(Player.Export.InstallerNeedsGameId PROPERTIES LABELS "smoke"
    PASS_REGULAR_EXPRESSION "add this line to LuaGame.m2project: gameId = ")
foreach(game IN LISTS meow2PlayerGames)
    add_test(NAME Player.Export.${game}
        COMMAND Meow2Packer "${meow2PlayerFixtures}/${game}" --export "${meow2PlayerExports}/${game}"
                --name "My ${game}" --level 3)
    set_tests_properties(Player.Export.${game} PROPERTIES LABELS "smoke" FIXTURES_SETUP PlayerExport${game})
    meow2_packer_must_not_leak(Player.Export.${game} ${game})
    if(game STREQUAL "CSharpGame")
        set(meow2ExpectScripts "${meow2GameEnd}.*C# compiler loaded: no.*C# runtime: .*/CSharpGame/dotnet")
    else()
        set(meow2ExpectScripts "${meow2GameEnd}")
    endif()
    list(JOIN meow2GameArgs "|" meow2JoinedArgs)
    string(APPEND meow2JoinedArgs "|--set|player.saveFolder=${meow2PlayerSaves}/Exported${game}")
    add_test(NAME Smoke.Player.RunsExported${game}
        COMMAND ${CMAKE_COMMAND}
            "-DMEOW2_EXE=${meow2PlayerExports}/${game}/My ${game}$<TARGET_FILE_SUFFIX:Meow2Player>"
            "-DMEOW2_EXPECT=Game: My ${game} .*${meow2ExpectScripts}"
            "-DMEOW2_ARGS=${meow2JoinedArgs}"
            -P "${PROJECT_SOURCE_DIR}/cmake/RunAndMatch.cmake")
    set_tests_properties(Smoke.Player.RunsExported${game} PROPERTIES
        LABELS "smoke" FIXTURES_REQUIRED PlayerExport${game})
endforeach()
