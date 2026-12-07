## MODIFIED Requirements

### Requirement: agent 截图必须 C++ 侧镜像捕获编码且遮挡自证

门控 `CASCADED_EDITOR_AGENT=1` 时，`ui-screenshot{target}` MUST 全程 C++ 侧完成（绑定面无 Readback，不扩绑定）：ImGui 绘制数据经既有 `Draw(GPUGraph*, ImageHandle captureTarget)` 镜像入口额外提交 captureRT（无请求帧 MUST NOT 执行，零常态开销）→ C++ Readback → WIC 编码 PNG → 落盘 `<工作区>\tmp\agent-shots\`，响应回 `{path, width, height}`；`target=window` 全帧、`target=panel:<窗口名>` 按窗矩形裁剪（±1px，取整同 waitForSizeNear 先例）。最小化时 MUST 回显式错误码 `E_AGENT_MINIMIZED`（MUST NOT 回空图/旧图）。门控关 MUST 回 `E_AGENT_DISABLED`。**内容自证判据**：被遮挡状态截图解码后 SceneView 区采样 MUST 匹配已打开的夹具场景，在指定的网格面内与轮廓外分别命中预期实体色和背景色、资产面板区页头 MUST 非纯色——不依赖前台参考图。

#### Scenario: 遮挡态内容自证

- **WHEN** 打开验收场景且编辑器被其它窗口完全遮挡时 `ui-screenshot{target:"window"}`
- **THEN** PNG 解码采样：SceneView 区命中已知网格及背景的预期颜色、资产面板区非纯色；**红态：`selftest=wrong-src`（捕获喂错纹理）→ 特征采样不符判红；门控关 → `E_AGENT_DISABLED`；最小化 → `E_AGENT_MINIMIZED`**

#### Scenario: panel 裁剪

- **WHEN** `ui-screenshot{target:"panel:资产浏览器"}`
- **THEN** PNG 尺寸 == 该窗矩形（±1px），内容为该面板区域
