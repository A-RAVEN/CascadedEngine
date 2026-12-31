# Tasks: add-builtin-profiler-capture (`P4` / `PROF-01a`)

## 1. Independent Unloadable `Profiler_Builtin.dll` & Bounded Capture Core

- [ ] 1.1 [P] [US1] 新增 `Profiler_Builtin/header/Profiler/BuiltinApi.h`（版本化 C ABI 工厂与会话/预算/状态/丢弃统计结构）与 `Profiler_Builtin/CMakeLists.txt`（`SHARED` 库目标 `Profiler_Builtin`，受 `CA_BUILD_PROFILER_BUILTIN` 开关控制，零 Tracy/ImGui/CEF/编辑器依赖），并实现宿主通用 RAII 装卸器（`LoadLibraryW` / `Stop` → `Drain` → 封存 → `Destroy` → `FreeLibrary`，排空超时保活所有权）。
- [ ] 1.2 [US1] 实现 `Profiler_Builtin` 有界无锁采集核（每会话独立编号、单调时钟原点、预分配每线程记录块、线程退出保活、同步区间含父 ID 与序号、瞬时标记、计数器、跨线程异步活动、总内存/线程/栈深/元数据/异步上限与分类 `DropReason` 计数），并同步将 `ProfilerRuntime/Runtime.cpp` 的 `std::mutex + std::set<Token>` 异步活动表升级为预分配有界定长槽表，确保经真实 `IRuntime` 完整调用链的同步与异步热路径均零堆分配、无全局阻塞锁；通过多线程无 `FrameMark` 压力测试与反复装卸测试（实证卸载后 `GetModuleHandleW == nullptr`）。
- [ ] 1.3 [US1] 在 `Editor/Main.cpp` 与 `Player/Main.cpp` 中于依赖 `IRuntime` 的模块之前注册 `ProfilerRuntime` 并绑定 `caprof::Bind(runtime)`；在 `Player/Main.cpp` 接入可选 `--profile-out <path.capf>`（配合 `PKG-03` `development` 包携带 `Profiler_Builtin.dll` 离线采集，无 DLL 时显式报错拒绝）。

## 2. Versioned `CAPF` v1.0 Format, Reproducible CLI & Self-Contained HTML

- [ ] 2.1 [US2] 实现 `CAPF` v1.0 二进制写出（在非采集业务线程执行）与纯 Python 标准库解析/严格校验器（`Tools/profiler_cli.py`：`validate` / `summary` / `html`），覆盖未知主版本、截断、篡改段长、悬空引用、无损 64 位 ID 与大整数纳秒时间戳。
- [ ] 2.2 [P] [US2] 实现 `Tools/profiler_cli.py summary` 聚合统计（次数、包含耗时、扣直接子区间并集的自身耗时、P50/P95/P99、并行工作总量与墙钟跨度分离、异步活动单列、缺失不补零、`--strict` 拒有损）并编写手算确定性单测 `Tools/test_profiler_cli.py`（零裸 `assert`，`-O -B` 安全）。
- [ ] 2.3 [P] [US3] 实现 `Tools/profiler_cli.py html` 自包含离线时间线（零外链、无源码/Markdown 跳转、XSS 严格转义、BigInt/整数相对纳秒差值、线程与名称过滤、缩放、调用树、计数曲线与损失告警），并编写混合 C++/C#、特殊字符与 `> 2^53` 大时间戳自动化校验测试。

## 3. Optional Thin Editor Control Surface (`Scripting.Editor.dll`)

- [ ] 3.1 [US3] 新增窄 `CA_BIND()` 接口 `Interface/ScriptHost/header/ScriptHost/IProfilerControl.h`（4 个业务方法：`IsAvailable` / `StartCapture` / `StopCapture` / `StatusJson`）：登记至 `Tools/CodeGen/binding_inputs.py`、`Tools/CodeGen/check_bindable_audit.py`、`bindable-audit.md` 与 `CSharpHost` `kBindingPolicies`（`requiresInstance = true`），在 `CodeGen` 中归类为编辑器绑定（仅进入 `Scripting.Editor.dll`，零进入 `Scripting.Managed.dll`），按顺序执行 `python build.py --config Debug --update-ids` 与 `python build.py --config Debug --update-methods`（追加 1 ID、4 业务方法及生成器标准物理槽，既有 604 槽全量不变）。
- [ ] 3.2 [US3] 在 `Editor/Main.cpp` 实现并登记 `IProfilerControl`（`StopCapture` 仅关准入并入队停采请求，待 `OnFrame`/`ScriptHost->Tick` 退出后在宿主主循环帧外执行 `Drain` → 封存落盘 → 导出 HTML → 卸载 `Profiler_Builtin.dll`，彻底避免 `Editor.OnFrame` 作用域自锁）；在 `Scripting/Editor/ImGuiEditorShell.cs` 新增轻量「性能采集」入口（开始/停止录制、状态与丢失计数、一键打开 HTML；模块缺席时优雅置灰提示），将新增全部中文补入 `IMGUIContext/IMGUIContext.cpp` `kEditorUiExtraGlyphs` 并接入 `Tools/check_project_manager.py` 静态覆盖；同步更新 `Tools/stage_engine_sdk.py` 与 `PKG-03` `development` 导出对 `Profiler_Builtin.dll` 的可选携带验证。

## 4. Verification, P0 Cost Regression & Dual Gates

- [ ] 4.1 [US1-3] 验证相同 C++ 与 C# 业务插桩可在 `off` / `Profiler_Builtin` / `Profiler_Tracy`（如启用）间切换，运行 `Tools/check_managed_profiler.py` 与 `Tools/check_profiler_cost.py` 确认停采零回归，验证 `development` 导出包带 `Profiler_Builtin.dll` 运行 `--profile-out` 产出有效 `.capf` + HTML 而 `release` 导出包 0 个 `Profiler_Builtin.dll`。
- [ ] 4.2 [US1-3] 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`（验证 `BUILD SUCCESSFUL` 与 `check_bindings.py` 0 问题），运行全量静默门禁（`ProfilerTests`、`CoreTests`、`GameInputTests`、`test_profiler_cli.py`、`check_interface_encapsulation.py` 双配置、`check_project_manager.py`、`check_standalone_player.py`、`check_external_project.py`、`check_editor_launcher.py` 双配置）与真桌面 `--interactive` 双门禁，整理证据后归档。
