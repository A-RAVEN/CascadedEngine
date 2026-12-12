cmake_minimum_required(VERSION 3.22)
project(CascadedJolt LANGUAGES CXX)
include(FetchContent)
set(CROSS_PLATFORM_DETERMINISTIC ON CACHE BOOL "")
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "")
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "")
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "")
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "")
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "")
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "")
FetchContent_Declare(JoltPhysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG v5.2.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR Build)
FetchContent_MakeAvailable(JoltPhysics)

add_library(CascadedJoltNative SHARED Native.cpp)
target_compile_features(CascadedJoltNative PRIVATE cxx_std_20)
target_include_directories(CascadedJoltNative PRIVATE ../../ThreadManager/header)
target_link_libraries(CascadedJoltNative PRIVATE Jolt)

if(CA_JOLT_TESTS)
    add_executable(JoltWorkerTests ../../Test/Jolt/WorkerTests.cpp)
    target_compile_features(JoltWorkerTests PRIVATE cxx_std_20)
    target_include_directories(JoltWorkerTests PRIVATE . ../../ThreadManager/header)
    target_compile_definitions(JoltWorkerTests PRIVATE CA_JOLT_TESTS NOMINMAX)
    target_link_libraries(JoltWorkerTests PRIVATE Jolt)
endif()
