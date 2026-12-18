## Why

**P0 紧急修复。** 当前 CEF 面板把浏览器专用类型和测试逻辑引入 RenderInterface，两个后端用专用提交路径复制纹理并直接改写图的依赖记录。该实现违反接口封装规范，即使画面和性能测试通过，也不能作为后续接入范例。

## What Changes

- [US1] **BREAKING** 删除原生 `ICefFrameSink`、专用 Provider、后端友元、浏览器门控与测试探针。保留托管面板和现有渲染 API 的使用方式。
- [US2] 为 GPUGraph 的传输阶段增加通用的外部纹理复制能力。由图执行器负责资源依赖、原生互操作、提交、完成与回收。第一种受支持的来源为 Windows 的 D3D11 共享纹理 NT 句柄。
- [US3] 将 CEF 回调、格式解释、目标复用、帧发布与错误报告限定在 CefWebView。测试设施单独负责条纹比对与故障构造。
- [US4] 增加静态依赖检查、无浏览器的双后端图测试和故障反例。原有像素、输入、同步、性能和关停判据全部保留。

## Non-goals

不更换 CEF，不重写整个渲染图或编辑器，不开放裸 GPU 设备给上层，不扩大到视频解码、多平面、跨显卡或其他平台。移除引擎侧辅助 D3D11 设备不作为放行条件，保留经过验证的描述查询直到有等价的元数据校验方案。

## Capabilities

### New Capabilities

- `external-texture-transfer` 规定外部纹理的来源描述、借用期限、能力探测和跨后端契约。

### Modified Capabilities

- `gpu-graph-execution` 要求外部纹理复制通过正常的图传输阶段执行。
- `gpu-graph-synchronization` 规定借用源归还、目标依赖与部分提交失败时的完成证明。
- `cef-webview` 规定浏览器适配和测试的边界，保留已有帧交付契约。

## Impact

涉及 RenderInterface、GPUGraph、两套图执行器、CefWebView、GPUBackendTester、测试工具、构建登记和网页手册。删除的接口仅供原生模块使用，所有关联模块同步构建。以 `2543e5c` 的正式面板验收和受控尺寸实验为对照，禁止以回退到快照、CPU 搬运或全设备等待换取通过。
