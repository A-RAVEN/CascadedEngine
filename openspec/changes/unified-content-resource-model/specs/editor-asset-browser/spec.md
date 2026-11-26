## MODIFIED Requirements

### Requirement: 资产浏览器必须是底部通栏独立 dock 浏览资源根下的 ② 阶段文件

编辑器 MUST 有**底部通栏独立资产浏览器 dock**（独立 WebView2 控制器 + 独立页面；三分区壳不变；**dock 高 MUST 可配 `CASCADED_EDITOR_DOCK_HEIGHT` 保留；MUST NOT 提供编辑/删除/重命名/导入 保留**）。浏览改**源文件文件夹树**（Unity Project 式）：**枚举根改内容根 CAResources**（不再 CAAssets），源文件按目录派生可展开树、文件叶子。**未知扩展名 MUST 落 file 种类（保留现有行为，不静默丢）**；.hdr/.fbx/.hlsl/.hslang/.txt 均显示。**产物按 kind 隐藏**（shader-library/script/texture/mesh 不进树），不按扩展名白名单丢弃。条目仍极简 path+kind（path 相对 CAResources）。刷新/空根空态/门面失败显式 E_ASSET_ROOT 保留。

#### Scenario: 文件夹树派生与产物按 kind 隐藏

- **WHEN** 内容根预置功能文件夹（Foo.cs/Foo.slang/Foo.png）+ 产物（shLib/.tex）+ 未知 Notes.txt，list-assets 渲染
- **THEN** MUST 显示文件夹树（源文件叶子 + Notes.txt kind=file）；MUST NOT 显示 shLib/.tex 产物条目；未知扩展名 MUST NOT 静默消失

#### Scenario: 源条目与真实源文件逐条一致

- **WHEN** 内容根预置已知源文件，list-assets
- **THEN** 源条目 MUST 与真实源文件逐条一致（path/kind）；path MUST 相对 CAResources

#### Scenario: 刷新可见新增

- **WHEN** 首次 list-assets 后向内容根新增一个源文件，再发 list-assets
- **THEN** 第二次 MUST 含新增源条目；条目数 MUST +1

#### Scenario: 空根显示空态

- **WHEN** 内容根存在但无文件，list-assets
- **THEN** MUST 空数组（ok=true）；前端空态文案，MUST NOT 报错