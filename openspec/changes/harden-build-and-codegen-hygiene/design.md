## Context

当前 `build.py` 与 `Tools/CodeGen/check_hash_sources.py` 存在三处影响日常与无人值守构建可靠性的已知工具欠账（`docs/backlog.md`）：

1. **`build_bindings()` 孤儿产物堆积**：删除旧接口或夹具后，构建目录 `out/build/<preset>/codegen/bindings/` 里残留的旧 `.Bindings.cpp` / `.Bindings.cs` / `.Bindings.h` 不会被自动清除，后续 `check_bindings.py` 扫目录时会将其误认为活跃绑定文件导致假报错。
2. **`codegen()` 全量重跑竞态**：当 `CodeGen.exe` 工具重编或执行 `--codegen-all` 时，所有 80 条清单并发解析；同一模块内多个头文件会互相 `#include "<SiblingType>.codegen.h"`（例如 `VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h` 包含 `VulkanShaderFileInfo.codegen.h`、`VulkanCBufferBindingInfo.codegen.h` 等）。如果旧产物缺失、或某条失败清理了占位、或 Windows 下并发打开正在原子改名的文件出现短暂分享冲突，会导致首轮全量跑失败（退出码 6），第二轮才成功。
3. **`check_hash_sources.py` 4 处误报**：当前仓库运行 `python -B Tools/CodeGen/check_hash_sources.py` 返回退出码 1，报告 4 个并非缺失哈希来源的误报：
   - `id`（实际源码为 `std::thread::id`，正则只捕获了最后一段 `id`）；
   - `MarkerId`（实际源码为 `using MarkerId = uint32_t;` 等标量别名，但 `ALIAS_SOURCE_HINT` 只认 `HashObj|TypedVKHashVal|NameHash|PathHash`，未识别指向标量的 `using` 别名）；
   - `VkImage`（第三方 Vulkan 非分发句柄，与已豁免的 `VmaAllocation` 同类）；
   - `remove_cvref_t`（`std::remove_cvref_t<T>` 标准库类型特征，出现在 `Test/CoreTests/GeneratedHashTest.cpp`）。

## Goals / Non-Goals

**Goals:**
- `build.py` 绑定发布目录与期望产物集合严格同步：任何不再属于当前 `CODEGEN_BINDINGS` / `CODEGEN_REGISTRIES` 的孤儿生成文件在构建发布阶段自动清理并打印清理清单。
- `build.py` 的 `codegen()` 在冷启动（清空 `codegen/`）或强制 `--codegen-all` 下一次通过 `BUILD SUCCESSFUL`（先确保全部占位就位、处理并发写盘/依赖头解析并避免前一条失败误删他人仍需的占位）。
- `Tools/CodeGen/check_hash_sources.py` 经通用规则消除上述 4 处误报后，在当前仓库返回 `exit=0`；同时提供 `--self-test` 独立证明真实缺失哈希来源的结构体与被注释掉的 `CA_HASH_BY_BYTES` 均以 `exit=1` 精确报错。

**Non-Goals:**
- 不改变任何 C++/C# 生产绑定产物的内容或锁文件。
- 不隐藏 `hash_source_exceptions.txt` 中显式登记的既有例外（`PipelineStateDesc`）。

## Decisions

### 1. `build_bindings()` 精确期望集与孤儿文件清理
- 在 `build.py` 中汇总本次 `CODEGEN_BINDINGS`（全部期望产出的 `.Bindings.h/.cpp/.cs` 等后缀文件）与 `CODEGEN_REGISTRIES` 生成的精确文件名集合（含缓存/元数据文件白名单，如 `bindings.stamp.json`）。
- 仅在本次所有绑定生成均成功、准备发布时，扫描 `out/build/<preset>/codegen/bindings/` 根目录下的生成产物文件，删除不在期望集合中的陈旧 `.h`/`.cpp`/`.cs` 孤儿文件并打印逐条日志；同时在独立单元测试或临时目录演练中验证：预先放入伪造孤儿 `IBindOrphan99.Bindings.cpp` → 运行清理/发布后孤儿被删、真实产物完好、`check_bindings.py` 通过。

### 2. `codegen()` 冷启动与全量重跑确定性加固
- 在 `codegen()` 第一遍（`plan` 构建阶段）**不仅**为 `plan` 中本轮要跑的条目补占位，而是对 `CODEGEN_ANNOTATED` 全部条目检查缺失产物并统一补齐占位，确保任意一条在第二遍解析时其同目录依赖头均已存在磁盘。
- 在第二遍（并发执行 `CodeGen.exe`）中：检查是否存在“同一头文件同时作为多个条目输入、且写往同一目录”导致的 `CreateFile` / `rename` 短暂共享冲突或占位读取时机问题；对依赖同批生成物导致的 `exit 6`（`file not found` 且缺失文件名属于本批 `CODEGEN_ANNOTATED` 产物）执行确定性第二轮补跑（或在并发写盘前先序列化无冲突占位 + 单轮重试），确保 `--codegen-all` 一次成功而非要求人工重跑两次。

### 3. `check_hash_sources.py` 通用规则修复与 `--self-test`
- **保留完整限定前缀识别标准库类型**：对 `std::thread::id`、`std::remove_cvref_t`（以及常见 `std::decay_t` / `std::underlying_type_t` / `std::string` / `std::string_view`）在剔除前缀前先检查是否为已知 `std::` 内置类型或模板元函数。
- **通用标量 `using` 别名推导**：扩展 `ALIAS_SOURCE_HINT`（或增加标量别名集合），若源码中存在 `using Foo = uint32_t;` / `using Foo = uint64_t;` / `using Foo = int32_t;` 等指向 `SCALARS` 集合的 `using` 定义，自动将 `Foo` 归为「内置档」（自然覆盖 `MarkerId` 等所有标量强类型别名，不硬编码 `MarkerId`）。
- **第三方句柄集合补充**：`THIRD_PARTY_HANDLES` 补充 `VkImage`、`VkBuffer`、`VkImageView`、`VkSampler`、`VkPipeline` 等 Vulkan C 句柄（或在 `*Includes.h` 扫描之外识别 `Vk[A-Z]\w*` 原生句柄约定，同时保留对结构体如 `vk::PushConstantRange` 的严格检查，确保把 `CA_HASH_BY_BYTES(::vk::PushConstantRange)` 注释掉时脚本依然变红！）。
- **`--self-test` 负控**：在临时目录构造：① 干净样本（含 `std::thread::id`、标量 `using MyId = uint32_t;`、`std::remove_cvref_t<T>`）→ 必过；② 未知自定义结构体 `HashObj<MyUnknownStruct>` → 必报红 `exit=1`；③ 含 `VulkanIncludes.h` 中被注释掉的 `// CA_HASH_BY_BYTES(::vk::PushConstantRange)` + `HashObj<vk::PushConstantRange>` → 必报红 `exit=1`。

## Risks / Trade-offs

- **孤儿清理误删非绑定文件** → 仅限扫描 `codegen/bindings/` 目录且仅匹配受控扩展名（`.h`, `.cpp`, `.cs`, `.json` 除外或显式白名单保留 stamp 文件），绝不递归删除源码目录或非构建目录。
- **`check_hash_sources.py` 规则放宽过度导致漏检真实结构体** → 严格区分 `Vk*` C 句柄（仅限显式句柄白名单，不含 `vk::*` C++ 结构体）与自定义 `struct`，通过 `--self-test` 固化 `MyUnknownStruct` 与 `vk::PushConstantRange` 反例，避免静默漏检。
