add_executable(TaskSchedulerTests Main.cpp)
target_link_libraries(TaskSchedulerTests PRIVATE ThreadManager_Interface TimerSystem_Impl)
add_dependencies(TaskSchedulerTests ThreadManager)

# Compile the same timer implementation with private probes only in this fixture.
add_executable(TimerAudit TimerAudit.cpp ../../TimerSystem_Impl/private/TimperSystem_Impl.cpp)
target_include_directories(TimerAudit PRIVATE . ../../TimerSystem_Impl/header)
target_compile_definitions(TimerAudit PRIVATE CA_TIMER_AUDIT CA_STATIC_BUILD=1
    STATIC_BUILT_TimerSystem_Impl=1 CA_MODULE_NAME=TimerSystem_Impl)
target_link_libraries(TimerAudit PRIVATE ThreadManager_Interface TimerSystem CACore Psapi)
add_dependencies(TimerAudit ThreadManager)

# CPU-only fixture with controllable pool sizes and publication fault injection.
add_library(WorkerTestHost SHARED EXCLUDE_FROM_ALL
    WorkerTestHost.cpp
    ../../ThreadManager/private/ThreadManager_Impl.cpp
    ../../ThreadManager/private/TaskNode.cpp)
target_include_directories(WorkerTestHost PRIVATE ../.. ../../ThreadManager/private)
target_link_libraries(WorkerTestHost PRIVATE ThreadManager_Interface)
target_compile_definitions(WorkerTestHost PRIVATE CA_WORKER_TESTS)
