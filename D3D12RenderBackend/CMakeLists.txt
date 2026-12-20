set(PROJECT_NAME D3D12RenderBackend)
project(${PROJECT_NAME})

#DMA Only Master Works For Now
CPMAddPackage(
  NAME D3D12MemoryAllocator
  GIT_TAG master
  GITHUB_REPOSITORY GPUOpen-LibrariesAndSDKs/D3D12MemoryAllocator
)

CPMAddPackage(
  NAME DirectXTex
  GIT_TAG mar2025
  GITHUB_REPOSITORY microsoft/DirectXTex
)

CPMAddPackage(
  NAME DirectX-Headers
  VERSION 1.615.0
  GITHUB_REPOSITORY microsoft/DirectX-Headers
  EXCLUDE_FROM_ALL TRUE
)

file(GLOB_RECURSE Source_List CONFIGURE_DEPENDS "*.cpp")
file(GLOB_RECURSE Header_List CONFIGURE_DEPENDS "*.h")

add_library(${PROJECT_NAME} MODULE ${Header_List} ${Source_List})
target_link_libraries(${PROJECT_NAME} PRIVATE d3d12.lib dxgi dxguid d3dcompiler)
target_include_directories(${PROJECT_NAME} PRIVATE "private")
# CodeGen 生成物（build.py 的 codegen 段在所有编译之前生成）：出仓之后在构建目录里，本模块自己的类型
# 要能被本模块消费。
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_BINARY_DIR}/codegen/D3D12RenderBackend)
target_link_libraries(${PROJECT_NAME} PRIVATE CACore)
target_link_libraries(${PROJECT_NAME} PRIVATE ThreadManager_Interface)
target_link_libraries(${PROJECT_NAME} PRIVATE Rendering ShaderBuild)
#target_link_libraries(${PROJECT_NAME} PRIVATE VulkanMemoryAllocator)
#target_link_libraries(${PROJECT_NAME} PRIVATE glfw)
target_link_libraries(${PROJECT_NAME} PRIVATE DirectX-Headers)
target_link_libraries(${PROJECT_NAME} PRIVATE D3D12MemoryAllocator)
target_link_libraries(${PROJECT_NAME} PRIVATE CAGeneralReourceSystem_Interface)
target_link_libraries(${PROJECT_NAME} PRIVATE DirectXTex)
target_link_libraries(${PROJECT_NAME} PUBLIC IOManager)

# Suppress specific warnings that occur in Windows headers for this module
if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE 
        /wd4068  # Disable unknown pragma warning
        /wd26812 # Disable "Prefer enum class" warning
        /wd26451 # Disable arithmetic overflow warning
        /wd26495 # Disable uninitialized member variable warning
    )
endif()

CA_SETUP_MODULE(${PROJECT_NAME})
