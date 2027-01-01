# Meow2Packer — packs a project folder into a game package from the command line (techstack.md §15): what the
# editor's project.pack does, for builds and tests without the editor. Not shipped.
add_executable(Meow2Packer src/main.cpp)
target_link_libraries(Meow2Packer PRIVATE Meow2::Engine)
meow2_set_warnings(Meow2Packer)
set_target_properties(Meow2Packer PROPERTIES FOLDER "Tools")
meow2_track_global_new(Meow2Packer)
if(TARGET meow2_scripting_dotnet)
    add_dependencies(Meow2Packer meow2_scripting_dotnet) # compiles C# scripts with the managed host
endif()
add_dependencies(Meow2Packer Meow2Player) # --export ships the player next to it
if(MEOW2_SHADER_TOOLS)
    meow2_copy_dxc_runtime(Meow2Packer) # compiles a project's compute shaders
endif()
meow2_source_groups(Meow2Packer)
