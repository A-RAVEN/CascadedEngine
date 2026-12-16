add_library(ProfilerRuntime STATIC Runtime.cpp)
target_link_libraries(ProfilerRuntime PUBLIC Profiler CACore)
CA_SETUP_MODULE(ProfilerRuntime)
