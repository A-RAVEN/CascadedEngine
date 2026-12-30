# Proposal — ED-08 (`add-asset-browser-image-thumbnails`)

## Why

Unity 风格双栏资产浏览器（`ED-06`）已实现网格/列表视图与缩放滑块，但当前全部贴图资产（`.png`/`.jpg`/`.bmp`/`.tex`）都只显示通用内联 SVG 矢量图标，开发者在网格视图下无法直观辨认贴图内容；而且在 `ASSET-07` 自动重导入生效后，若外部修改了一张 `.png` 贴图，资产浏览器卡片也应当即时刷新展示最新预览图。

`EditorService` 已经自带本机回环 HTTP 服务（`http://localhost:<port>/`），只需新增一个严格沙箱隔离的只读缩略图端点（直出标准图像并将 `CATX` `.tex` 转码为 PNG），再在 `EditorWeb/src/assets.ts` 中懒加载渲染并保留失败自动回退 SVG，即可零 C++ 改动、零破坏既有 DOM/协议契约地补齐真实贴图缩略图预览。

## What Changes

1. **受限只读缩略图 HTTP 端点（`EditorService.cs` + `AssetThumbnails.cs`）**：
   - 在 `EditorService` 本机 HTTP 服务新增 `GET /api/thumb?path=<rel>&v=<gen>`（仅允许 `GET`/`HEAD`）：
     - 严格路径校验：复用 `AuthoringPath` / 双根归属校验，拒绝 `..`、绝对路径、符号链接、受限目录（`obj`/`bin`/`.cascaded`）与越界访问（返回 `400`/`403`/`404`）；
     - 支持两类图像资产：
       - `CAResources/` 原生图像：`.png`（`image/png`）、`.jpg`/`.jpeg`（`image/jpeg`）、`.bmp`（`image/bmp`），文件大小上限 `16 MiB`；
       - `CAAssets/` 引擎贴图产物：`.tex`（解析 `CATX` 头与 RGBA8 像素，经纯 C# `ZLibStream` + CRC32 编码为标准 PNG 并下采样至最长边 ≤ `128px`，保持像素比例）；
     - 基于 `(fullPath, lastWriteTimeUtc, length)` 返回 `ETag` 并支持 `If-None-Match` 返回 `304 Not Modified`，带有限 LRU 内存缓存（最多 64 项、单张 ≤ 256 KiB）防止高频滚动重复解码。
2. **资产浏览器懒加载缩略图与自动热刷新（`EditorWeb/src/assets.ts` + `EditorWeb/assets.html`）**：
   - 在网格卡片与列表行的图标容器 `.tile-icon` 内，对 `.png`/`.jpg`/`.jpeg`/`.bmp`/`.tex` 条目按需渲染 `<img class="tile-thumb" loading="lazy" decoding="async" alt="" src="/api/thumb?path=...&v=...">`；
   - 保留原有内联 SVG 作为默认兜底（图片加载中或损坏返回 `4xx/5xx` 时通过 `onerror` 隐藏 `<img>` 并无缝显示原 SVG 图标，不显示破图符号）；
   - 当收到 `ASSET-07` / `EditorService` 广播的 `assets-changed`（或用户点击「刷新」）时递增本地 `thumbRevision` 缓存破坏版本号 `v`，确保外部修改 `.png` 或重导入 `.tex` 后卡片缩略图即时更新；
   - 100% 保留既有 `.tree-file[data-path][data-kind]`、`.tree-dir > details[data-path] > summary` 等全部 DOM 与交互契约（`12/12` 无头编辑器套件与既有 E2E 零修改全绿）。

## Impact

- **零 C++ 绑定与协议破坏**：纯 C# 托管端 + `EditorWeb` 前端改动，不改动 `PROTOCOL.md` v1 WebSocket 消息格式，不增加第三方库依赖。
- **安全边界**：端点仅监听 `localhost` 且严格限定在当前工程的 `CAResources/` / `CAAssets/` 合法图像文件内，所有非法路径、非图像后缀与损坏文件均安全返回 `4xx` 而不泄漏文件信息或崩溃服务。
