# 双后端空图回归实测（2026-12-05）

通过公共 ExecuteGraph 入口，父进程使用 subprocess.run(timeout=...) 限时。修前计时从进程启动开始，下面的用例日志确认两个进程均已进入空图调用。

| 后端 | 修前用例最后标记 | 父进程超时 | 修后用例耗时 | 原有回归 |
|---|---|---:|---:|---:|
| vulkan | `[empty-graph] before empty submit` | 35 s | 98 ms | 22/22 |
| d3d12 | `[empty-graph] before empty submit` | 20 s | 42 ms | 22/22 |


在临时验证构建中，分别跳过纯上传提交或纯呈现提交，并绕开修前会挂起的空图调用。两后端的 JSON 报告摘录如下。最终构建已移除注入点。

- vulkan / upload，退出码 1，`TestEmptyGPUGraph: transfer-only upload mismatch`。
- vulkan / finalize，退出码 1，`TestEmptyGPUGraph: finalize-only present did not fulfill capture`。
- d3d12 / upload，退出码 1，`TestEmptyGPUGraph: transfer-only upload mismatch`。
- d3d12 / finalize，退出码 1，`TestEmptyGPUGraph: finalize-only present did not fulfill capture`。

首次运行呈现对照时，Vulkan 校验报告交换链图像缺少 TRANSFER_SRC（VUID-vkCmdCopyImageToBuffer-srcImage-00186）。修正后按实际申请的 usage 报告后台缓冲捕获能力。最终用例使用已有顶点输入三角形着色器，其 Vulkan 用例校验日志为 0 字节。

最终构建 `python build.py --config Debug` 输出 `BUILD SUCCESSFUL`，退出码 0。新用例两后端各 1/1，同机两组 `--headless 10` 的原有用例名和结果均与上批 22 条记录逐项一致，CoreTests 退出码 0、26 项 PASSED。运行命令见 [测试规范](../../../../../docs/testing.md)。
