## Context

根据 `AGENTS.md` 与引擎设计手册「严禁破坏接口封装」，跨模块只能依赖公开契约，测试探针与故障注入开关不得进入通用公开接口，生产模块也不得反向依赖测试工具目录。审计当前代码库发现三处明确越界：

1. **公共头中的故障注入钩子**：`Interface/RenderInterface/header/GraphCacheBudget.h` 在公共头中通过 `#ifdef CA_SHADER_LIFETIME_PROBES` 声明测试覆写入口 `cache_budget::Observe(...)`，且实现位于 `Tools/GraphCacheBudgetProbe.inl`。
2. **公共头中的测试依赖探针与普通构建导出**：`Interface/RenderInterface/header/GraphDependencyProbe.h` 明确注释为测试专用（`Optional backend-local trace for dependency tests`），却位于公共 `Interface/RenderInterface/header/`，并且 `D3D12RenderBackend` 与 `VulkanRenderBackendNew` 通过 `GRAPH_DEPENDENCY_PROBE_EXPORT()` 在**普通生产构建**（`CA_SHADER_LIFETIME_PROBES=OFF`）中也向 DLL 导出 `InstallGraphDependencyProbe`。
3. **生产后端对 `Tools/` 的反向相对路径包含**：`D3D12RenderBackend` 与 `VulkanRenderBackendNew` 有 26+ 处 `#include "../../../Tools/GpuSyncTrace.h"` / `TransientIntervalTrace.h` / `GpuSyncPlacement.h`，使核心渲染后端在源码结构上反向依赖仓库顶层 `Tools/` 目录。

同时需要区分两类不同性质的观察机制：
- **生产侧性能插桩**：`Interface/RenderInterface/header/GraphSubmissionProbe.h`（`graph_probe`）供 `ProfilerRuntime` 与 `ProfilerGraphProbe` 转发图执行 CPU 区间和可选 NVTX 注释，属于通用性能采集边界（需核实其是否保留为受控性能契约，不与测试故障注入混用）。
- **测试专用探针与故障注入**：`GraphDependencyProbe`、`cache_budget::Observe`、`GpuSyncTrace`、`TransientIntervalTrace`、`GpuSyncPlacement`、`TestPersistentBufferInfo` 等仅服务于 `GPUBackendTester` 回归与审计脚本，应严格与公共契约及普通生产构建隔离。

## Goals / Non-Goals

**Goals:**
- 清除公共 `Interface/` 头文件中的所有测试探针与故障注入声明（包括 `GraphCacheBudget.h` 的 `CA_SHADER_LIFETIME_PROBES` 分支与 `GraphDependencyProbe.h`）。
- 保证普通生产构建（`CA_SHADER_LIFETIME_PROBES=OFF`）生成的 `D3D12RenderBackend.dll` 与 `VulkanRenderBackend.dll` 不导出任何测试专用探针符号。
- 消除两后端对 `../../../Tools/` 的相对路径包含，将探针头收纳至显式的构建期私有/探针目录或内部 CMake 目标，普通构建不引入任何测试探针头。
- 补齐可自动失败的封装守卫脚本（静态扫描公共头与后端包含路径 + 校验普通构建 DLL 导出表），并保证开启 `CA_SHADER_LIFETIME_PROBES=ON` 时既有 GS-01～04 / GM-09 / GM-10A～F 回归脚本继续全部通过。

**Non-Goals:**
- 不移除或削弱探针构建（`CA_SHADER_LIFETIME_PROBES=ON`）下的既有测试覆盖与离线核验能力。
- 不改变 `CRenderBackend` / `GPUGraph` / `GPUFrame` 的公开渲染方法或 C# 绑定产物。
- 不重构 `ProfilerRuntime` 的正常性能采集协议。

## Decisions

1. **剥离 `GraphCacheBudget.h` 的故障注入声明**
   - `Interface/RenderInterface/header/GraphCacheBudget.h` 只保留纯值类型 `Reading` 与滞回状态机 `Pressure`（纯生产逻辑，零宏条件、零测试符号）。
   - 受控压力采样覆写迁入私有探针头（仅在 `CA_SHADER_LIFETIME_PROBES=ON` 时由各后端自身的内存预算采样点调用），普通构建下两端直接将原生 `DXGI` / `VK_EXT_memory_budget` 样本交给 `Pressure::Update`。

2. **将 `GraphDependencyProbe` 迁出公共 `Interface/` 并按探针宏门控导出**
   - 将 `GraphDependencyProbe.h` 移出 `Interface/RenderInterface/header/`，放入专门的内部测试探针公共私有目录（例如 `Test/Probes/` 或仅由探针目标附加的私有 include 目录），并仅在 `CA_SHADER_LIFETIME_PROBES=ON` 时编译导出 `InstallGraphDependencyProbe`。
   - 同步核查调用 `InstallGraphDependencyProbe` 的测试（`DeferredGraphsTest.inc`、`ShaderImageDependencyTest.inc`、`SyncQueues.inc`）：确认哪些用例在普通构建下运行、哪些本就要求探针构建；对于普通构建下也运行的用例，绝不依赖 `InstallGraphDependencyProbe` 或在普通构建下静默跳过核心断言（保持普通构建功能断言完整，依赖轨迹深检走探针构建）。

3. **切断后端对 `../../../Tools/` 的反向包含，统一通过 CMake 内部探针头目录提供**
   - 将 `Tools/GpuSyncTrace.h`、`Tools/TransientIntervalTrace.h`、`Tools/GpuSyncPlacement.h`、`Tools/GraphCacheBudgetProbe.inl` 及迁出的 `GraphDependencyProbe.h` 归口到专门的内部探针头目录（仅当 `CA_SHADER_LIFETIME_PROBES=ON` 时通过 `target_include_directories(... PRIVATE ...)` 注入到 `D3D12RenderBackend`、`VulkanRenderBackendNew`、`GPUBackendTester`），或提供一个零依赖的无操作 stub 头使普通构建完全不接触测试探针实现。
   - 核查所有 `D3D12RenderBackend`、`VulkanRenderBackendNew`、`Interface` 源码，确保不再出现任何 `Tools/` 相对路径包含。

4. **双层自动守卫（Red-Green 可失败）**
   - **静态源码守卫**（如 `Tools/check_interface_encapsulation.py`）：扫描 `Interface/` 与 `CACore/header/` 断言零 `CA_SHADER_LIFETIME_PROBES`、零 `SELFTEST`/故障注入钩子、零测试探针头；扫描 `D3D12RenderBackend/`、`VulkanRenderBackendNew/`、`Interface/` 断言零 `Tools/` 相对路径包含。
   - **二进制导出守卫**：在普通构建产物上运行 `dumpbin /exports`（或 PE 导出表解析）校验 `D3D12RenderBackend.dll` 与 `VulkanRenderBackend.dll` 不含 `InstallGraphDependencyProbe` 及任何 `Test*Probe` / `TestPersistentBufferInfo` 等测试导出符号；同时在探针构建上确认上述符号存在且受 `CA_SHADER_LIFETIME_PROBES=ON` 门控。

## Risks / Trade-offs

- **既有普通构建测试可能隐式调用 `InstallGraphDependencyProbe`** → 实施前必须逐一核查 `DeferredGraphsTest.inc`、`ShaderImageDependencyTest.inc`、`SyncQueues.inc` 与所有 `Tools/check_*.py` 脚本在普通构建下的调用路径：若某普通构建脚本此前依赖 `InstallGraphDependencyProbe`，需区分该脚本是否应归入探针构建套件，或把其中不依赖探针的功能断言留在普通构建，绝不削弱任何回归断言。
- **既有探针回归脚本与构建命令兼容性** → 移动头文件与宏门控后，须在 `CA_SHADER_LIFETIME_PROBES=ON` 与 `OFF` 两种构建下分别复跑受影响的同步与内存回归，确保离线证据格式与既有验收命令不受破坏。
- **`GraphSubmissionProbe.h` 的边界界定** → 须逐处核实 `InstallGraphSubmissionProbe` 与 `InstallGraphAnnotations` 的全部调用方（含 `ProfilerRuntime`、`ProfilerGraphProbe`、`check_frame_submission.py`、`check_tracy.py`、`trace-vulkan-with-nsight`），明确区分“生产可插拔性能采集接口”与“测试专用探针”，避免误伤 Tracy/NVTX 生产采集通路。
