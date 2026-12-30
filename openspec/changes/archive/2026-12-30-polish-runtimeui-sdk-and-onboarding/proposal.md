# Proposal — SDK-01 (`polish-runtimeui-sdk-and-onboarding`)

## Why

根据外部团队基于发布版 Engine SDK 制作真实 Demo（`Stellar`）后的独立审查报告，外部开发者/外部 Agent 在仅持有只读 Engine SDK（无引擎源码仓库）接入可选包 `Packages/RuntimeUI` 时，存在四处真实落地缺口：

1. **默认着色器未随 SDK 分发**：`RuntimeUiGpuRenderer` 默认查找 `Shaders/RuntimeUi` 与 `uiParams`，但 `stage_engine_sdk.py` 仅分发托管/原生 DLL，全仓唯一的 `RuntimeUi.slang` 位于仓内 `Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang`。外部工程通过 `cascaded_project.py new --packages RuntimeUI` 新建后无法直接绘制，除非回到引擎源码仓复制文件。
2. **缺少一站式接入文档且 SDK 内无自带文档**：根 `README.md` 导航缺少 `RuntimeUI` 与 Engine SDK 入口，`Packages/RuntimeUI/README.md` 仅覆盖 RCSS 语法速查而缺少“新建工程 → `RegisterGraph` → 加载中文字体 → MVVM 绑定 → 转发输入 → 绘制 → 释放 → 排障”的端到端指南，且组装后的只读 SDK 内不包含任何说明文档。
3. **两篇渲染文档入口不一致**：`docs/project-rendering.md` 仍以旧式 `pipelines.Register(...)` + 手动 `SubmitGraph` 为例，而 `RuntimeUiGpuRenderer.RenderOverlay` 需要 `RegisterGraph` 回调才提供的 `frame.Graph` / `frame.Color` / `frame.Device`（且该模式下禁止手动提交）。
4. **外部工程验收缺端到端真画面与真交互验证**：`Tools/check_external_project.py` 当前仅核对 `TwoDMultiApp` 携带了 `Cascaded.RuntimeUI.dll` 与 `CascadedRuntimeUiNative.dll`，未验证仅凭只读 SDK 新建的 `RuntimeUI` 工程在 D3D12 与 Vulkan 独立 `CascadedPlayer.exe` 下真正渲染出中文按钮/滑块并完成输入回写与生命周期切换。
5. **离屏后处理合成扩展需求**：`RuntimeUiGpuRenderer.RenderOverlay` 当前固定写入 `frame.Color`，对于希望先将整层 UI 渲染至离屏纹理再进行投影/后处理合成的项目（如 `Stellar` 的全息投影 HUD），缺少直接写入指定 `ImageHandle` 目标的公开重载。

## What Changes

1. **默认 `RuntimeUi.slang` 单一真相源与 SDK / 脚手架分发**
   - 将默认着色器归位至 `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang` 作为包内单一真相源（与 `Samples/PhysicsSandbox3D` 保持一致）。
   - `Tools/stage_engine_sdk.py` 将 `Packages/RuntimeUI/Resources/` 打入 `<SDK>/sdk/packages/RuntimeUI/resources/`，并纳入 `audit_sdk()` 必检清单。
   - `Tools/cascaded_project.py new` 在用户显式勾选 `RuntimeUI` 时，自动将 `Shaders/RuntimeUi.slang` 复制到新工程 `CAResources/Shaders/RuntimeUi.slang`（不覆盖已有文件；未勾选 `RuntimeUI` 的工程零污染；不新增任何禁止自绘 HUD、内存文档或自定义 Shader 路径的硬性拦截）。
2. **一页式接入文档与 SDK 自包含 `sdk/docs/`**
   - 更新 `docs/project-rendering.md`：以 `RegisterGraph` 作为推荐主路径并清晰单列旧 `Register` + 手动 `SubmitGraph` 路径的适用边界与限制。
   - 扩充 `Packages/RuntimeUI/README.md`：补齐从 `cascaded_project.py new --packages RuntimeUI` 到 `CascadedPlayer.exe` 导出的一页式接入步骤（含中文字体、MVVM 浮点与动作绑定、`FeedViewportNavigation` 返回值与 `IsPointerOverInteractive`/`ModalOpen`/`BlocksGameplayInput` 语义辨析、资源释放、常见诊断排查）。
   - 更新根 `README.md` 导航，补齐 `RuntimeUI`、Engine SDK 及可选包文档入口。
   - `Tools/stage_engine_sdk.py` 组装 `<SDK>/sdk/docs/`（含 `SDK-Quickstart.md`、`project-rendering.md`、`RuntimeUI.md`），让只持有发布版 SDK 的外部开发者/Agent 离线即可查阅完整接入指南。
3. **`RuntimeUiGpuRenderer` 离屏目标重载（纯加法兼容）**
   - 保留 `RenderOverlay(ViewportFrame, RuntimeUiContext)` 签名与行为不变，新增 `RenderToTarget(ViewportFrame frame, RuntimeUiContext context, ImageHandle targetColor, uint targetWidth, uint targetHeight, bool clearTransparent = true)`，支持将 UI 渲染至项目自建离屏纹理以供后续后处理/投影合成。
4. **纯只读 SDK 外部工程双后端端到端真机验收**
   - 在 `Test/RuntimeUI/` 增加 `RenderToTarget` 离屏渲染与透明清屏双后端测试。
   - 在 `Tools/check_external_project.py` 扩展外部只读 SDK 端到端场景：仅使用发布版 SDK 新建 `--packages RuntimeUI` 工程，接入最小中文标题 + 滑块 + 重置按钮 HUD，构建并导出在 **Vulkan 与 D3D12 双后端**的 `CascadedPlayer.exe` 下验证首帧可见画面、滑块拖动与按钮重置回写、玩法输入隔离、视口 Resize 与会话重启，同时保留无 UI 对照工程零污染断言与只读 SDK 零写入断言。

## Non-Goals

- 不强制要求启用 `RuntimeUI` 的工程必须存在 `.rml` 文件或必须使用默认 `Shaders/RuntimeUi.slang`（自绘 HUD、内存 RML 文档、自定义 Shader 路径均继续完全合法，绝不新增误拦截）。
- 不改动任何 C++ `CA_BIND` 原生接口或 `binding-methods.lock`。
- 不在默认引擎构建中引入 `Packages/RuntimeUI` 耦合。
