## Context

`VulkanRenderBackendNew/private/GPUGraph/VulkanGraphExecutor.cpp` 和 `D3D12RenderBackend/private/GPUGraph/GPUGraphExecutor.cpp` 都通过 `prevPass < passDeps.size() - 1` 枚举依赖对。stage 和 finalize 均为空时，零项减一按无符号数回绕。Vulkan 有挂起记录；D3D12 的运行表现留给修复前的限时用例记录。

## Goals / Non-Goals

普通原生提交接受一张有效的空图，允许调用者在同一后端实例上继续工作。调用者若预期某帧一定有绘制，仍可自行报告缺帧；例如 ImGui 用例的 `E_IMGUI_EMPTY_FRAME` 仍有诊断价值。计时入口在缺少可计时 pass 时有独立的错误语义。

## Decisions

1. 选择正常返回。普通提交接口返回 void，零工作量对应空操作；把诊断放在明确要求有画面的调用者一侧。空图的定义取自已有结构。`Interface/RenderInterface/header/GPUGraph.h` 中 `m_ImageUsages.empty() && m_PresentBackBuffers.empty()` 是 finalize 为空的条件，还须同时满足 stage 列表为空。
2. 在普通提交取得帧上下文前识别空图，保留入口已有的窗口清理等独立维护工作。两个执行器都改用零项安全的依赖对遍历边界，从根源消除减一下溢。仅在批处理函数内提前返回仍会进入外层帧获取与提交流程，需要额外证明零批次时的同步语义。
3. 通过公共接口测试。在独立测试进程中先标记即将提交空图，再调用后端；父进程设超时并记录最后一个标记。正常返回后，用同一后端提交有已知颜色的离屏绘制并读回像素，可同时发现挂起和误跳过后续工作的回归。

## Risks / Trade-offs

- 空图判断过宽会吞掉只有上传或 finalize 的图。用纯传输图写入可识别的数据，用零 stage 的 finalize 图观察实际资源状态或呈现结果。后者的断言要在跳过 finalize 时确实失败。
- 启动慢也会撞进程超时。记录初始化、提交前、返回后和后续读回四个位置，按最后到达的位置定位。超时仅作为测试护栏。
- C# 在函数表调用前已有空图拒绝约定。测试直接走原生后端，保留现有托管用例。
