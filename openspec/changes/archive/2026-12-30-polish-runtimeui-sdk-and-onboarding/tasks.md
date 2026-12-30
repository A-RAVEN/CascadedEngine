# Tasks — SDK-01 (`polish-runtimeui-sdk-and-onboarding`)

## 1. 红态基线实测
- [x] 1.1 基于当前 `HEAD` 组装临时只读 SDK 并用 `cascaded_project.py new --template 2d --packages RuntimeUI` 新建外部工程，实测确认当前 SDK 缺少 `sdk/packages/RuntimeUI/resources/Shaders/RuntimeUi.slang` 与 `sdk/docs/`，记录不拷仓内 Shader 时 `RenderOverlay` 输出的 `frame.Diagnostic`（`RuntimeUI shader 'Shaders/RuntimeUi' is not mounted.`）。

## 2. 默认着色器单一真相源、SDK 资源/文档分发与工程脚手架
- [x] 2.1 新增 `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang` 作为包内唯一真相源，并确保与 `Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang` 逐字节一致。
- [x] 2.2 更新 `Tools/stage_engine_sdk.py`：打包可选包 `Resources/` 至 `sdk/packages/<pkg>/resources/`、新增 `sdk/docs/` 分发（`SDK-Quickstart.md`、`project-rendering.md`、`RuntimeUI.md`，不含未分发的 `Ecs.md`），并在 `audit_sdk()` 强制校验上述必检项。
- [x] 2.3 更新 `Tools/cascaded_project.py`：`new` 子命令在显式选择可选包（如 `RuntimeUI`）时，用 `shutil.copy2` 原样复制对应包的 `resources/` 到新工程 `CAResources/`（不经模板占位替换、不覆盖已有文件、未选包零污染、绝不对自绘 HUD 或内存文档新增拦截）。

## 3. 统一渲染与 RuntimeUI 一页式文档
- [x] 3.1 更新 `docs/project-rendering.md`：以 `RegisterGraph` 为推荐主路径，清晰说明 `frame.Graph`/`frame.Color`/`frame.Device` 与宿主自动提交契约，单列旧 `Register` + 手动 `SubmitGraph` 的适用边界，并消除拷入 `sdk/docs/` 后失效的仓内相对链接。
- [x] 3.2 扩充 `Packages/RuntimeUI/README.md` 为完整一页式外部 SDK 快速上手 + RCSS 速查（新建工程、默认 Shader、`RegisterGraph` 完整最小中文按钮+滑块 HUD 骨架、中文字体、`FeedViewportNavigation` 与 `IsPointerOverInteractive`/`ModalOpen`/`BlocksGameplayInput` 语义辨析、离屏 `RenderToTarget` 及单渲染器每帧一次录制约束、释放顺序与五类常见诊断排查）；新增 `docs/sdk-quickstart.md` 并在根 `README.md` 补齐 `RuntimeUI` 与 Engine SDK 导航入口。

## 4. `RuntimeUiGpuRenderer` 离屏目标重载
- [x] 4.1 在 `Packages/RuntimeUI/RuntimeUiGpuRenderer.cs` 新增公开 `RenderToTarget(ViewportFrame, RuntimeUiContext, ImageHandle, uint, uint, bool clearTransparent = true)`（校验 `targetColor` 非空、让 `RenderOverlay` 复用其核心实现、按 `targetWidth × targetHeight` 投影/裁剪并处理空帧透明清屏）；在 `Test/RuntimeUI/RuntimeUiPackageTests` 校验 `RuntimeUi.slang` 字节一致，并在 `Test/RuntimeUI/RuntimeUiGpuFixture` 独立帧补充 Vulkan/D3D12 双后端离屏目标渲染与空帧透明清屏测试。

## 5. 纯只读 SDK 外部工程双后端端到端验收与归档
- [x] 5.1 在 `Tools/check_external_project.py` 新增 `[7e/10]` 外部只读 SDK RuntimeUI 端到端场景（零引擎测试钩子，双后端各 3 次独立 `CascadedPlayer.exe` 调用）：新建 `UiProbe --template 2d --packages RuntimeUI`，验证自动落位默认 Shader 与未选包对照零污染；① `--headless 3 --screenshot` 验首帧 2D 场景与中文 HUD 像素及零 `frame.Diagnostic`；② `--headless 9 --screenshot` 经 `UiProbe` 自身 `ViewportNavigation` 驱动 `FeedViewportNavigation` 验滑块拖动回写、`BlocksGameplayInput` 玩法隔离、重置点击与 `RuntimeUiContext`/`RuntimeUiGpuRenderer` 销毁重建单次触发；③ `--width 960 --height 540 --headless 6 --screenshot` 验真实视口 Resize 与再交互；全程保持只读 SDK 零写入。
- [x] 5.2 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`，确认零编译错误且 `CA_BIND` 绑定指纹零变动，重编 `Packages/RuntimeUI`、`Samples/PhysicsSandbox3D` 与 `Test/RuntimeUI/build_gpu_fixture.py`。
- [x] 5.3 运行全量验收：`Test/RuntimeUI/RuntimeUiPackageTests`、`RuntimeUiNativeTests`、`GPUBackendTester`（RuntimeUI 双后端用例）、`GameInputTests`、`CoreTests`（双配置）、`check_interface_encapsulation.py`（双配置 0 违规）、`check_assets.py`、`check_external_project.py`（双配置）、`check_standalone_player.py` 与 `check_editor_launcher.py`（双配置静默 + 双后端真桌面 `--interactive` 含截图目检）。
- [x] 5.4 记录 `evidence/verification.md`，同步 `docs/ROADMAP.md` 与 `docs/testing.md`，合并规范归档并独立提交。
