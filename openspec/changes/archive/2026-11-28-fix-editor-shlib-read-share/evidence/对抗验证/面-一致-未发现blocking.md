# 面-一致-未发现 blocking

## 审查对象

`openspec/changes/fix-editor-shlib-read-share/` 的 `proposal.md`、`design.md`、`tasks.md`、`specs/editor-code-source-display/spec.md`，对照生效规范 `openspec/specs/editor-code-source-display/spec.md`、`openspec/specs/editor-asset-browser/spec.md` 与相关代码。

## 本面结论

本面共 4 条 claim，全部为 `misleading`，没有 `blocking`：

| 编号 | 主张 | 严重度 |
|---|---|---|
| `一致-001` | proposal 的根因句（`GetOrLoadResource<ShaderLibrary>` 持有）与它自己引用的 `AssetDatabase.cs:68-70`（写批流缓存持文件）互相矛盾；design/spec 重复了错误归因 | misleading |
| `一致-002` | 增量逐字保留「path=相对工程根」，实现/测试却是「相对内容根」；本 change 没有顺手改基准（逐字比对成立、3 个 Scenario 全保留），但没声明这是既存冲突 | misleading |
| `一致-003` | 新 Scenario 把「改回 `FileShare.Read` 时 MUST 红」的测试变异指令写进行为场景；定义 tester 红态的生效需求（第 56 行）没有同步 | misleading |
| `一致-004` | 新增「读 shLib 字节 MUST 用 `FileShare.ReadWrite`」没有点名主语，与同一条需求的「提供者纯投影」有歧义 | misleading |

## 已核对、但由其他面提出的问题（本面不重复立项）

- `tasks.md:6` / `design.md:18` 点名的 `EditorService.cs:1994` 行号本身存在，但 1994 是 `ServeStatic` 读编辑器前端静态页（`index.html` / `assets.html` / `spike.html`），不是「读 .cs 源文件」；这一事实错误由 `主张-存在-001.json`、`主张-溯源-002.json`、`主张-影响-003.json` 覆盖，本面不再重复。
- `design.md:11` / `tasks.md:7` 在 C++ 文件 `Main.cpp` 里写 C# 的 `FileStream`/`FileShare`，`Main.cpp` 里这些符号 0 命中；由 `主张-存在-003.json` 覆盖，本面不再重复。
- 持锁的是 Vulkan 还是 D3D12、以及「锁 Vulkan 时跳过该 shLib 仍产 7 条」的测试盲区；由 `主张-影响-002.json`（blocking）覆盖，本面不再重复。
- `FileShare.ReadWrite` 只解决打开、不解决数据一致性（写批可能在读的同时写）；由 `主张-影响-004.json`、`主张-溯源-003.json` 覆盖，本面不再重复。

## 为什么这 4 条不判 blocking

- `一致-001`：归因错误会让后来人查错代码，但修法（读端 `FileShare.ReadWrite`）与测试（合成写锁）仍然成立；根因的实质由其他面以 blocking/更重级别提出。
- `一致-002`：冲突是既存的（统一内容模型提交 6b841df 只改了 csharp 源那条），本 change 按「只加读共享模式 clause」处理是正确的；不改基准不阻塞本 change 的修复与验收。
- `一致-003`：tasks 1.2 已经要求实现侧加持锁红态，规范层缺的是 tester 需求的同步；不阻塞实现，但归档后会留下测试契约缺口。
- `一致-004`：现有代码已经是「主线程读、提供者纯投影」；需要的是把规范主语写死，不阻塞当前实现。

## 重要：本文件不代表变更整体无 blocking

本面只审「工件一致性」。变更整体另有 blocking 主张由其他攻击面提出，至少包括：

- `evidence/对抗验证/主张-影响-002.json`（`severity: blocking`）：tasks 1.2 与 spec 场景只说「持锁临时 shLib」，没有点名锁哪一个；夹具里 Vulkan 的源路径是 D3D12 的子集，若锁的是 Vulkan，一个「读到 IOException 就吞掉、跳过这个 shLib」的实现产出的最终条目集仍是 7 条，新段照样绿；只有锁 D3D12（或两个都锁）时，跳过才会少掉 `Shaders/Shared`、条目数掉到 6，断言才红。

请父 agent 以全部面的 claim 汇总为准，不要用本文件判断「整个 change 没有 blocking」。
