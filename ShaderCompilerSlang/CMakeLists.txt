set(PROJECT_NAME ShaderCompilerSlang)

file(GLOB_RECURSE Source_List "*.cpp")
file(GLOB_RECURSE Header_List "*.h")

# Standalone component shared by the compiler and the Vulkan import boundary.
list(FILTER Source_List EXCLUDE REGEX "/Spirv/")
find_path(CA_SPIRV_HEADERS spirv-tools/libspirv.hpp HINTS "$ENV{VULKAN_SDK}/Include" REQUIRED)
find_library(CA_SPIRV_TOOLS SPIRV-Tools HINTS "$ENV{VULKAN_SDK}/Lib" REQUIRED)
find_library(CA_SPIRV_TOOLS_DEBUG SPIRV-Toolsd HINTS "$ENV{VULKAN_SDK}/Lib" REQUIRED)
add_library(ShaderSpirv STATIC Spirv/ShaderSpirv.cpp Spirv/ProgramValidation.cpp)
target_include_directories(ShaderSpirv PUBLIC Spirv PRIVATE "${CA_SPIRV_HEADERS}")
target_link_libraries(ShaderSpirv PRIVATE Rendering optimized "${CA_SPIRV_TOOLS}" debug "${CA_SPIRV_TOOLS_DEBUG}")

add_library(${PROJECT_NAME} MODULE ${Header_List} ${Source_List})
target_link_libraries(${PROJECT_NAME} PRIVATE ShaderSpirv)

set(SLANG_SDK_VERSION 2026.24.2)
CPMAddPackage(
  NAME slang
  URL https://github.com/shader-slang/slang/releases/download/v${SLANG_SDK_VERSION}/slang-${SLANG_SDK_VERSION}-windows-x86_64.zip
  URL_HASH SHA256=fb138ece3d9d67ecd34006a19cd08e60e089e3bbe2fab6949f6ae7f09bada757
  VERSION ${SLANG_SDK_VERSION}
  DOWNLOAD_ONLY True
)
find_package(slang ${SLANG_SDK_VERSION} EXACT CONFIG REQUIRED PATHS "${slang_SOURCE_DIR}/cmake" NO_DEFAULT_PATH)

target_link_libraries(${PROJECT_NAME} PRIVATE ShaderCompiler)
target_link_libraries(${PROJECT_NAME} PRIVATE CACore)
target_link_libraries(${PROJECT_NAME} PRIVATE Rendering)
target_link_libraries(${PROJECT_NAME} PRIVATE slang::slang)
CA_SETUP_MODULE(${PROJECT_NAME})

add_custom_command(TARGET ShaderCompilerSlang POST_BUILD
  COMMENT "-E copy -t $<TARGET_FILE_DIR:ShaderCompilerSlang> $<TARGET_RUNTIME_DLLS:ShaderCompilerSlang>"
  COMMAND ${CMAKE_COMMAND} -E copy -t $<TARGET_FILE_DIR:ShaderCompilerSlang> $<TARGET_RUNTIME_DLLS:ShaderCompilerSlang>
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:slang::slang-glslang>" "$<TARGET_FILE_DIR:ShaderCompilerSlang>"
  COMMAND_EXPAND_LISTS
)
