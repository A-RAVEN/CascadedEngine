set(PROJECT_NAME GPUBackendTester)
project (${PROJECT_NAME})

set(Source_List
	Main.cpp
	STB_Impl.cpp
	private/MiniDump.cpp
	# cef-realtime-web-panel 1.1：Optimus / PowerXpress 高性能 GPU 提示（数据符号 + .def 导出）。
	private/GpuExports.cpp
)
set(Header_List
	private/MiniDump.h
)

add_executable(${PROJECT_NAME} ${Header_List} ${Source_List})

if(MSVC)
    target_sources(${PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/Editor/CascadedUtf8.manifest)
endif()

# Only the integration client and its owner share the optional test contract.
target_compile_definitions(CSharpHost PRIVATE CA_HOST_TABLE_DRIVER=1)
target_include_directories(CSharpHost PRIVATE ${CMAKE_SOURCE_DIR}/CSharpHost/tests)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/CSharpHost/tests
    ${CMAKE_SOURCE_DIR}/CefWebView/header/CefWebView)
if(TARGET ThreadManager_Execution AND TARGET nethost)
    # Keep stdexec headers and compiler flags out of the integration translation unit.
    add_library(DrawPreparation STATIC DrawPreparation.cpp ManagedPreparation.cpp)
    target_link_libraries(DrawPreparation PRIVATE ThreadManager_Execution nethost)
    target_link_libraries(${PROJECT_NAME} PRIVATE DrawPreparation)
    target_compile_definitions(${PROJECT_NAME} PRIVATE CA_DRAW_PREPARATION=1)
    add_dependencies(${PROJECT_NAME} WorkerTestHost)
endif()
# NVTX 3 is header-only. Keep the toolkit off the engine and public include paths.
find_path(CA_NVTX_INCLUDE_DIR nvtx3/nvToolsExt.h HINTS "$ENV{CUDA_PATH}/include")
if(CA_NVTX_INCLUDE_DIR)
    target_include_directories(${PROJECT_NAME} PRIVATE "${CA_NVTX_INCLUDE_DIR}")
    target_compile_definitions(${PROJECT_NAME} PRIVATE CA_TESTER_NVTX=1)
endif()
if(MSVC)
    set_source_files_properties(Main.cpp PROPERTIES COMPILE_OPTIONS "/bigobj")
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE CACore)
target_link_libraries(${PROJECT_NAME} PRIVATE ProfilerRuntime)
if(CA_WITH_TRACY)
    target_link_libraries(${PROJECT_NAME} PRIVATE Profiler_Tracy)
    target_compile_definitions(${PROJECT_NAME} PRIVATE CA_WITH_TRACY=1)
endif()
target_link_libraries(${PROJECT_NAME} PRIVATE ThreadManager_Interface)
target_link_libraries(${PROJECT_NAME} PRIVATE Rendering)
target_link_libraries(${PROJECT_NAME} PRIVATE ShaderCompiler)
target_link_libraries(${PROJECT_NAME} PRIVATE CAGeneralReourceSystem_Interface)
target_link_libraries(${PROJECT_NAME} PRIVATE WindowSystem_Interface)
target_link_libraries(${PROJECT_NAME} PRIVATE glm)
target_link_libraries(${PROJECT_NAME} PRIVATE IMGUI)
target_link_libraries(${PROJECT_NAME} PRIVATE assimp)
target_link_libraries(${PROJECT_NAME} PRIVATE stb)
target_link_libraries(${PROJECT_NAME} PRIVATE IOManager)
target_link_libraries(${PROJECT_NAME} PRIVATE magic_enum)
target_link_libraries(${PROJECT_NAME} PRIVATE IMGUIContext)
target_link_libraries(${PROJECT_NAME} PRIVATE ScriptHost)
target_link_libraries(${PROJECT_NAME} PRIVATE dbghelp)

# cef-realtime-web-panel 1.1（影响面 003）：驱动只读主模块导出表 —— Optimus/PowerXpress 两个数据符号
# 必须从**这个 exe** 导出（不能放进 CefWebView.dll）。.def 是纯 ASCII（中文注释会吃掉 EXPORTS 段，
# spike 实测）；/DEF 不自动进重建依赖，所以显式登记 LINK_DEPENDS。
if (MSVC)
  # Optimized builds of the integration-test translation unit exceed the COFF section limit.
  set_property(SOURCE Main.cpp APPEND PROPERTY COMPILE_OPTIONS "$<$<NOT:$<CONFIG:Debug>>:/bigobj>")
  target_link_options(${PROJECT_NAME} PRIVATE "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/gpu_exports.def")
  set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS
      "${CMAKE_CURRENT_SOURCE_DIR}/gpu_exports.def")
endif()

# 生成的绑定产物（`csharp-window-creation` 任务 2.8）：测试要拿弱句柄，只能走 C ABI 的
# `cawindow__IWindowSystem__NewWindow` / `__ResolveHandle`，所以要 include `<限定名线形>.Bindings.cpp`。
# 目录与 CSharpHost/CMakeLists.txt 里那条一致（同一个生成步骤写出的）。
target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_BINARY_DIR}/codegen/bindings
    ${CMAKE_SOURCE_DIR}/WindowSystem/header/CAWindow
    # csharp-reverse-interface-binding 8.1：反向资源产物按基名 include `IResource.h`（同上）。
    ${CMAKE_SOURCE_DIR}/GeneralResources/header/CAResource
    # csharp-resource-asset-foundation 4.2：门面产物按基名 include `IResourceRegistry.h`（同上）。
    ${CMAKE_SOURCE_DIR}/Interface/ScriptHost/header/ScriptHost
    # imgui-docking-sceneview 2.1：反向产物 `imgui_display__IImGuiUI.Bindings.cpp` 按基名 include
    # `IImGuiUI.h`（与所有产物同一条规则）—— 少了这一条，编译生成的 .cpp 时 C1083 找不到 IImGuiUI.h。
    ${CMAKE_SOURCE_DIR}/IMGUIContext/header/IMGUIContext
    # cef-realtime-web-panel 4.1：`TestCefWebPanel` 直接 include `<CefWebView/ICefPanel.h>` 读帧/读数。
    ${CMAKE_SOURCE_DIR}/CefWebView/header)

#target_link_libraries(${PROJECT_NAME} PRIVATE IOManager_FS)

if (CMAKE_VERSION VERSION_GREATER 3.12)
  set_property(TARGET ${PROJECT_NAME} PROPERTY CXX_STANDARD 20)
endif()
