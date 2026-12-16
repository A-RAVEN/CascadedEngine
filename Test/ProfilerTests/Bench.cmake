add_executable(ProfilerBench Bench.cpp)
add_executable(ProfilerBenchClipped Bench.cpp)
target_compile_definitions(ProfilerBenchClipped PRIVATE CA_PROFILE_ENABLED=0)

foreach(bench IN ITEMS ProfilerBench ProfilerBenchClipped)
    target_compile_definitions(${bench} PRIVATE CA_BENCH_CONFIGURATION="$<CONFIG>")
    target_link_libraries(${bench} PRIVATE ProfilerRuntime ThreadManager_Interface)
    add_dependencies(${bench} ThreadManager)
endforeach()
