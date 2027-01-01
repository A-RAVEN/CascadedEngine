set(PROJECT_NAME CascadedEditor)
project(${PROJECT_NAME})

add_executable(${PROJECT_NAME}
    Main.cpp
    GpuExports.cpp
)

if(MSVC)
    target_sources(${PROJECT_NAME} PRIVATE CascadedUtf8.manifest)
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE
    CACore
    CommandBus
    ProfilerRuntime
    ThreadManager_Interface
    Rendering
    ShaderCompiler
    CAGeneralReourceSystem_Interface
    WindowSystem_Interface
    glm
    IMGUI
    IOManager
    IMGUIContext
    ScriptHost
    shell32
)

if(CA_WITH_TRACY)
    target_link_libraries(${PROJECT_NAME} PRIVATE Profiler_Tracy)
    target_compile_definitions(${PROJECT_NAME} PRIVATE CA_WITH_TRACY=1)
endif()

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_BINARY_DIR}/codegen/bindings
    ${CMAKE_SOURCE_DIR}/WindowSystem/header/CAWindow
    ${CMAKE_SOURCE_DIR}/GeneralResources/header/CAResource
    ${CMAKE_SOURCE_DIR}/Interface/ScriptHost/header/ScriptHost
    ${CMAKE_SOURCE_DIR}/IMGUIContext/header/IMGUIContext
    ${CMAKE_SOURCE_DIR}/CefWebView/header
)

if(MSVC)
    target_link_options(${PROJECT_NAME} PRIVATE "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/gpu_exports.def")
    set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/gpu_exports.def")
endif()

add_dependencies(${PROJECT_NAME}
    ThreadManager
    VulkanRenderBackend
    D3D12RenderBackend
    ShaderCompilerSlang
    WindowSystem
    IOManager_FS
    CAGeneralReourceSystem
    CSharpHost
    CefWebView
    Profiler_Builtin
    EditorShaderLibraries
    PresentationShaderLibraries
)

set_property(TARGET ${PROJECT_NAME} PROPERTY CXX_STANDARD 20)
