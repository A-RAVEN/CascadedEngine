## Why

在近期 GPU 同步与临时内存回归推进过程中，部分测试专用探针与故障注入钩子进入了公共接口目录与普通生产构建：`Interface/RenderInterface/header/GraphCacheBudget.h` 直接在公共头中声明 `#ifdef CA_SHADER_LIFETIME_PROBES` 故障注入入口 `Observe`；`Interface/RenderInterface/header/GraphDependencyProbe.h` 作为测试专用依赖追踪头放在公共接口目录并通过 `GRAPH_DEPENDENCY_PROBE_EXPORT()` 在普通生产构建中向双后端 DLL 导出 `InstallGraphDependencyProbe`；此外，两后端生产源码散落 26+ 处 `#include "../../../Tools/GpuSyncTrace.h"` / `TransientIntervalTrace.h` / `GpuSyncPlacement.h` 反向依赖 `Tools/` 目录。这些做法直接违反 `AGENTS.md` 与引擎设计手册「严禁破坏接口封装」规范（测试探针与故障注入开关不得进入通用公开契约，跨模块不得反向依赖测试工具目录）。

## What Changes

- 将故障注入与测试专用探针从公共 `Interface/RenderInterface/header/` 剥离：`GraphCacheBudget.h` 保留纯生产预算状态机（`Reading`、`Pressure`），移除 `#ifdef CA_SHADER_LIFETIME_PROBES` 与测试覆写声明；`GraphDependencyProbe.h` 从公共接口目录迁出至后端私有/探针专用目录。
- 将 `InstallGraphDependencyProbe` 及其他仅服务于测试验证的 DLL 导出严格隔离在显式探针构建条件（`CA_SHADER_LIFETIME_PROBES`）之内，确保普通生产构建（`CA_SHADER_LIFETIME_PROBES=OFF`）的双后端 DLL 不导出任何测试专用符号；明确区分并保留生产侧通用性能插桩入口（如 `ProfilerRuntime` 使用的 `graph_probe`）。
- 消除 `D3D12RenderBackend` 与 `VulkanRenderBackendNew` 中经 `../../../Tools/` 相对路径包含测试工具头的反向依赖，通过清晰的构建期内部探针目标或私有头组织探针宏，且普通构建下零测试头文件参与编译。
- 新增静态源码守卫与普通构建 DLL 导出表自动化校验脚本（red-green 可失败），防止后续变更再次将测试探针或故障注入开关引入公共接口头或普通构建导出面。

## Non-goals

- 不删除或削弱现有 GS-01～04、GM-09、GM-10A～F 在探针构建（`CA_SHADER_LIFETIME_PROBES=ON`）下的观测能力与已有验收脚本。
- 不更改 `CRenderBackend` / `GPUGraph` / `GPUFrame` 的公开渲染语义、资源同步所有权或 C# 绑定面。
- 不重构 `ProfilerRuntime` / `Profiler_Tracy` 的生产性能采集契约（`graph_probe` 如确需由生产性能采集使用，须核实其公开定位与边界，不与测试故障注入混用）。
- 不在本 change 中拆分巨型测试文件 `Test/GPUBackendTester/Main.cpp` 或清理历史 `Tools/` 审计脚本。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-sync-testing`：补充接口封装与普通构建隔离要求——公共 `Interface/` 头不得包含测试探针或故障注入开关，普通生产构建 DLL 不得导出测试专用依赖/探针符号，后端生产源码不得通过相对路径反向依赖 `Tools/` 目录。

## Impact

- 影响模块：`Interface/RenderInterface`（`GraphCacheBudget.h`、`GraphDependencyProbe.h`）、`D3D12RenderBackend`、`VulkanRenderBackendNew`、`CMakeLists.txt`、`Test/GPUBackendTester`、`Tools/`（新增封装守卫检查脚本，并兼容既有 `check_gpu_sync*.py` / `check_graph_*.py`）。
- 不影响普通构建的 C# 绑定产物与日常双后端静默 GPU 回归。
