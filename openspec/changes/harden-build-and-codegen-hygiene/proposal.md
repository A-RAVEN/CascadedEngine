## Why

`docs/backlog.md` 长期挂着三项相互关联、均可确定性红绿验证的构建与 CodeGen 工具硬账：
1. **孤儿绑定产物残留**：`build.py` 的 `build_bindings()` 只写不删，输入面删除或接口移除后旧的 `*.Bindings.cpp/.cs` 残留在 `out/build/<preset>/codegen/bindings/` 中，会被 `check_bindings.py` 当成真实接口报错或引发陈旧文件污染。
2. **CodeGen 工具重编后首次全量跑不稳定**：`Tools/CodeGen/CodeGenMain.cpp` 改动触发工具重编、全量重跑 80 条清单时，若存在同模块跨头包含（如 `ShaderLibrary.h` 包含同目录其他生成物 `VulkanShaderFileInfo.codegen.h`）且冷启动/并发替换发生竞态或占位未在解析前准备齐全，首轮构建会以退出码 6 失败，需手工跑第二次才通过。
3. **`check_hash_sources.py` 在基线仓库常年报红**：脚本将 `std::thread::id`（前缀被剥离为 `id`）、标量别名 `MarkerId`（`using MarkerId = uint32_t`）、Vulkan C 句柄 `VkImage` 与标准库类型特征 `std::remove_cvref_t` 误判为「来源不明的键类型」，导致全仓执行 `python -B Tools/CodeGen/check_hash_sources.py` 始终以退出码 1 失败，失去作为自动化回归守卫的价值。

## What Changes

- **构建期孤儿绑定产物自动清理**：在 `build.py` 的绑定发布流程中，计算当前 `CODEGEN_BINDINGS` + `CODEGEN_REGISTRIES` 期望产出的精确文件集合，并在发布时自动清理构建目录 `codegen/bindings/` 下不属于本次期望集合的旧孤儿产物（保留目录与锁文件核对机制，并补充可复现的孤儿文件清理测试）。
- **CodeGen 全量重跑确定性修复**：审计并加固 `build.py` 的 `codegen()` 冷启动占位与多条目并发写盘路径（包括原子替换写入、先全量建齐占位再并发执行、跨条目同目录生成物顺序/重试保护），验证清空 `codegen/` 或强制 `--codegen-all` 一次构建即 `BUILD SUCCESSFUL`。
- **修复 `Tools/CodeGen/check_hash_sources.py` 误报并补充 `--self-test` 负控**：按通用语言规则识别标量 `using` 别名（如 `uint32_t`）、`std::thread::id` 与标准类型特征（`std::remove_cvref_t` 等）以及 `Vk*` 第三方句柄，绝不硬编码豁免用户结构体；增加 `--self-test` 验证真实未声明结构体（及注释掉既有 `CA_HASH_BY_BYTES` 声明）仍必以退出码 1 拒绝，使当前全仓执行 `check_hash_sources.py` 恢复 0 违规退出码 0。

## Non-goals

- 不改动 `CodeGen.exe` 的 C++ 发射格式或既有 53 接口的 C# 绑定 ABI。
- 不修改 `Tools/CodeGen/hash_source_exceptions.txt` 中关于死代码 `PipelineStateDesc` 的既有显式例外记录（仅修复 4 处扫描误报并保证真实欠账继续可见）。
- 不改动 `Tools/CodeGen/binding-methods.lock` 或 `interface-ids.lock`。

## Capabilities

### New Capabilities
（无）

### Modified Capabilities
- `codegen-framework`: 补齐构建期孤儿绑定产物自动清理、全量重跑确定性与 `check_hash_sources.py` 无误报守卫及负控自测要求。

## Impact

- `build.py`（`codegen()`、`build_bindings()`）
- `Tools/CodeGen/check_hash_sources.py`（新增 `--self-test` 及通用误报修复）
- 新增轻量化自测脚本或 `Tools/CodeGen/check_hash_sources.py --self-test` + `build.py` 孤儿清理验证
- `openspec/specs/codegen-framework/spec.md`、`docs/testing.md`、`docs/backlog.md`、`docs/ROADMAP.md`
