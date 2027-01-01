# tooling-and-tester-backlog-hygiene Specification

## Purpose
定义仓库静态哈希来源守卫（`Tools/CodeGen/check_hash_sources.py`）、D3D12 死代码清理与零例外清零、`.claude/workflows/scripts/` 悬空路径治理以及 `Test/GPUBackendTester` 交互写图与 UTF-8 `--report` 诊断契约（`HYGIENE-01`，2027-01-01 归档）。

## Requirements

### Requirement: 哈希来源静态扫描覆盖容器元素、成员哈希与宏/别名间接层
`Tools/CodeGen/check_hash_sources.py` MUST 在静态扫描中除直接键写法外，额外覆盖以下三类哈希链路位置：
- 哈希链路上结构体成员或容器中的元素类型（至少涵盖 `castl::vector<X>`、`std::vector<X>`、`castl::array<X, N>`、`std::array<X, N>`）；
- 手写 `custom_hash_trait<Owner>` 体中 `hasher.hash(obj.<member>)` 所引用的真实成员字段类型（支持跨成员声明查表并递归展开容器元素）；
- `using` / `typedef` 别名与宏包装的间接类型传递；
- 扫描 `*Includes.h` 判定「内置档」时 MUST 仅认可有效的非注释声明（如 `CA_HASH_BY_BYTES(...)` / `custom_hash_trait<...>` / 泛化特化），不得因普通类型提及放行未声明类型；
- `--self-test` MUST 覆盖上述三类新增路径的正例与负控反例。

#### Scenario: 注释 `CA_HASH_BY_BYTES(::vk::PushConstantRange)` 时脚本非零退出并点名
- **WHEN** 注释掉 `VulkanRenderBackendNew/private/Utils/VulkanIncludes.h` 中的 `CA_HASH_BY_BYTES(::vk::PushConstantRange)` 并运行 `python Tools/CodeGen/check_hash_sources.py`
- **THEN** 脚本 MUST 返回非零退出码（`1`）并在输出中明确点名 `vk::PushConstantRange`（或 `PushConstantRange`）；恢复该行后脚本 MUST 返回 `0` 且例外数为 `0`

### Requirement: 清空哈希例外清单并移除零调用点死代码 `PipelineStatesObject`
- 仓库 MUST 删除全仓零调用点的死代码 `D3D12RenderBackend/private/GPUObjects/PipelineStatesObject.h` 与 `.cpp`，并将其中对 `ColorAttachmentsBlendStates` 生成哈希特化的编译期 `static_assert` 迁移至活路径 `D3D12RenderBackend/private/GPUGraph/GPUPipelineInstance.cpp`；
- `Tools/CodeGen/hash_source_exceptions.txt` MUST 不再包含 `PipelineStateDesc`（全仓例外条目数为 `0`），且 `Debug` 与 `RelWithDebInfo` 构建均通过。

#### Scenario: 例外清单清零且双配置构建全绿
- **WHEN** 运行 `python Tools/CodeGen/check_hash_sources.py` 与 `python build.py --config Debug`
- **THEN** `check_hash_sources.py` MUST 报告 `命中 0 个来源不明的键类型` 且无任何例外条目输出，`build.py --config Debug` MUST 构建成功

### Requirement: `.claude/workflows/scripts/` 零悬空归档路径
`.claude/workflows/scripts/` 目录内 MUST 不存在指向已不存在的 `openspec/changes/...` 悬空路径的旧一次性脚本（清理全部悬空历史脚本后，目录中剩余脚本引用的每一条 `openspec/changes/...` 路径经 `Test-Path` 均 MUST 为真）。

#### Scenario: 校验剩余 workflow 脚本无悬空路径
- **WHEN** 扫描 `.claude/workflows/scripts/` 中所有脚本引用的 `openspec/changes/...` 路径并逐条检查磁盘存在性
- **THEN** 缺失路径计数 MUST 为 `0`

### Requirement: `GPUBackendTester` 交互写图与 UTF-8 `--report` 显式失败诊断
- `Test/GPUBackendTester/Main.cpp` 的 `WriteReadbackPNG` MUST 在调用 `stbi_write_png` 前确保 `test_output/` 目录存在（覆盖非 headless 交互路径，正确接受目录已存在，目录创建失败时报错返回 `false`），并检查 `stbi_write_png` 返回值；若目录创建失败或 `stbi_write_png` 返回 `0`，MUST 向 `stderr` 输出包含测试名与目标路径的明确错误并返回 `false`，不得静默吞掉写盘失败；
- `Test/GPUBackendTester/CMakeLists.txt` MUST 嵌入仓库既有 `Editor/CascadedUtf8.manifest` 保证 Windows `main(argc, argv)` 以 UTF-8 接收命令行参数，`--report <path>` MUST 按 UTF-8 解码为宽字符文件系统路径（必要时创建父目录）打开 JSON 报告文件，确保中文/非 ASCII 路径正常落盘；若报告文件无法打开或写入失败，MUST 向 `stderr` 输出明确错误并返回非零退出码。

#### Scenario: 删目录后交互写图成功且中文路径报告正常落盘
- **WHEN** 删除 `test_output/` 后以非 headless 模式运行 `TestReadback --capture 0`，以及以含中文目录和文件名的 `--report` 路径运行 headless 测试
- **THEN** `TestReadback` MUST 自动重建 `test_output/` 并成功写出 PNG（若写盘失败则 stderr 明确报错且返回失败）；中文 `--report` 路径 MUST 成功写入合法 JSON 报告文件
