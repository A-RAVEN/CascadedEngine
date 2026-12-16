add_executable(AsyncMeshTests Main.cpp MeshCodec.cpp MeshLoading.cpp EngineQueues.cpp NativeLoader.cpp)
target_link_libraries(AsyncMeshTests PRIVATE ThreadManager_Interface)
add_dependencies(AsyncMeshTests ThreadManager)

if(TARGET ThreadManager_Execution)
    add_executable(AsyncMeshStdexecTests EXCLUDE_FROM_ALL
                   Main.cpp MeshCodec.cpp MeshLoading.cpp EngineQueues.cpp StdexecLoader.cpp)
    target_compile_definitions(AsyncMeshStdexecTests PRIVATE CA_MESH_STDEXEC=1)
    target_link_libraries(AsyncMeshStdexecTests PRIVATE ThreadManager_Execution)
    add_dependencies(AsyncMeshStdexecTests ThreadManager)

    add_executable(ResourceExecution EXCLUDE_FROM_ALL ResourceExecution.cpp)
    target_link_libraries(ResourceExecution PRIVATE ThreadManager_Execution ResourceFixture)
    add_dependencies(ResourceExecution ThreadManager)
endif()

# Test-only decoder shared by the native and managed orchestration comparisons.
add_library(ResourceFixture SHARED EXCLUDE_FROM_ALL ResourceFixture.cpp MeshCodec.cpp)
target_link_libraries(ResourceFixture PRIVATE stb)
