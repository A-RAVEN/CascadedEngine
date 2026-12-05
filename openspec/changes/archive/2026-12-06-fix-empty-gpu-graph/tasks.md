## 1. 建立原生回归用例

- [x] 1.1 [US1] 注册 `TestEmptyGPUGraph`。通过公共原生接口提交有效空图，记录调用前后标记，再在同一实例绘制已知颜色并断言读回像素。对 Vulkan、D3D12 分别用父进程超时控制执行 `GPUBackendTester.exe --backend <backend> --test TestEmptyGPUGraph --headless 1`，保存修前退出状态、超时位置与日志。对后端逐个记录实测表现。
- [x] 1.2 [US2] 加入纯上传图和零 stage、含 finalize 工作的对照。在两个后端核对上传像素，以及 finalize 的可观测效果；临时跳过相应工作时确认断言失败。

## 2. 修复后端执行

- [x] 2.1 [P] [US1] 修正 Vulkan 普通提交入口与依赖对遍历边界，验证限时用例返回且后续绘制输出正确。
- [x] 2.2 [P] [US1] 修正 D3D12 的对应路径，保留窗口清理，验证同一限时用例与后续绘制输出。
- [x] 2.3 [US2] 两后端复跑上传与 finalize 对照，确认空操作只覆盖 stage 与 finalize 均为空的图。

## 3. 回归与文档

- [x] 3.1 [US1] 在 `docs/testing.md` 登记用例、限时运行方法与两后端实测结果。更新相应欠账状态及路线图进度。
- [x] 3.2 [US1] 前台运行项目构建入口 `python build.py --config Debug`，若失败则修复至 `BUILD SUCCESSFUL`；用这次构建的产物复跑双后端新用例、原有双后端 `--headless 10` 回归和 CoreTests，记录退出码与用例结果。

## 实施记录

两后端修前挂起和修后回归均已实测。纯呈现对照暴露了 Vulkan 交换链创建时漏申请读回用途，一并修复。[红绿对照与最终回归](evidence/results.md)
