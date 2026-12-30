# asset-browser-image-thumbnails Specification

## Purpose

定义资产浏览器真实图像缩略图（`.png`/`.jpg`/`.jpeg`/`.bmp`/`.tex`）的本机受限 HTTP 端点契约、安全沙箱边界、ETag 缓存、懒加载失败回退与热重载联动刷新规则。

## ADDED Requirements

### Requirement: 严格沙箱隔离的图像与 .tex 缩略图服务

`EditorService` MUST 在既有本机 HTTP 服务上提供只读端点 `GET /api/thumb?path=<rel>`，仅支持 `.png`、`.jpg`/`.jpeg`、`.bmp`（直出原图，大小上限 16 MiB）与引擎 `CATX` `.tex`（解码并等比下采样至最长边 ≤ 128px 后编码为合法 PNG）；MUST 拒绝路径穿越（`..`）、绝对路径、符号链接、受限目录与非白名单扩展名（如 `.cs`/`.scene`/`.json`），对损坏 `.tex` 返回 `4xx` 而不抛未捕获异常，并支持基于 `(path, mtime, length)` 的 `ETag` 与 `304 Not Modified`。

#### Scenario: 合法 PNG 与 CATX .tex 返回可解码 PNG 且支持 ETag 304
- **WHEN** 向 `AssetThumbnails` / `/api/thumb` 分别请求合法的 `CAResources/Textures/Icon.png` 与 `CAAssets/Textures/Tile.tex`（例如 256×128 RGBA8 `CATX`），随后携带返回的 `ETag` 再次请求
- **THEN** `.png` MUST 返回 `200` 与 `image/png` 原字节；`.tex` MUST 返回 `200` 与 `image/png` 合法 PNG（解码后尺寸等比缩放为 `128×64`）；带匹配 `If-None-Match` 的二次请求 MUST 返回 `304` 且零响应体

#### Scenario: 拒绝越界路径、非图像后缀、符号链接与损坏 .tex
- **WHEN** 分别请求 `../secret.png`、`Game/Logic.cs`、`obj/Hack.png`、以及字节截断的 `Textures/Broken.tex`
- **THEN** 路径穿越与非法后缀 MUST 返回 `400`/`403`/`415` 拒绝读取磁盘任意非图像文件；损坏 `.tex` MUST 返回 `422` 而不崩溃 HTTP 服务

### Requirement: 资产浏览器懒加载缩略图、优雅回退与热重载缓存更新

`EditorWeb` 资产浏览器 MUST 在网格与列表视图卡片中对 `.png`/`.jpg`/`.jpeg`/`.bmp`/`.tex` 条目懒加载 `/api/thumb?path=...&v=<thumbRevision>` 预览图，并在图片加载失败或非图像资产上自动回退至既有内联 SVG 图标（零破图图标）；收到 `assets-changed` 或手动刷新时 MUST 递增 `thumbRevision` 使修改后的贴图缩略图即时刷新，且 MUST 100% 保持既有 DOM 节点结构与交互契约。

#### Scenario: 资产浏览器渲染图像缩略图并在外部改图后刷新版本
- **WHEN** 在运行中的编辑器打开含 `.png` 与 `.tex` 资产的工程，资产浏览器渲染文件卡片，随后外部修改 `.png` 触发 `ASSET-07` 重导入与 `assets-changed` 广播
- **THEN** `.png` 与 `.tex` 卡片 MUST 包含指向 `/api/thumb` 的 `img.tile-thumb` 且加载后显示真实像素（非破图），`assets-changed` 后 `v` 版本参数 MUST 递增刷新，且既有无头资产浏览器测试套件零修改通过
