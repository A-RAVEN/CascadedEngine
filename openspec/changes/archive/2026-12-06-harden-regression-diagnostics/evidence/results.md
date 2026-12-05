# 实施与验收记录（2026-12-06）

原生回调修前，真实 `TestReverseVoidCallback` 在 Vulkan 下退出 1，报告为 `Missing 1012/OnFrame/reverse-void sentinel on first call`。相同程序在修复生成器后继续验收。

运行器自检逐项覆盖失败/缺失/旧报告、stdout 和 stderr、应用及校验日志、跨流共享限额、同一用例的同步读回、超时子进程树和无关进程隔离。128 字节预算下，超限的四个来源分别实际保留 128 字节，混合来源保留 101 + 27 字节。

常规回归首次运行时，顶点语义字符串比较失败，原有单跑入口也得到 `E_CONSTCOLOR_STREAM`。静态 NameHash / PathHash 的字符存储补齐终止符，哈希输入仍是原来的字符数。

## 修后验证

| 验收项 | 结果 |
| --- | --- |
| `python build.py --config Debug` | 退出 0，BUILD SUCCESSFUL。重新生成绑定并构建原生、托管、编辑器前端。 |
| `CoreTests.exe` | 退出 0，26 项 PASSED，包含静态名称及路径与运行时构造值的比对。 |
| `TestReverseVoidCallback --headless 4` | Vulkan 1/1，D3D12 1/1。第一次调用抛出含 OnFrame 和原始消息的 1012，同实例与另一实例随后均执行成功。 |
| `python Tools/run_gpu_regression.py` | 退出 0。Vulkan、D3D12 各 22/22，各自含验证非注册线程错误 1005 的 TestCSharpResourceFactory。日志总量分别为 673895、185937 字节。 |
| `python Tools/check_gpu_regression.py` | 4 组全部通过，覆盖报告、进程树、分来源限额和跨来源限额。 |
| 真实 tester，`--log-bytes 128` | 入口退出 1。两后端均在启动时由 stderr 触发 log-limit，各自实际落盘 128 字节。 |
| 真实 tester，`--timeout 0.1` | 入口退出 1。两后端摘要均报告 timeout，阶段为 startup。 |

默认回归两份原始报告位于本机 `tmp/gpu-regression-0gkjyqh3/{vulkan,d3d12}/results.json`。回调修前和修后报告分别为 `tmp/diagnostics-red-vulkan.json` 和 `tmp/diagnostics-green-callback-{vulkan,d3d12}.json`。Vulkan 的 TestTriangleWithConstantColor 仍记录既有 shader DrawParameters 校验项 VUID-VkShaderModuleCreateInfo-pCode-08740，[此前验收](../../2026-10-10-harden-readback-carrier/tasks.md)已有同一用例和编号。
