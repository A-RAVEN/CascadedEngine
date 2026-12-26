# CEF OSR spike 探针（cef-accelerated-osr-spike 1.1）。
#
# 只在根 CMakeLists.txt 的 option(CEF_OSR_SPIKE ...) 为 ON 时被 add_subdirectory；
# 默认 OFF 时这个目录完全不参与配置。探针源码/资源都留在这个目录，产物全部落 out/cef-spike/
# （与产品 bin：out/build/<预设>/bin 隔离），不改任何产品目标。
#
# 构建（由主循环执行，经 build.py 的 configure 通道）：
#   $env:CEF_OSR_SPIKE='ON'; python build.py --configure
#   out/cef-spike/bin/CefOsrSpike.exe

set(PROJECT_NAME CefOsrSpike)
set(CEF_ROOT "${CMAKE_SOURCE_DIR}/out/cef/cef158")
set(CEF_SPIKE_ROOT "${CMAKE_SOURCE_DIR}/out/cef-spike")

if (NOT EXISTS "${CEF_ROOT}/include/cef_browser.h")
  message(FATAL_ERROR
    "CEF_OSR_SPIKE=ON，但找不到 CEF 158.0.6 分发包：${CEF_ROOT}\n"
    "先运行：pwsh -NoProfile -ExecutionPolicy Bypass -File Test/CefOsrSpike/fetch-cef.ps1")
endif()

# CEF 官方二分发包自带 cmake/FindCEF.cmake 与 libcef_dll/CMakeLists.txt；wrapper 必须现场编。
# 本工程用默认的 /MD 运行库；CEF 的 cef_variables.cmake 默认给 wrapper 加 /MT，混链会 LNK2038，所以先设成 /MD。
set(CEF_RUNTIME_LIBRARY_FLAG "/MD" CACHE STRING "CEF wrapper 的 MSVC 运行库标志" FORCE)
# 探针显式 settings.no_sandbox=true；这里同时关掉 CEF wrapper 的 sandbox 源，避免引入 sandbox 链接依赖。
set(USE_SANDBOX OFF CACHE BOOL "CEF spike 不使用 sandbox" FORCE)
list(APPEND CMAKE_MODULE_PATH "${CEF_ROOT}/cmake")
find_package(CEF REQUIRED)
# 本工程是显式登记制，但 CEF 的 libcef_dll/CMakeLists.txt 用的是不带类型的 add_library，
# 受 BUILD_SHARED_LIBS 控制。产品的模块目标可能把 BUILD_SHARED_LIBS 设成 ON（本次实测 wrapper 被
# 编成了 libcef_dll_wrapper.dll 并因不链 libcef 而 LNK1120）；wrapper 必须显式做静态库。
set(BUILD_SHARED_LIBS OFF)
if(NOT TARGET libcef_dll_wrapper)
  add_subdirectory("${CEF_ROOT}/libcef_dll" "${CMAKE_BINARY_DIR}/libcef_dll_wrapper")
endif()

set(Source_List
    main.cpp
    probe_common.cpp
    probe_exports.cpp
    gpu.cpp
    cef_host.cpp
    frame_consumer.cpp
    frame_audit.cpp
    d3d12_copy.cpp
    vulkan_copy.cpp
    png_wic.cpp
    webview2_capture.cpp
    lifecycle.cpp
)
set(Header_List
    probe_common.h
    gpu.h
    cef_host.h
    frame_consumer.h
    frame_audit.h
    d3d12_copy.h
    vulkan_copy.h
    png_wic.h
    webview2_capture.h
    lifecycle.h
)

add_executable(${PROJECT_NAME} ${Header_List} ${Source_List})

# CEF 的 cef_variables.cmake 在 Ninja 下会清空目录作用域的 CMAKE_CXX_FLAGS_DEBUG/RELEASE；为防探针与
# CEF wrapper 的 CRT 运行库不一致（LNK2038），显式钉死：Debug=/MDd，其它=/MD。
set_property(TARGET ${PROJECT_NAME} PROPERTY MSVC_RUNTIME_LIBRARY
    "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
# /DEF 文件不在 LINK_FLAGS 的依赖里；显式登记，改导出定义时 Ninja 才会重链。
set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/probe_exports.def"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/test-page.html")

# 探针 exe 落 out/cef-spike/bin/，CEF 运行库落 out/cef-spike/ 根（见 stage-cef-runtime.ps1 的说明）。
set_target_properties(${PROJECT_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CEF_SPIKE_ROOT}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CEF_SPIKE_ROOT}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CEF_SPIKE_ROOT}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CEF_SPIKE_ROOT}/bin")
set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME "CefOsrSpike")

target_include_directories(${PROJECT_NAME} PRIVATE
    "${CEF_ROOT}"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

# CEF 的 wrapper 静态库 + 官方导入库。CEF 分发包的 cef_variables.cmake 提供
# CEF_LIB_DEBUG / CEF_LIB_RELEASE 两个绝对路径（没有 CEF_LIBRARY 变量）；Debug 用 Debug 导入库，
# 其它配置（含 RelWithDebInfo）用 Release 导入库。
target_link_libraries(${PROJECT_NAME} PRIVATE libcef_dll_wrapper)
if (DEFINED CEF_LIB_DEBUG AND DEFINED CEF_LIB_RELEASE)
  target_link_libraries(${PROJECT_NAME} PRIVATE debug "${CEF_LIB_DEBUG}" optimized "${CEF_LIB_RELEASE}")
elseif (DEFINED CEF_LIBRARY)
  target_link_libraries(${PROJECT_NAME} PRIVATE "${CEF_LIBRARY}")
endif()
if (DEFINED CEF_STANDARD_LIBS)
  target_link_libraries(${PROJECT_NAME} PRIVATE ${CEF_STANDARD_LIBS})
endif()

# D3D11/D3D12/Vulkan/图片编解码（WIC）与系统库。
find_package(Vulkan REQUIRED)
if (TARGET Vulkan::Vulkan)
  set(CEF_SPIKE_VULKAN_LINK Vulkan::Vulkan)
else()
  set(CEF_SPIKE_VULKAN_LINK ${Vulkan_LIBRARIES})
  target_include_directories(${PROJECT_NAME} PRIVATE ${Vulkan_INCLUDE_DIRS})
endif()
target_link_libraries(${PROJECT_NAME} PRIVATE
    d3d11 d3d12 dxgi dxguid
    ole32 oleaut32 uuid
    windowscodecs shlwapi version
    user32 gdi32 shell32 advapi32
    ${CEF_SPIKE_VULKAN_LINK}
)

# WebView2：用本机 NuGet 缓存里的原生 SDK（与 C# 侧同一份包），静态 Loader 避免再落一个 DLL。
file(GLOB _wv2_headers "$ENV{USERPROFILE}/.nuget/packages/microsoft.web.webview2/*/build/native/include/WebView2.h")
if (NOT _wv2_headers)
  message(FATAL_ERROR
    "找不到 WebView2 原生 SDK（$ENV{USERPROFILE}/.nuget/packages/microsoft.web.webview2/*/build/native/include/WebView2.h）。\n"
    "6.2 的前端回归要用本机 WebView2 运行时现渲基准，先确保 NuGet 包已还原。")
endif()
list(SORT _wv2_headers)
list(GET _wv2_headers -1 _wv2_header)
get_filename_component(_wv2_include_dir "${_wv2_header}" DIRECTORY)
get_filename_component(_wv2_package_dir "${_wv2_include_dir}" DIRECTORY)   # .../build/native
get_filename_component(_wv2_build_dir "${_wv2_package_dir}" DIRECTORY)     # .../build
get_filename_component(_wv2_root "${_wv2_build_dir}" DIRECTORY)            # .../<version>
# 用 WebView2Loader.dll（而不是静态 Loader）：静态 Loader 是 Release 构建，和 Debug 探针的 /MDd
# 混在一起会有 CRT 不一致风险；DLL 版跨配置安全，且只复制到探针自己的 bin/，不进产品 bin。
set(_wv2_loader "${_wv2_package_dir}/x64/WebView2Loader.dll.lib")
set(_wv2_loader_dll "${_wv2_package_dir}/x64/WebView2Loader.dll")
if (NOT EXISTS "${_wv2_loader}" OR NOT EXISTS "${_wv2_loader_dll}")
  message(FATAL_ERROR "找不到 WebView2Loader.dll/.lib：${_wv2_package_dir}/x64")
endif()
target_include_directories(${PROJECT_NAME} PRIVATE "${_wv2_include_dir}")
target_link_libraries(${PROJECT_NAME} PRIVATE "${_wv2_loader}")

# libcef.dll 走 delay-load：exe 在 bin/ 子目录、libcef.dll 在父目录，必须先让 main() 里
# AddDllDirectory(out/cef-spike) 再加载（见 probe_common.cpp 的 PrepareCefDllSearch）。
if (MSVC)
  # 探针入口用 wmain（Unicode 命令行）；显式钉 CRT 入口，避免链接器按 mainCRTStartup 找 main。
  # probe_exports.def 把 NVIDIA/AMD 的高性能 GPU 请求数据符号导出（2.1）。
  target_link_options(${PROJECT_NAME} PRIVATE
      "/ENTRY:wmainCRTStartup"
      "/DELAYLOAD:libcef.dll"
      "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/probe_exports.def")
  target_link_libraries(${PROJECT_NAME} PRIVATE delayimp)
  # 显式钉运行库标志：CEF 的 cef_variables.cmake 会清掉目录作用域的 CMAKE_CXX_FLAGS_DEBUG/RELEASE，
  # 而工程的 cmake_minimum_required(3.12) 没有开 CMP0091 NEW，MSVC_RUNTIME_LIBRARY 属性可能不生效。
  # 探针与 CEF wrapper 必须同为 /MDd（Debug）或 /MD（其它），否则 LNK2038。
  target_compile_options(${PROJECT_NAME} PRIVATE
      "$<$<CONFIG:Debug>:/MDd>"
      "$<$<NOT:$<CONFIG:Debug>>:/MD>"
      /EHsc /utf-8 /W4 /WX- /wd4100 /wd4324)
endif()

target_compile_definitions(${PROJECT_NAME} PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00
    VK_USE_PLATFORM_WIN32_KHR
    CEF_SPIKE_ROOT_DIR="${CEF_SPIKE_ROOT}"
)

# WebView2Loader.dll 只放探针 bin/（6.2 用；与产品 bin 隔离）。
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_wv2_loader_dll}"
            "${CEF_SPIKE_ROOT}/bin/WebView2Loader.dll"
    COMMENT "复制 WebView2Loader.dll 到探针 bin/")

# CEF 运行库 + 探针页面落位。构建后自动跑；脚本内部按 libcef.dll 时间戳跳过重复复制。
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/stage-cef-runtime.ps1"
            -CefRoot "${CEF_ROOT}"
            -Destination "${CEF_SPIKE_ROOT}"
            -Configuration "$<CONFIG>"
    COMMENT "落位 CEF 运行时到 ${CEF_SPIKE_ROOT}（与产品 bin 隔离）"
    VERBATIM)
