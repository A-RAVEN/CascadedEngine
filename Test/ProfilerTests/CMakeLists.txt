add_executable(ProfilerTests Main.cpp Clipped.cpp)
target_link_libraries(ProfilerTests PRIVATE ProfilerRuntime)
set_source_files_properties(Clipped.cpp PROPERTIES COMPILE_DEFINITIONS CA_PROFILE_ENABLED=0)

foreach(plugin IN ITEMS A B)
    set(target ProfilerTestPlugin${plugin})
    add_library(${target} SHARED Plugin.cpp)
    target_link_libraries(${target} PRIVATE Profiler)
    target_compile_definitions(${target} PRIVATE CA_PROFILER_PLUGIN_ENTRY=ProfilePlugin${plugin})
    add_dependencies(ProfilerTests ${target})
endforeach()

include(Bench.cmake)

add_executable(ProfilerRestart Restart.cpp)
target_link_libraries(ProfilerRestart PRIVATE ProfilerRuntime)

add_executable(ProfilerGraphProbe GraphProbe.cpp)
target_include_directories(ProfilerGraphProbe PRIVATE ../../Interface/RenderInterface/header)
target_link_libraries(ProfilerGraphProbe PRIVATE ProfilerRuntime)

add_executable(ProfilerTrace Trace.cpp)
target_link_libraries(ProfilerTrace PRIVATE ProfilerRuntime Psapi)
if(CA_WITH_TRACY)
    target_link_libraries(ProfilerTrace PRIVATE Profiler_Tracy)
    target_compile_definitions(ProfilerTrace PRIVATE CA_WITH_TRACY=1)
endif()
