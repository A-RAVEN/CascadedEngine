## Why

`docs/backlog.md` 顶部待办区（除外部上游 `WebView2Feedback#20` 阻塞项外）长期留存 4 条可落地的工具链与测试器小账（另末尾附 1 条 `--report` 中文路径缺陷）：
1. `Tools/CodeGen/check_hash_sources.py` 扫不到 `castl::vector<X>` 元素、`custom_hash_trait` 体内的 `hasher.hash(obj.<member>)` 成员类型以及宏/别名间接层，导致注释掉 `CA_HASH_BY_BYTES(::vk::PushConstantRange)` 时脚本仍误报 0；
2. `D3D12RenderBackend/private/GPUObjects/PipelineStatesObject.{h,cpp}` 仅含全仓零调用点的死代码 `PipelineStatesDic` / `PipelineStateDesc`，被迫占据 `Tools/CodeGen/hash_source_exceptions.txt` 唯一例外条目并持续触发 MSVC `C4244` 告警；
3. `.claude/workflows/scripts/` 下 15 个历史一次性 JS 脚本留存 22 处指向已归档（现已不存在）的 `openspec/changes/...` 悬空固定路径（另 `decompose-codegen-proposals.js` 含 1 处失效 glob 提示）；
4. `Test/GPUBackendTester/Main.cpp` 的 `WriteReadbackPNG` 在非 headless 交互模式下不确保 `test_output/` 存在且忽略 `stbi_write_png` 返回值导致静默丢图，同时 `--report` 使用窄字符 `std::ofstream` 打开路径导致中文/UTF-8 路径静默不落盘。

一次性清空这些积压小账，可让 `docs/backlog.md` 归零所有仓内待修项、让 `hash_source_exceptions.txt` 真正清零、并消除静默失败盲区。

## What Changes

- **增强哈希来源盘点脚本 `Tools/CodeGen/check_hash_sources.py`**：
  - 扩展扫描规则覆盖三类盲区：① 哈希链路涉及的容器元素类型（`castl::vector<X>` / `std::vector<X>` 等）；② 手写 `custom_hash_trait` 体中 `hasher.hash(obj.<member>)` 所引用的真实成员字段类型；③ 宏展开包装与 `using`/`typedef` 别名传递；
  - 强化实测负控：注释掉 `VulkanRenderBackendNew/private/Utils/VulkanIncludes.h` 中 `CA_HASH_BY_BYTES(::vk::PushConstantRange)` 后，脚本必须非零退出并点名 `vk::PushConstantRange`（而非继续报 0）；同步扩充 `--self-test` 覆盖全部三类新增路径与反例，并同步更新 `Tools/CodeGen/README.md`。
- **移除零调用点死代码 `PipelineStatesObject.{h,cpp}` 并清空例外清单**：
  - 删除无任何调用方的 `D3D12RenderBackend/private/GPUObjects/PipelineStatesObject.h` 与 `.cpp`（将其中 `ColorAttachmentsBlendStates` 的 `static_assert` 迁移至活路径 `D3D12RenderBackend/private/GPUGraph/GPUPipelineInstance.cpp`，确保编译期哈希特化护栏零削弱）；
  - 清空 `Tools/CodeGen/hash_source_exceptions.txt` 中的 `PipelineStateDesc` 条目（保持文件头说明，例外数归零）；
  - 通过 delta spec 同步 `openspec/specs/pipeline-depth-clamp/spec.md`，确认 `GPUPipelineInstance` 为 D3D12 唯一管线构建路径。
- **清理 `.claude/workflows/scripts/` 悬空历史脚本**：
  - 删除 `docs/backlog.md` 清单中的 15 个含已归档悬空固定 `openspec/changes/...` 路径的一次性旧 workflow 脚本（保留无悬空固定路径的 `design-csharp-scripting-framework.js` 与 `decompose-codegen-proposals.js`，并修正/移除后者提示文本中的失效 `0000-*` glob），确保目录内全部剩余脚本引用的每个 `openspec/changes/...` 路径经 `Test-Path` 100% 为真（0 悬空）。
- **加固 `Test/GPUBackendTester/Main.cpp` 写图与 UTF-8 `--report` 诊断**：
  - `WriteReadbackPNG` 写盘前确保 `test_output/` 目录存在（提前定义/重构 `createDirectoryIfNeeded` 返回 `bool` 或直接用 `std::filesystem::create_directories`，使交互模式在无 `test_output/` 时同样正常出图），检查 `stbi_write_png` 返回值并在返回 0 时向 `stderr` 明确打印失败路径且返回 `false`；同步更新交互提示语不再声称“依赖目录已存在”；
  - 复用仓库既有 `Editor/CascadedUtf8.manifest` 嵌入 `Test/GPUBackendTester/CMakeLists.txt`（使 Windows `main(argc, argv)` 活动代码页为 UTF-8），再按 UTF-8 转为宽字符 `std::filesystem::path` 打开 `--report <path>` 输出文件（必要时创建父目录），打开或写入失败时向 `stderr` 显式报错并返回非零，消除中文路径静默丢报告问题。
- **同步 `docs/backlog.md`**：将上述全部已清账条目移入 `# 已解决记录`，使 `# 待办` 仅余上游外部阻塞 `WebView2Feedback#20`。

## Non-goals

- 不改动 `WebView2Feedback#20` 外部上游阻塞项；
- 不改变任何引擎公开 C++ 接口或 `Tools/CodeGen/interface-ids.lock` / `binding-methods.lock`；
- 不修改 D3D12 活路径 `GPUPipelineInstance` 的运行时行为或着色器/渲染语义；
- 不把 `check_hash_sources.py` 改造成依赖完整 libclang AST 的重型编译工具（保持纯 Python 秒级静态扫描与零外部依赖，同时精准覆盖三类目标写法并经真实负控验证）。

## Capabilities

### New Capabilities
- `tooling-and-tester-backlog-hygiene`: 哈希来源静态扫描三类盲区补齐、`hash_source_exceptions.txt` 清零、历史 workflow 脚本悬空路径清零，以及 `GPUBackendTester` 写图与 UTF-8 报告落盘显式失败诊断。

### Modified Capabilities
- `pipeline-depth-clamp`: 随零调用点死代码 `PipelineStatesObject.{h,cpp}` 移除，更新 D3D12 管线构建路径表述，明确 `GPUPipelineInstance` 为唯一活路径且保持 `DepthClipEnable = !enableDepthClamp` 契约不变。

## Impact

- **CodeGen 工具与文档**：`Tools/CodeGen/check_hash_sources.py`、`Tools/CodeGen/hash_source_exceptions.txt`、`Tools/CodeGen/README.md`。
- **D3D12 死代码清理**：删除 `D3D12RenderBackend/private/GPUObjects/PipelineStatesObject.{h,cpp}`；`D3D12RenderBackend/private/GPUGraph/GPUPipelineInstance.cpp` 迁入 `ColorAttachmentsBlendStates` 编译期 `static_assert`。
- **历史脚本清理**：删除 `.claude/workflows/scripts/` 下 15 个含悬空固定 `openspec/changes/...` 引用的旧一次性脚本，并修正 `decompose-codegen-proposals.js` 的失效 glob 提示。
- **GPU 测试器与待办文档**：`Test/GPUBackendTester/CMakeLists.txt`（嵌入 `Editor/CascadedUtf8.manifest`）、`Test/GPUBackendTester/Main.cpp`、`docs/backlog.md`。
- **100% 文件面正交**：与 `RENDER-02`（`Packages/Rendering` + `Scripting/Managed/Editor`）无任何文件重叠，天然可并行开发。
