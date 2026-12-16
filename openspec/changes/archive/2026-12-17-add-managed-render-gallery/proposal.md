## Why

现有示例分散在原生回归、历史脚本探针和多趟绘制里。读者需要从一条 DrawCall 开始，逐步看到顶点、纹理和材质参数怎样进入 GPUGraph，并能直接看到 C# 工程的真实结果。

## What Changes

- US1 新增独立的 RenderGallery 工程，三个例子共用游戏入口与视口协议，纹理和材质使用生成的强类型参数。
- US2 按需选择例子，默认离屏输出 PNG，显式请求时走窗口预览。验证两后端绘制、缩放和重复运行，网页给出启动方法和真实截图。

## Non-goals

不新增默认演示窗口，不改变正常引擎启动、现有测试套件或图形 API，不引入编辑器插件和外部图片依赖。

## Capabilities

### New Capabilities

- `managed-render-gallery` — 用可独立启动的 C# 工程展示三角形、纹理与材质，并在两后端离屏验证。

### Modified Capabilities

无。

## Impact

R1 计划在香港时间 07:30 前完成。涉及Samples、渲染夹具、GPUBackendTester、按需启动工具和独立网页。
