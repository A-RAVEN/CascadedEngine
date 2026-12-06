add_executable(AsyncMeshTests Main.cpp MeshLoading.cpp EngineQueues.cpp NativeLoader.cpp)
target_link_libraries(AsyncMeshTests PRIVATE ThreadManager_Interface TimerSystem_Impl)
add_dependencies(AsyncMeshTests ThreadManager)

# The comparison uses only the pinned header tree. Default builds never fetch stdexec.
if(DEFINED ENV{CASCADED_MESH_STDEXEC_SOURCE} AND NOT "$ENV{CASCADED_MESH_STDEXEC_SOURCE}" STREQUAL "")
    file(TO_CMAKE_PATH "$ENV{CASCADED_MESH_STDEXEC_SOURCE}" stdexec_source)
    find_package(Git REQUIRED)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${stdexec_source}" rev-parse HEAD
                    OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT revision STREQUAL "fc5937a544db908edbde37c9aa67b8d308e6a788")
        message(FATAL_ERROR "AsyncMeshStdexecTests needs NVIDIA/stdexec v0.11.0 (fc5937a5)")
    endif()
    add_executable(AsyncMeshStdexecTests EXCLUDE_FROM_ALL
                   Main.cpp MeshLoading.cpp EngineQueues.cpp StdexecLoader.cpp)
    target_include_directories(AsyncMeshStdexecTests SYSTEM PRIVATE "${stdexec_source}/include")
    target_compile_options(AsyncMeshStdexecTests PRIVATE
        "$<$<CXX_COMPILER_ID:MSVC>:/Zc:__cplusplus;/Zc:preprocessor;/Zc:externConstexpr;/bigobj>")
    target_link_libraries(AsyncMeshStdexecTests PRIVATE ThreadManager_Interface TimerSystem_Impl)
    add_dependencies(AsyncMeshStdexecTests ThreadManager)
endif()
