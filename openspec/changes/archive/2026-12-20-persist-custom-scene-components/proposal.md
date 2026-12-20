## Why

当前 Entity 只为几种固定数据保留位置。工程需要将生成的组件值和实体 UUID 一起保存，同时允许没有相关包的编辑器保留原始数据。

## What Changes

- 扩展 SceneCodec 和 SceneAsset，让工程能按类型读写实体组件值，保留旧版格式和未知数据。
- 覆盖独立文档、试玩副本、脚本版本切换与候选回滚。

## Non-goals

不迁移内建字段，不把 ECS 世界或物理句柄写进文件，不做组件面板、Prefab 或通用版本迁移。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `csharp-scene` — 带组件的场景格式、值访问、快照隔离与版本兼容。

## Impact

3D-03。依赖 generate-scene-component-codecs。涉及 Scene、SceneCodec、SceneAsset、EditorSceneDocument 和脚本版本切换。**BREAKING** 旧编辑器无法读取含扩展组件的 v4 文件，无组件文件仍按既有规则写出。
