## 1. 红态基线复现

- [ ] 1.1 [P] [US1] 在改动前运行 `python -B Tools/CodeGen/check_hash_sources.py` 记录 4 处误报红态基线；并在隔离目录/副本复现 `codegen/bindings/` 孤儿文件残留触发 `check_bindings.py` 失败与 `--codegen-all` 冷启动现状。

## 2. 构建链与工具修复

- [ ] 2.1 [US1] 在 `build.py` 的 `build_bindings()` 发布步骤实现精确期望产物集比对与孤儿文件清理（仅清理 `codegen/bindings/` 下陈旧 `.h/.cpp/.cs` 文件，保留 stamp 与当前产物），并补充可独立复跑的孤儿清理正反例验证。
- [ ] 2.2 [US1] 加固 `build.py` 的 `codegen()` 冷启动占位与依赖头顺序/重试保障，确保清空 `codegen/` 或 `--codegen-all` 单次执行全部通过。
- [ ] 2.3 [US1] 修复 `Tools/CodeGen/check_hash_sources.py` 的 4 类通用误报（`std::thread::id`、标量 `using` 别名、`std::remove_cvref_t` 等标准特征、Vulkan C 句柄）并实现 `--self-test`（覆盖干净样本、未知自定义结构体反例、注释掉 `CA_HASH_BY_BYTES` 反例）。

## 3. 验证、文档同步与编译验证

- [ ] 3.1 [US1] 运行 `python -B Tools/CodeGen/check_hash_sources.py`、`python -B Tools/CodeGen/check_hash_sources.py --self-test`、`python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`、孤儿清理演练及 `python build.py --codegen-all --no-configure --offline-fetch --with-tracy` 单次全量生成验收，并运行 `CoreTests.exe`。
- [ ] 3.2 [US1] 同步更新 `openspec/specs/codegen-framework/spec.md`、`docs/testing.md`、`docs/ROADMAP.md` 与 `docs/backlog.md`（移出已解决的三项工具/构建待办）。
- [ ] 3.3 [US1] 编译验证与修复：运行 `build.bat --offline-fetch --with-tracy --render-fixtures`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
