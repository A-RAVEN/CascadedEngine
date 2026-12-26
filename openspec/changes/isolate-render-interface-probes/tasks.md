## 1. 现状清点与封装守卫基线

- [ ] 1.1 [P] [US1] 清点 `Interface/` 与 `CACore/header/` 中全部测试探针、故障注入声明和导出宏，以及 `D3D12RenderBackend`/`VulkanRenderBackendNew` 全部 `Tools/` 相对路径包含；逐处核实 `InstallGraphDependencyProbe`、`cache_budget::Observe`、`InstallGraphSubmissionProbe`、`InstallGraphAnnotations` 的所有调用方，区分生产性能采集契约与测试专用探针。
- [ ] 1.2 [P] [US2] 编写接口封装守卫脚本（`Tools/check_interface_encapsulation.py`），分别检查：① `Interface/` 与 `CACore/header/` 零测试探针/故障注入符号；② 渲染后端与接口目录零 `Tools/` 相对路径包含；③ 普通构建（`CA_SHADER_LIFETIME_PROBES=OFF`）双后端 DLL 导出表零测试专用探针符号；在改前仓库上运行并记录真实变红输出作为 red-green 基线。

## 2. 剥离公共头探针与反向依赖

- [ ] 2.1 [US1] 清理 `Interface/RenderInterface/header/GraphCacheBudget.h`，仅保留生产预算值类型与 `Pressure` 状态机，移除 `#ifdef CA_SHADER_LIFETIME_PROBES` 与 `Observe` 声明；将受控预算覆写迁至私有探针头并仅在探针构建启用。
- [ ] 2.2 [US1] 将 `Interface/RenderInterface/header/GraphDependencyProbe.h` 移出公共接口目录至内部探针头目录，并将 `GRAPH_DEPENDENCY_PROBE_EXPORT()` 及 `InstallGraphDependencyProbe` 导出严格门控在 `CA_SHADER_LIFETIME_PROBES=ON` 内；核对并调整 `DeferredGraphsTest.inc`、`ShaderImageDependencyTest.inc`、`SyncQueues.inc` 在普通构建与探针构建下的断言归属，确保普通构建不静默削弱任何功能断言。
- [ ] 2.3 [US1] 将 `Tools/GpuSyncTrace.h`、`Tools/TransientIntervalTrace.h`、`Tools/GpuSyncPlacement.h`、`Tools/GraphCacheBudgetProbe.inl` 迁入显式管理的内部探针头目录并通过 `CMakeLists.txt` 私有包含路径接入，消除 `D3D12RenderBackend`、`VulkanRenderBackendNew` 与 `Interface` 中全部 `../../../Tools/` 相对路径包含，保证普通构建零测试探针头参与编译。

## 3. 双模式验证、文档同步与编译验证

- [ ] 3.1 [US2] 在普通构建（`CA_SHADER_LIFETIME_PROBES=OFF`）下运行 `Tools/check_interface_encapsulation.py` 及其负控变异用例（在临时副本注入公共头探针与后端 `Tools/` 包含均须非零拒绝），核验双后端 DLL 导出表与绑定基线零回归。
- [ ] 3.2 [US1] [US2] 在探针构建（`CA_SHADER_LIFETIME_PROBES=ON`）下复跑受影响的同步与内存回归（`check_gpu_sync.py`、`check_gpu_queue_dependencies.py`、`check_graph_cache_retirement.py` 等），随后切回普通构建复跑 `python Tools/run_gpu_regression.py` 与 `CoreTests`。
- [ ] 3.3 [US2] 同步更新 `docs/testing.md` 与 `docs/architecture.md`（如有目录归属变化），记录封装守卫脚本入口与红态构造方法。
- [ ] 3.4 [US1] [US2] 编译验证与修复：恢复普通配置并运行 `build.bat`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
