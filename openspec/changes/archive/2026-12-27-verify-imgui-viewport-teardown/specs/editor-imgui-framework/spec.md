## ADDED Requirements

### Requirement: IMGUIContext 在未初始化、部分初始化、重复清理与多视口场景下安全归还视口池

`IMGUIContext::Initialize` 与 `IMGUIContext::Release` MUST 保证未初始化调用、部分初始化失败后清理、连续重复调用 `Release()`，以及存在主/次多平台视口时直接关停，均安全解绑回调、关闭视口窗口并将 `IMGUIViewportContext` 池完全清空（零泄漏、零空指针崩溃）。

#### Scenario: 未初始化、部分初始化失败与重复 Release 安全幂等
- **WHEN** 在 `Initialize` 之前调用 `Release()`、以无效主窗口触发初始化失败后再调用 `Release()`，或在正常关闭后再次重复调用 `Release()`
- **THEN** 全部调用安全返回不崩溃，`IMGUIContext::IsViewportPoolEmpty()` 为真，窗口回调不残留悬空指针

#### Scenario: 含独立次级平台视口时直接 Release 清空全部视口与窗口
- **WHEN** 在 Vulkan 或 D3D12 下启动 ImGui 多视口并产生至少一个独立次级平台视口（`Viewports.Size >= 2`）后调用 `IMGUIContext::Release()`
- **THEN** 主视口与次级视口均被销毁且对应 `IMGUIViewportContext` 全部归还（`IsViewportPoolEmpty() == true`），OS 窗口计数恢复至初始基线，无断言或崩溃
