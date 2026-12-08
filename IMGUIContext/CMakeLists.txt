set(PROJECT_NAME IMGUIContext)
project (${PROJECT_NAME})

file(GLOB_RECURSE Source_List "*.cpp")
file(GLOB_RECURSE Header_List "*.h")

add_library(${PROJECT_NAME} STATIC ${Header_List} ${Source_List})

target_include_directories(${PROJECT_NAME} PUBLIC header)
target_include_directories(${PROJECT_NAME} PRIVATE header/IMGUIContext ${CMAKE_SOURCE_DIR}/CefWebView/header)
target_link_libraries(${PROJECT_NAME} PRIVATE CACore)
target_link_libraries(${PROJECT_NAME} PRIVATE ThreadManager_Interface)
target_link_libraries(${PROJECT_NAME} PRIVATE Rendering)
target_link_libraries(${PROJECT_NAME} PRIVATE CAGeneralReourceSystem_Interface)
target_link_libraries(${PROJECT_NAME} PRIVATE WindowSystem_Interface)
target_link_libraries(${PROJECT_NAME} PRIVATE IMGUI)
# imgui-editor-framework 1.2：`IImGui` 由 IMGUIContext 在 `Init` 里登记给 CSharpHost —— 需要
# `ScriptHost/IScriptHost.h`（INTERFACE 目标，顺带带来 `Interface/ScriptHost/header` 这个 include 目录；
# 不连它编译 `#include <ScriptHost/IScriptHost.h>` 会 C1083）。目标真名是 `ScriptHost`，
# **没有** `ScriptHost_Interface` 这个名字。
target_link_libraries(${PROJECT_NAME} PRIVATE ScriptHost)
# 生成的 `BindingRegistry.Bindings.h` 提供 `kBindingInterfaceIdimgui_display__IImGui`（编号唯一来源是
# Tools/CodeGen/interface-ids.lock）：登记时用它，不手抄数字。
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_BINARY_DIR}/codegen/bindings)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/Interface/ScriptHost/header)
target_link_libraries(${PROJECT_NAME} PRIVATE glm)
target_link_libraries(${PROJECT_NAME} PRIVATE TimerSystem_Impl)
target_link_libraries(${PROJECT_NAME} PRIVATE stb)
# editor-agent-control 1.2：WIC PNG 编码/解码（`windowscodecs` + `shlwapi` 的 SHCreateStreamOnFileEx，
# 与 Test/CefOsrSpike/png_wic.cpp 先例同一组库）+ COM 初始化（ole32）。
target_link_libraries(${PROJECT_NAME} PRIVATE windowscodecs shlwapi ole32)
CA_SETUP_MODULE(${PROJECT_NAME})

if (CMAKE_VERSION VERSION_GREATER 3.12)
  set_property(TARGET ${PROJECT_NAME} PROPERTY CXX_STANDARD 20)
endif()