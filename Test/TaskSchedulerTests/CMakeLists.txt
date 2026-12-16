add_executable(TaskSchedulerTests Main.cpp)
target_link_libraries(TaskSchedulerTests PRIVATE ThreadManager_Interface)
add_dependencies(TaskSchedulerTests ThreadManager)

# Same CPU-only host for paired file-backend measurements and contract checks.
add_executable(SyncIOTests EXCLUDE_FROM_ALL SyncIO.cpp)
target_link_libraries(SyncIOTests PRIVATE IOManager CAGeneralReourceSystem_Interface)
target_include_directories(SyncIOTests PRIVATE ${CMAKE_SOURCE_DIR}/Tools/CodeGen ${CMAKE_BINARY_DIR}/codegen/Test_CoreTests)
add_dependencies(SyncIOTests ThreadManager IOManager_FS)

add_executable(ThreadManagerProfilerTests Profiler.cpp)
target_link_libraries(ThreadManagerProfilerTests PRIVATE ThreadManager_Interface ProfilerRuntime)
add_dependencies(ThreadManagerProfilerTests ThreadManager)

# CPU-only fixture with controllable pool sizes and publication fault injection.
add_library(WorkerTestHost SHARED EXCLUDE_FROM_ALL
    WorkerTestHost.cpp
    ../ThreadManagedBench/ThreadManagedBenchHost.cpp
    ../../ThreadManager/private/ThreadManager_Impl.cpp
    ../../ThreadManager/private/TaskNode.cpp)
target_include_directories(WorkerTestHost PRIVATE ../.. ../../ThreadManager/private)
target_link_libraries(WorkerTestHost PRIVATE ThreadManager_Interface Profiler)
target_compile_definitions(WorkerTestHost PRIVATE CA_WORKER_TESTS)

# Use the production scheduler with a caller-selected CPU budget. The latency
# target alone will timestamp queue publication under the lock.
function(add_scheduler_bench target source)
    add_executable(${target} EXCLUDE_FROM_ALL ${source}
        ../../ThreadManager/private/ThreadManager_Impl.cpp
        ../../ThreadManager/private/TaskNode.cpp)
    target_include_directories(${target} PRIVATE ../.. ../../ThreadManager/private)
    target_link_libraries(${target} PRIVATE ThreadManager_Interface ProfilerRuntime)
endfunction()

add_scheduler_bench(TaskThroughput Throughput.cpp)
add_scheduler_bench(TaskDispatch Dispatch.cpp)
add_scheduler_bench(TaskDispatchAlloc Dispatch.cpp)
target_compile_definitions(TaskDispatch PRIVATE CA_DISPATCH_ALLOCATIONS=0)
target_compile_definitions(TaskDispatchAlloc PRIVATE CA_DISPATCH_ALLOCATIONS=1)
add_scheduler_bench(TaskLatency Latency.cpp)
target_compile_definitions(TaskLatency PRIVATE CA_TASK_LATENCY=1)
add_scheduler_bench(TaskLifecycle Lifecycle.cpp)
target_compile_definitions(TaskLifecycle PRIVATE CA_WORKER_TESTS=1)
if(TARGET ThreadManager_Execution)
    add_scheduler_bench(TaskExecution Execution.cpp)
    target_compile_definitions(TaskExecution PRIVATE CA_WORKER_TESTS=1)
    target_link_libraries(TaskExecution PRIVATE ThreadManager_Execution)
    add_scheduler_bench(EcsExecution EcsExecution.cpp)
    target_link_libraries(EcsExecution PRIVATE ThreadManager_Execution)
endif()
if(CA_WITH_TRACY)
    target_link_libraries(TaskThroughput PRIVATE Profiler_Tracy)
    target_compile_definitions(TaskThroughput PRIVATE CA_WITH_TRACY=1)
endif()
