set(PROJECT_NAME ThreadManager)
set(PROJECT_INTERFACE_NAME ${PROJECT_NAME}_Interface)
project(${PROJECT_NAME})

file(GLOB_RECURSE Header_List "*.h")
file(GLOB_RECURSE Source_List "*.cpp")
add_library(${PROJECT_NAME} MODULE ${Header_List} ${Source_List})
target_link_libraries(${PROJECT_NAME} PRIVATE CACore)
target_link_libraries(${PROJECT_NAME} PRIVATE Profiler)
target_include_directories(${PROJECT_NAME} PRIVATE header)
target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_SOURCE_DIR}")
target_precompile_headers(${PROJECT_NAME}
  PRIVATE
   "${CMAKE_CURRENT_SOURCE_DIR}/private/pch.h"
)

add_library(${PROJECT_INTERFACE_NAME} INTERFACE)
target_include_directories(${PROJECT_INTERFACE_NAME} INTERFACE header)
target_link_libraries(${PROJECT_INTERFACE_NAME} INTERFACE CACore)

if (CMAKE_VERSION VERSION_GREATER 3.12)
  set_property(TARGET ${PROJECT_NAME} PROPERTY CXX_STANDARD 20)
  set_property(TARGET ${PROJECT_INTERFACE_NAME} PROPERTY CXX_STANDARD 20)
endif()
CA_SETUP_MODULE(${PROJECT_NAME})

# This target alone exports the external headers. No default fetch or pool.
set(stdexec_source "$ENV{CASCADED_STDEXEC_SOURCE}")
if(NOT stdexec_source)
    set(stdexec_source "$ENV{CASCADED_MESH_STDEXEC_SOURCE}")
endif()
if(stdexec_source)
    file(TO_CMAKE_PATH "${stdexec_source}" stdexec_source)
    find_package(Git REQUIRED)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${stdexec_source}" rev-parse HEAD
                    OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT revision STREQUAL "fc5937a544db908edbde37c9aa67b8d308e6a788" OR
       NOT EXISTS "${stdexec_source}/include/stdexec/execution.hpp")
        message(FATAL_ERROR "ThreadManager_Execution needs NVIDIA/stdexec v0.11.0 (fc5937a5)")
    endif()
    add_library(ThreadManager_Execution INTERFACE)
    target_link_libraries(ThreadManager_Execution INTERFACE ThreadManager_Interface)
    target_include_directories(ThreadManager_Execution INTERFACE execution)
    target_include_directories(ThreadManager_Execution SYSTEM INTERFACE "${stdexec_source}/include")
    target_compile_options(ThreadManager_Execution INTERFACE
        "$<$<CXX_COMPILER_ID:MSVC>:/Zc:__cplusplus;/Zc:preprocessor;/Zc:externConstexpr;/bigobj>")
endif()
