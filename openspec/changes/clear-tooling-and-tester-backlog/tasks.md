## 1. 基线复核与红态验证

- [x] 1.1 复现并记录 5 项待清账红态基线：
  - 临时注释 `VulkanIncludes.h` 中 `CA_HASH_BY_BYTES(::vk::PushConstantRange)` 时 `check_hash_sources.py` 当前误报 0；
  - `Tools/CodeGen/hash_source_exceptions.txt` 当前含 `PipelineStateDesc` 1 条例外；
  - `.claude/workflows/scripts/` 当前存在 15 个脚本 / 22 处悬空固定 `openspec/changes/...` 路径（另 `decompose-codegen-proposals.js` 含 1 处失效 glob 提示）；
  - `Test/GPUBackendTester/Main.cpp` 删 `test_output/` 后非 headless 写图与中文路径 `--report` 存在静默失败。

## 2. 扩展 `Tools/CodeGen/check_hash_sources.py` 扫描覆盖面

- [x] 2.1 在 `Tools/CodeGen/check_hash_sources.py` 实现结构体成员类型预采集、`using`/`typedef`/宏间接层解析与 `custom_hash_trait<Owner>` 内 `hasher.hash(obj.<member>)` 成员类型回溯，并递归展开哈希链路上的容器元素类型（`castl::vector<X>`、`std::vector<X>`、`castl::array<X, N>`、`std::array<X, N>` 等）。
- [x] 2.2 收紧 `*Includes.h` 判定规则仅认真实非注释声明（`CA_HASH_BY_BYTES(...)` / `custom_hash_trait<...>` / 泛化特化），防止普通类型提及造成漏检；核查当前仓库全部新发现项并保证 0 误报、0 漏检。
- [x] 2.3 扩充 `--self-test` 覆盖容器元素、`hasher.hash(obj.member)` 与宏/别名三类正反例，同步更新 `Tools/CodeGen/README.md` 第十一节说明。

## 3. 移除死代码 `PipelineStatesObject` 并清空例外清单

- [x] 3.1 删除零调用点死代码 `D3D12RenderBackend/private/GPUObjects/PipelineStatesObject.h` 与 `D3D12RenderBackend/private/GPUObjects/PipelineStatesObject.cpp`。
- [x] 3.2 将 `ColorAttachmentsBlendStates` 的编译期 `static_assert` 迁入活路径 `D3D12RenderBackend/private/GPUGraph/GPUPipelineInstance.cpp`，确保哈希特化编译期护栏零削弱。
- [x] 3.3 清空 `Tools/CodeGen/hash_source_exceptions.txt` 中的 `PipelineStateDesc` 条目（保留注释说明，全仓例外数归零）。

## 4. 清理 `.claude/workflows/scripts/` 悬空历史脚本

- [x] 4.1 删除 `.claude/workflows/scripts/` 下与 `docs/backlog.md` 一致的 15 个含已归档悬空固定 `openspec/changes/...` 路径的一次性旧脚本，保留 `design-csharp-scripting-framework.js` 与 `decompose-codegen-proposals.js` 并修正/移除后者提示中的失效 `0000-*` glob。
- [x] 4.2 扫描剩余脚本引用的每一条 `openspec/changes/...` 路径并逐条确认 `Test-Path` 为真（0 缺失）。

## 5. 加固 `Test/GPUBackendTester` 写图与 UTF-8 `--report`

- [x] 5.1 修改 `Test/GPUBackendTester/Main.cpp` 的 `WriteReadbackPNG`：提前定义/重构 `createDirectoryIfNeeded` 返回 `bool`（使用 `std::filesystem::create_directories` + `is_directory`）确保写图前 `test_output/` 存在；检查 `stbi_write_png` 返回值并在返回 `0` 时向 `stderr` 明确打印测试名与路径且返回 `false`；同步更新非 headless `--capture` 提示语。
- [x] 5.2 在 `Test/GPUBackendTester/CMakeLists.txt` 嵌入仓库既有 `Editor/CascadedUtf8.manifest`（确保 Windows `argv` 活动代码页为 UTF-8），并修复 `Main.cpp` 的 `--report <path>` 按 UTF-8 转宽字符 `std::filesystem::path`（必要时创建父目录）打开文件，打开或写盘失败时向 `stderr` 明确报错并返回非零退出码。

## 6. 全量验证与 `docs/backlog.md` 清账

- [x] 6.1 运行 `check_hash_sources.py --self-test`、`check_hash_sources.py`（0 未知、0 例外），并执行真实负控（临时注释 `CA_HASH_BY_BYTES(::vk::PushConstantRange)` 确认返回 `1` 并点名 `vk::PushConstantRange`，随后恢复复测返回 `0`）。
- [x] 6.2 执行 `python build.py --config Debug` 与 `--config RelWithDebInfo`（均 `BUILD SUCCESSFUL` 且无 `PipelineStatesObject.cpp` C4244 告警）、`python -B Tools/check_interface_encapsulation.py`（双配置 0 违例）。
- [x] 6.3 实测 `GPUBackendTester.exe`：在不含既有 `test_output/` 的干净临时工作目录交互跑 `TestReadback --capture 0` 验证自动建目录并写出 PNG（不破坏仓库既有 `test_output/` 产物）；用含中文路径的 `--report` 运行 headless 测试验证 UTF-8 JSON 正常落盘，并验证不可写路径负控报错非零；复跑 Vulkan & D3D12 双后端测试全绿。
- [x] 6.4 更新 `docs/backlog.md`，将上述已解决条目移入 `# 已解决记录`（使 `# 待办` 仅余外部阻塞 `WebView2Feedback#20`），并留存轻量验证证据。
