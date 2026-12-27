## ADDED Requirements

### Requirement: 构建期自动清理孤儿绑定产物

`build.py` 的绑定发布流程 MUST 维护本次期望产出的精确文件集合，并在发布成功时自动清理构建目录 `codegen/bindings/` 中不属于当前清单的孤儿绑定产物，避免已删除接口残留文件干扰 `check_bindings.py` 或后续编译。

#### Scenario: 预置孤儿绑定文件被自动清理
- **WHEN** 在 `out/build/<preset>/codegen/bindings/` 中存在不属于当前 `CODEGEN_BINDINGS` / `CODEGEN_REGISTRIES` 的陈旧 `.Bindings.cpp` / `.Bindings.cs` 文件，并运行绑定发布流程
- **THEN** 孤儿文件被自动移除且打印清理记录，当前清单全部真实绑定文件完好，且 `check_bindings.py` 退出码为 0

### Requirement: CodeGen 全量重跑一次构建即成功

当触发 `python build.py --codegen-all` 或清空 `codegen/` 后冷启动构建时，`build.py` MUST 在单次构建内确定性完成全部反射/序列化/哈希头文件生成，不得因同目录生成物依赖顺序导致首轮以退出码 6 失败。

#### Scenario: 强制全量生成一次通过
- **WHEN** 执行 `python build.py --codegen-all`（或在清空 `out/build/<preset>/codegen/` 后执行构建）
- **THEN** 所有清单条目在单次构建内全部生成成功且 `BUILD SUCCESSFUL`，无需手工二次重跑

### Requirement: 哈希来源盘点脚本无误报且具备负控自检

`Tools/CodeGen/check_hash_sources.py` MUST 通过通用语言规则正确识别标量 `using` 别名、`std::thread::id`、标准类型特征（如 `std::remove_cvref_t`）及已知第三方句柄，在干净仓库上退出码为 0，同时对真实缺失显式哈希来源的用户或第三方结构体保持非零拒绝，并提供 `--self-test` 验证正反例。

#### Scenario: 干净仓库通过且反例必拒绝
- **WHEN** 在当前仓库运行 `python -B Tools/CodeGen/check_hash_sources.py` 与 `python -B Tools/CodeGen/check_hash_sources.py --self-test`
- **THEN** 仓库检查返回 0 个来源不明键类型（退出码 0），`--self-test` 中干净样本通过，注入未知结构体与注释掉 `CA_HASH_BY_BYTES` 的负控均非零拒绝
