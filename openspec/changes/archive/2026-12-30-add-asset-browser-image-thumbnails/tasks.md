# Tasks — ED-08 (`add-asset-browser-image-thumbnails`)

## 1. 红态基线验证
- [x] 1.1 确认当前 `EditorService` HTTP 服务无 `/api/thumb` 端点，资产浏览器对 `.png` / `.tex` 仅显示静态内联 SVG 图标，无法预览真实贴图内容。

## 2. 受限只读缩略图编码与 HTTP 端点
- [x] 2.1 新增 `Scripting/Managed/Editor/AssetThumbnails.cs`：实现严格双根路径沙箱校验（拒绝 `..`、绝对路径、符号链接、受限目录、非图像后缀与超大文件）、`.png`/`.jpg`/`.jpeg`/`.bmp` 直出、`CATX` `.tex` 解码 + 最长边 ≤ 128px 等比下采样 + 纯 C# PNG 编码、有界 64 项 LRU 缓存与 `ETag` / `304 Not Modified`。
- [x] 2.2 在 `Scripting/Managed/Editor/EditorService.cs` 接入 `GET`/`HEAD` `/api/thumb?path=...` 路由（仅读线程安全缓存的 `SourceRootCache`/`AssetRootCache` + 纯托管环境回退，零后台线程原生调用；非 `GET`/`HEAD` 返回 `405`；`304`/`HEAD` 不写响应体；`Uri.UnescapeDataString` 解析原始查询串防 `+` 被改为空格），并在 `Shutdown()` 清理缩略图缓存。

## 3. 前端懒加载缩略图与热重载联动
- [x] 3.1 在 `EditorWeb/src/assets.ts`（`renderFile` 与 `iconSvgFor` 补齐 `tex` 回退图标）与 `EditorWeb/assets.html`（内联 `<style>`，`.tile-icon` 相对定位与 `.tile-thumb` 绝对定位 `pointer-events: none` + `draggable=false` 防干扰拖放）接入懒加载 `img.tile-thumb`、先绑 `onload`/`onerror` 再赋 `src` + 同步缓存命中检查、加载失败优雅回退既有 SVG 图标，以及 `assets-changed` / 手动刷新递增 `thumbRevision`，保持既有 DOM 契约 100% 不变。

## 4. 单元、前端构建、双配置与双门禁验收
- [x] 4.1 在 `Test/GameInputTests/` 新增 `AssetThumbnailTests.cs` 并接入 `Program.cs`：覆盖合法 `.png`/`.jpg` 直出、256×128 `CATX` `.tex` 等比下采样至 `128×64` PNG 并校验像素与魔数、ETag `304` 命中、改盘后 ETag 变化、路径穿越（`../`）、非图像后缀（`.cs`/`.scene`）、受限目录（`obj/`）与损坏 `.tex` 的拒绝返回码。
- [x] 4.2 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`（含 `EditorWeb` `tsc --noEmit && vite build`），确认零编译错误且 `CA_BIND` 绑定指纹零新增变动。
- [x] 4.3 运行全量双门禁验收：`GameInputTests`、`CoreTests`（双配置）、`check_interface_encapsulation.py`（双配置 0 违规）、`check_assets.py`、`check_external_project.py`（双配置，顺带验证运行中编辑器 `/api/thumb` 返回合法 200 PNG & 304 & 4xx 负控）、`check_editor_launcher.py`（双配置静默 + 双后端真桌面 `--interactive` 含截图目检）与 `check_project_manager.py`（双配置静默）。
- [x] 4.4 记录 `evidence/verification.md`，同步 `docs/ROADMAP.md` 与 `docs/testing.md`，归档合并规范并独立提交。
