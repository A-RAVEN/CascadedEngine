# CMakeList.txt: 顶层 CMake 项目文件，在此处执行全局配置
# 并包含子项目。
#
cmake_minimum_required (VERSION 3.12)
include("CMake/CACMakeUtils.cmake")

# Enable Hot Reload for MSVC compilers if supported.
if (POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<IF:$<AND:$<C_COMPILER_ID:MSVC>,$<CXX_COMPILER_ID:MSVC>>,$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>,$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>>")
endif()

if (POLICY CMP0140)
  cmake_policy(SET CMP0140 NEW)
endif()

project ("CascadedEngine")
add_compile_definitions(NOMINMAX=1)
#set(ENV{HTTP_PROXY} "http://127.0.0.1:7890")
#set(ENV{HTTPS_PROXY} "http://127.0.0.1:7890")

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Build-time CodeGen sidecar needs each module's exact compile env (include dirs + defines) to parse
# annotated headers with correct layout (see the archived change design: openspec/changes/archive/2026-09-20-engine-codegen-framework/design.md, Migration Plan
# step 1). compile_commands.json is the per-TU source of truth for that env; build.py's codegen() step
# reads it. Must be set before add_subdirectory so it applies to every target.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_EXE_LINKER_FLAGS    "${CMAKE_EXE_LINKER_FLAGS} /MANIFEST:NO")
set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} /MANIFEST:NO")
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} /MANIFEST:NO")
set(CXX_STANDARD 20)
if (CMAKE_VERSION VERSION_GREATER 3.12)
	set(CMAKE_CXX_STANDARD 20)
endif()

# Suppress specific warnings from Windows headers that are treated as errors
if(MSVC)
  # Disable warnings-as-errors and treat SDK headers as external to avoid SDK noise.
  add_compile_options(/WX-)
  add_compile_options(/external:anglebrackets /external:W0)

  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/wd4068>")  # Unknown pragma
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/wd26812>") # Prefer enum class over enum
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/wd26451>") # Arithmetic overflow/underflow
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/wd26495>") # Uninitialized member variable
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/wd28251>") # Inconsistent annotation
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/wd6387>")  # Parameter may be 0
endif()

SET(CMAKE_INSTALL_PREFIX ${PROJECT_SOURCE_DIR}/installed)

# External Project Help
add_subdirectory ("ExternalLib")

# Build-time CodeGen tool (libclang-based type-table extractor; engine does NOT link libclang)
# CodeGen 工具不在这里：它是独立工程（Tools/CodeGen/CMakeLists.txt 自带 project()），由 build.py 在自己
# 的构建目录 out/build/codegen-tool 里先建、先跑，再编译引擎。引擎不链接 libclang，也不该因为工具而重建。

# 包含子项目。
#add_subdirectory ("CASTL")
add_subdirectory ("CACore")
# imgui-editor-framework 1.2：IMGUIContext 要 `target_link_libraries(... ScriptHost)` 取到
# `ScriptHost/IScriptHost.h` 的 include 目录 —— CMake 的链接项只对**已定义**的目标生效，所以 ScriptHost
# 必须先于 IMGUIContext 定义（放在 Interface 段里就晚了，会被当成名为 ScriptHost 的库去链）。
add_subdirectory ("Interface/ScriptHost")
add_subdirectory ("IMGUIContext")
# Interface modules (core abstractions)
add_subdirectory ("Interface/CommandBus")
add_subdirectory ("CommandBus")
add_subdirectory ("Interface/Profiler")
add_subdirectory ("ProfilerRuntime")
option(CA_BUILD_PROFILER_BUILTIN "Build the optional unloadable built-in profiler module" ON)
if(CA_BUILD_PROFILER_BUILTIN)
    add_subdirectory(Profiler_Builtin)
endif()
option(CA_WITH_TRACY "Build the optional Tracy profiler client" OFF)
if(CA_WITH_TRACY)
    add_subdirectory(Profiler_Tracy)
endif()
add_subdirectory ("Interface/IOManager")
add_subdirectory ("Interface/RenderInterface")
add_subdirectory ("Interface/ShaderCompiler")
add_library(ShaderBuild STATIC ShaderBuild/ShaderBuild.cpp ShaderBuild/Cache.cpp)
target_include_directories(ShaderBuild PUBLIC ShaderBuild)
target_link_libraries(ShaderBuild PUBLIC Rendering ShaderCompiler)

# Core implementations
add_subdirectory ("ThreadManager")
add_subdirectory ("WindowSystem")
add_subdirectory ("GeneralResources")
add_subdirectory ("IOManager_FS")
add_subdirectory ("ShaderCompilerSlang")

# C# 宿主（把 CoreCLR 拉进本进程；手写壳，见 openspec/changes/.../csharp-hostfxr-bootstrap）
add_subdirectory ("CSharpHost")

# cef-realtime-web-panel 1.1：CEF 实时网页面板宿主模块（从 cef-accelerated-osr-spike 探针提炼）。
# 依赖 CEF 158.0.6 分发包（out/cef/cef158，CefWebView/fetch-cef.ps1 准备）；找不到包时 configure
# 显式失败（产品构建必须能落位运行时，不接受静默缺面板）。
add_subdirectory ("CefWebView")

# Render backends
add_subdirectory ("VulkanRenderBackendNew")
add_subdirectory ("D3D12RenderBackend")

# Test projects
#add_subdirectory ("Test/VulkanRendererBackendTester")
add_subdirectory ("Test/GPUBackendTester")
option(CA_SHADER_LIFETIME_PROBES "Enable queue gates and read-only shader pipeline probes for integration tests" OFF)
if(CA_SHADER_LIFETIME_PROBES)
  foreach(target IN ITEMS GPUBackendTester VulkanRenderBackend D3D12RenderBackend)
    target_compile_definitions(${target} PRIVATE CA_SHADER_LIFETIME_PROBES=1)
    target_include_directories(${target} PRIVATE "${CMAKE_SOURCE_DIR}/Test/RenderProbes")
  endforeach()
endif()
add_executable(ShaderLibraryCompiler ShaderLibraryCompiler/Main.cpp)
if(MSVC)
  target_sources(ShaderLibraryCompiler PRIVATE "${CMAKE_SOURCE_DIR}/Editor/CascadedUtf8.manifest")
endif()
target_link_libraries(ShaderLibraryCompiler PRIVATE CACore Rendering ShaderBuild)
add_dependencies(ShaderLibraryCompiler ShaderCompilerSlang)

add_executable(ShaderSpirvProbe EXCLUDE_FROM_ALL Test/ShaderParameters/SpirvProbe.cpp)
target_link_libraries(ShaderSpirvProbe PRIVATE CACore Rendering ShaderSpirv ShaderBuild)
add_dependencies(ShaderSpirvProbe ShaderCompilerSlang)
add_executable(ShaderArtifactProbe EXCLUDE_FROM_ALL Test/ShaderParameters/ArtifactProbe.cpp)
target_link_libraries(ShaderArtifactProbe PRIVATE CACore Rendering)
add_dependencies(ShaderArtifactProbe ShaderCompilerSlang)
add_executable(ShaderBuildProbe EXCLUDE_FROM_ALL Test/ShaderParameters/BuildProbe.cpp)
target_link_libraries(ShaderBuildProbe PRIVATE CACore ShaderBuild)
add_dependencies(ShaderBuildProbe ShaderCompilerSlang)
# The editor also presents standalone game windows. Package its copy shader in
# the Editor library so an empty editor project needs only that library.
set(present_shader_root "${CMAKE_CURRENT_SOURCE_DIR}/Rendering/Resources")
set(editor_shader_root "${CMAKE_CURRENT_BINARY_DIR}/editor-shader-input")
# An added higher-priority include or a same-timestamp edit cannot be represented by
# a list of previously successful inputs. Always enter the content-aware check.
add_custom_target(EditorShaderInputs
  COMMAND ${CMAKE_COMMAND} -E make_directory "${editor_shader_root}/Shaders"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/IMGUIContext/Resources/Shaders/Imgui.slang"
          "${present_shader_root}/Shaders/ViewportCopy.slang" "${editor_shader_root}/Shaders"
  VERBATIM)
function(add_host_shaders library source_root)
  set(output "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${library}Shaders")
  add_custom_target(${library}ShaderLibraries ALL)
  foreach(backend IN ITEMS Vulkan D3D12)
    add_custom_target(${library}${backend}Shaders
      COMMAND ShaderLibraryCompiler --host "${backend}" "${source_root}" "${output}"
              "${CMAKE_CURRENT_BINARY_DIR}/shader-cache"
      BYPRODUCTS "${output}/${backend}ShaderLibrary.shLib"
                 "${output}.shader-manifests/${backend}ShaderLibrary.shLib.manifest"
      WORKING_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
      VERBATIM)
    add_dependencies(${library}${backend}Shaders ShaderLibraryCompiler ShaderCompilerSlang ${backend}RenderBackend ${ARGN})
    add_dependencies(${library}ShaderLibraries ${library}${backend}Shaders)
  endforeach()
  add_dependencies(GPUBackendTester ${library}ShaderLibraries)
endfunction()
add_host_shaders(Editor "${editor_shader_root}" EditorShaderInputs)
add_host_shaders(Presentation "${present_shader_root}")
add_subdirectory ("Editor")
add_subdirectory ("Player")
add_subdirectory ("Test/CoreTests")
add_subdirectory ("Test/ModuleLifecycle")
add_subdirectory ("Test/TaskSchedulerTests")
add_subdirectory ("Test/ProfilerTests")
add_subdirectory ("Test/CommandBusTests")
add_subdirectory ("Test/AsyncMesh")

# cef-accelerated-osr-spike 1.1：CEF OSR 探针默认不进构建（option 默认 OFF，仅 ON 时登记子目录）。
# build.py 的 configure() 只传 preset / GIT_EXECUTABLE / --offline-fetch，没有 -D 透传通道；为不改 build.py，
# 这里允许用环境变量 CEF_OSR_SPIKE=ON 显式开启（不支持用 -D 开启：每次 configure 都会被这里归一）。探针
# 产物落 out/cef-spike/，与产品 bin（out/build/<预设>/bin）隔离，不新增/不改任何产品目标。
option(CEF_OSR_SPIKE "构建 CEF OSR spike 探针" OFF)
if(DEFINED ENV{CEF_OSR_SPIKE} AND "$ENV{CEF_OSR_SPIKE}" STREQUAL "ON")
  set(CEF_OSR_SPIKE ON CACHE BOOL "构建 CEF OSR spike 探针" FORCE)
else()
  set(CEF_OSR_SPIKE OFF CACHE BOOL "构建 CEF OSR spike 探针" FORCE)
endif()
if(CEF_OSR_SPIKE)
  add_subdirectory ("Test/CefOsrSpike")
endif()
