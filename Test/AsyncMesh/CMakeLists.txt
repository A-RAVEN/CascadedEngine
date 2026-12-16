add_executable(AsyncMeshTests Main.cpp MeshLoading.cpp EngineQueues.cpp NativeLoader.cpp)
target_link_libraries(AsyncMeshTests PRIVATE ThreadManager_Interface)
add_dependencies(AsyncMeshTests ThreadManager)

if(TARGET ThreadManager_Execution)
    add_executable(AsyncMeshStdexecTests EXCLUDE_FROM_ALL
                   Main.cpp MeshLoading.cpp EngineQueues.cpp StdexecLoader.cpp)
    target_compile_definitions(AsyncMeshStdexecTests PRIVATE CA_MESH_STDEXEC=1)
    target_link_libraries(AsyncMeshStdexecTests PRIVATE ThreadManager_Execution)
    add_dependencies(AsyncMeshStdexecTests ThreadManager)
endif()
