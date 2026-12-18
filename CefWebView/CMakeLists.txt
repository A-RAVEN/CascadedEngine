# CefWebView 模块（cef-realtime-web-panel 1.1 / 1.2 / 2.1）：CEF 加速离屏宿主产品化。
#
# 形态：MODULE（产出 bin/CefWebView.dll，由引擎按名字加载，CA_ADD_MODULE(CefWebView)）。
# 依赖：CEF 158.0.6 标准分发包（out/cef/cef158，由 CefWebView/fetch-cef.ps1 下载；官方
# libcef_dll_wrapper 现场编静态库）；libcef 走 delay-load（bin/cef 未落位时模块仍可加载，
# 只有 CEF 面板不可用并显式报错 —— spec MUST）。
#
# 落位：POST_BUILD 调 stage-cef-runtime.ps1，把 CEF 运行时拷到 <产品 bin>/cef，且**排除**
# vulkan-1.dll / d3dcompiler_47.dll（design D5：DLL 劫持风险）。

set(PROJECT_NAME CefWebView)
project(${PROJECT_NAME})

set(CEF_ROOT "${CMAKE_SOURCE_DIR}/out/cef/cef158")
if (NOT EXISTS "${CEF_ROOT}/include/cef_browser.h")
  message(FATAL_ERROR
    "找不到 CEF 158.0.6 分发包：${CEF_ROOT}\n"
    "先运行：pwsh -NoProfile -ExecutionPolicy Bypass -File CefWebView/fetch-cef.ps1\n"
    "（产品构建必须能落位 CEF 运行时；缺包时请先下载，不接受静默跳过。）")
endif()

# CEF wrapper 与产品统一用 /MD；CEF 的 cef_variables.cmake 默认给 wrapper 加 /MT，混链会 LNK2038。
set(CEF_RUNTIME_LIBRARY_FLAG "/MD" CACHE STRING "CEF wrapper 的 MSVC 运行库标志" FORCE)
set(USE_SANDBOX OFF CACHE BOOL "CEF 不使用 sandbox" FORCE)
list(APPEND CMAKE_MODULE_PATH "${CEF_ROOT}/cmake")
find_package(CEF REQUIRED)
# wrapper 必须显式做静态库（CEF 的 libcef_dll/CMakeLists.txt 用不带类型的 add_library，受
# BUILD_SHARED_LIBS 控制；产品其它目标不依赖这个全局开关，这里临时设成 OFF 再恢复）。
set(_previous_build_shared_libs "${BUILD_SHARED_LIBS}")
set(BUILD_SHARED_LIBS OFF)
if (NOT TARGET libcef_dll_wrapper)
  add_subdirectory("${CEF_ROOT}/libcef_dll" "${CMAKE_BINARY_DIR}/libcef_dll_wrapper")
endif()
set(BUILD_SHARED_LIBS "${_previous_build_shared_libs}")

file(GLOB_RECURSE Source_List "private/*.cpp")
file(GLOB_RECURSE Header_List "header/*.h" "private/*.h")

add_library(${PROJECT_NAME} MODULE ${Header_List} ${Source_List})

target_include_directories(${PROJECT_NAME} PUBLIC header)
target_include_directories(${PROJECT_NAME} PRIVATE
    private
    "${CEF_ROOT}"
    # 生成的绑定产物：接口编号常量与 EngineApi 布局（只含常量/声明，不含状态）。
    ${CMAKE_BINARY_DIR}/codegen/bindings
    # ScriptHost 与公开渲染接口的 include 根。
    ${CMAKE_SOURCE_DIR}/Interface/ScriptHost/header/ScriptHost
    ${CMAKE_SOURCE_DIR}/Interface/RenderInterface/header)

target_link_libraries(${PROJECT_NAME} PRIVATE CACore)
target_link_libraries(${PROJECT_NAME} PRIVATE ScriptHost WindowSystem_Interface imm32)
target_link_libraries(${PROJECT_NAME} PRIVATE Rendering ThreadManager_Interface CAGeneralReourceSystem_Interface)
target_link_libraries(${PROJECT_NAME} PRIVATE libcef_dll_wrapper)
if (DEFINED CEF_LIB_DEBUG AND DEFINED CEF_LIB_RELEASE)
  target_link_libraries(${PROJECT_NAME} PRIVATE debug "${CEF_LIB_DEBUG}" optimized "${CEF_LIB_RELEASE}")
elseif (DEFINED CEF_LIBRARY)
  target_link_libraries(${PROJECT_NAME} PRIVATE "${CEF_LIBRARY}")
endif()
if (DEFINED CEF_STANDARD_LIBS)
  target_link_libraries(${PROJECT_NAME} PRIVATE ${CEF_STANDARD_LIBS})
endif()
target_link_libraries(${PROJECT_NAME} PRIVATE ole32 oleaut32 uuid version user32 gdi32 shell32 advapi32)

# 运行库：Debug=/MDd，其它=/MD（与 CEF wrapper 一致，防 LINK2038）。
set_property(TARGET ${PROJECT_NAME} PROPERTY MSVC_RUNTIME_LIBRARY
    "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
target_compile_options(${PROJECT_NAME} PRIVATE
    "$<$<CONFIG:Debug>:/MDd>"
    "$<$<NOT:$<CONFIG:Debug>>:/MD>"
    /EHsc /utf-8 /W4 /WX- /wd4100 /wd4324)
target_compile_definitions(${PROJECT_NAME} PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00
    VK_USE_PLATFORM_WIN32_KHR)

# libcef 走 delay-load（spec MUST：exe/模块静态导入表不含 libcef；加载序列见 CefCommon.cpp）。
# CefWebViewDispatchSubprocess 是给宿主 exe 在 main 最前调的分派入口（CEF 子进程必须早于
# MiniDump/CRT 钩子返回；实现见 private/CefWebViewModule.cpp）。
if (MSVC)
  target_link_options(${PROJECT_NAME} PRIVATE "/DELAYLOAD:libcef.dll")
  target_link_libraries(${PROJECT_NAME} PRIVATE delayimp)
endif()

CA_SETUP_MODULE(${PROJECT_NAME})

# CEF 运行时落位到产品 bin/cef（POST_BUILD）。脚本也接受手工执行：
#   pwsh -File CefWebView/stage-cef-runtime.ps1 -CefRoot out/cef/cef158 `
#        -Destination out/build/x64-debug/bin/cef -Configuration Debug
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/stage-cef-runtime.ps1"
            -CefRoot "${CEF_ROOT}"
            -Destination "${CMAKE_BINARY_DIR}/bin/cef"
            -Configuration "$<CONFIG>"
    COMMENT "落位 CEF 运行时到 <产品 bin>/cef（排除 vulkan-1.dll / d3dcompiler_47.dll）"
    VERBATIM)

if (CMAKE_VERSION VERSION_GREATER 3.12)
  set_property(TARGET ${PROJECT_NAME} PROPERTY CXX_STANDARD 20)
endif()
