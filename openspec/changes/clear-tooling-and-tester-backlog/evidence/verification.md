# HYGIENE-01 (`clear-tooling-and-tester-backlog`) 验证证据

- **验证日期**：2027-01-01
- **接口/绑定锁**：`Tools/CodeGen/interface-ids.lock` 与 `Tools/CodeGen/binding-methods.lock` 零变更。

## 1. `Tools/CodeGen/check_hash_sources.py` 扩展扫描与实仓负控
- `python -B Tools/CodeGen/check_hash_sources.py --self-test` → 退出码 `0`：
  `[self-test] PASS (clean=0, unknown_struct=1, line_comment=1, block_comment=1, alias=1, container_elem=1, var_suffix=1, str_lit=1, direct_vec_multi_arg=1)`
  （复审修订已补齐：平衡 `<...>` 模板参数解析防止变量名后缀/`.GetHash()` 漏扫、剥离字符串字面量防止假 trait 声明、支持直接容器键 `HashObj<castl::vector<T>>`、支持多参 `hasher.hash(obj.a, obj.b)`、并将 `VKHashFunc<T>` 纳入直接入口而将幽灵包装 `TypedVKHashVal<T>` 归位其 `custom_hash_trait`）。
- `python -B Tools/CodeGen/check_hash_sources.py` → 退出码 `0`：
  `扫描 487 个文件、命中 0 个来源不明的键类型`、`清单 78 个类型；键类型共 110 个`（**例外数 0**）。
- **实仓负控**（临时注释 `VulkanRenderBackendNew/private/Utils/VulkanIncludes.h:81` `CA_HASH_BY_BYTES(::vk::PushConstantRange)`）：
  - 行注释 `//` → 退出码 `1`，点名 `来源不明: vk::PushConstantRange（出现在 VulkanRenderBackendNew/private/PipelineStates/PipelineLayout.h）`；
  - 块注释 `/* ... */` → 退出码 `1`，点名 `来源不明: vk::PushConstantRange（出现在 VulkanRenderBackendNew/private/PipelineStates/PipelineLayout.h）`；
  - 恢复原字节后复测 → 退出码 `0`，`git diff -- VulkanRenderBackendNew/` 为空。

## 2. 死代码移除与 `.claude/workflows/scripts/` 清零
- 已删除 `D3D12RenderBackend/private/GPUObjects/PipelineStatesObject.{h,cpp}`，将 `ColorAttachmentsBlendStates` 编译期 `static_assert` 迁入 `GPUPipelineInstance.cpp`，`hash_source_exceptions.txt` 例外清零。
- 已删除 15 个含 22 处已归档悬空固定路径的一次性脚本，保留 9 个干净脚本（含修正失效 glob 提示的 `decompose-codegen-proposals.js`），逐条校验 `TOTAL_MISSING= 0`。

## 3. 双配置构建、封装守卫与 `GPUBackendTester` 实测
- `python build.py --config RelWithDebInfo` → `BUILD SUCCESSFUL`
- `python build.py --config Debug` → `BUILD SUCCESSFUL`
- `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` → `PASS: 0 interface encapsulation violations`
- `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug` → `PASS: 0 interface encapsulation violations`
- 双配置（`RelWithDebInfo` & `Debug`）在干净临时目录实测 `GPUBackendTester.exe`：
  - 非 headless 无预建 `test_output/` 跑 `TestReadback --capture 0`：`rc=0`，自动创建目录并写出 `test_output/readback_vulkan.png`（11,528 B）；
  - UTF-8 中文路径 `--report <tmp>/中文报告目录/测试结果.json`：`rc=0`，合法 JSON 落盘且 `status=pass`；
  - 不可写 `--report`（已存在目录）负控：`rc=1`，`stderr` 明确输出 `Error: failed to open --report output file`；
  - 不可写 `test_output`（同名常规文件阻塞）负控：`rc=1`，`stderr` 明确输出 `[capture] readback: failed to ensure output directory`；
  - D3D12 `TestReadback --headless 2 --capture 0` 与双后端 `TestTriangleWithConstantColor`：`rc=0` 全绿。
