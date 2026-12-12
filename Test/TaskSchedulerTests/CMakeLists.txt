add_executable(TaskSchedulerTests Main.cpp)
target_link_libraries(TaskSchedulerTests PRIVATE ThreadManager_Interface TimerSystem_Impl)
add_dependencies(TaskSchedulerTests ThreadManager)

# CPU-only fixture with controllable pool sizes and publication fault injection.
add_library(WorkerTestHost SHARED EXCLUDE_FROM_ALL
    WorkerTestHost.cpp
    ../../ThreadManager/private/ThreadManager_Impl.cpp
    ../../ThreadManager/private/TaskNode.cpp)
target_include_directories(WorkerTestHost PRIVATE ../.. ../../ThreadManager/private)
target_link_libraries(WorkerTestHost PRIVATE ThreadManager_Interface)
target_compile_definitions(WorkerTestHost PRIVATE CA_WORKER_TESTS)
