## Why

引擎目前已完成图形双后端、独立编辑器启动器、Jolt 3D 物理沙盒、Godot 4 混合稳定资源身份（`3D-08`）与统一 `.scene` 嵌套子场景（`3D-09`），但运行时仍完全缺少音频子系统，沙盒与游戏项目处于“无声”状态。参考 `Packages/Jolt` 的可选包架构，新增独立可选包 `Packages/Audio`：仅借极轻量单头文件库 `miniaudio` 承担跨平台音频设备回调与基础解码，自研 C++ 无锁实时混音核、双载荷二进制音频产物（`CAAU` / `.aud`）导入链与 C# 玩法创作层（`SoundCue` / `audio.source` / `audio.listener`），在保持引擎默认构建与无音频/2D 工程零耦合的前提下补齐完整、可离线确定性测试的音效引擎能力。

## What Changes

- **独立可选包 `Packages/Audio`（零侵入默认构建）**：
  - 参照 `Packages/Jolt` 建立独立 `Packages/Audio/CMakeLists.txt` 与 `Packages/Audio/Cascaded.Audio.csproj`，编译产出 `CascadedAudioNative.dll` 与 `Cascaded.Audio.dll`，**不接入根 `CMakeLists.txt`、不修改任何引擎 C++ 核心接口与绑定产物**。
  - 通过与 `Packages/Jolt` 一致的 CMake `FetchContent`（离线缓存于 `out/audio/_deps/miniaudio-src`，不向 Git 入库大体积第三方源码）引入 MIT-0 / Public Domain 许可的 `miniaudio`（`0.11.21`，强制 `#define MA_NO_ENGINE` / `#define MA_NO_NODE_GRAPH`，仅用底层 `ma_device` 设备输出与 `ma_decoder` 解码，并直接复用其同仓 `extras/stb_vorbis.c` 支持 OGG）。
- **双载荷二进制音频产物格式 `CAAU`（`.aud`）与导入链**：
  - 参照 `PngTextureImporter`（`CATX`/`.tex`）与 `ObjMeshImporter`（`CAMH`/`.mesh`）的 `CAResources` 源文件 → `CAAssets` 二进制产物模型，新增音频导入器将 `.wav` / `.ogg` / `.mp3` / `.flac` 转为统一二进制头的 `.aud`（魔数 `CAAU`）产物：
    - **短音效（`Preload` 模式）**：导入期一次性解码并重采样至引擎统一混音采样率（默认 48 kHz，可选单声道折叠），运行时零解码、零重采样直接常驻内存；
    - **长音频（`Stream` 模式）**：导入期完成格式校验、精确帧数/采样率提取并原样封装压缩字节，运行时由独立后台 IO/解码线程经无锁环形缓冲边读边播，避免包体与内存膨胀；
  - 导入参数（`loadMode`、`forceMono`、`targetSampleRate`、`loopStartFrame`、`loopEndFrame`）可选存于 `3D-08` 旁路 `<file>.meta` 的 `"import"` 段，缺失 `.meta` 时按时长阈值自动回退默认策略（不擅自写盘）。
- **自研 C++ 无锁实时混音核（`Packages/Audio/native/`）**：
  - 严格遵守实时音频线程红线：音频回调内**零互斥锁、零堆分配/释放、零文件 IO/日志、开启 FTZ/DAZ 并钳制 NaN/Inf**；
  - 游戏线程 → 音频线程通过 **SPSC 无锁命令队列** 与 **原子双缓冲 3D/参数快照** 通信；后台流式解码线程 → 音频线程通过无锁环形缓冲供帧；
  - **固定容量预分配 Voice 池**（默认 64 槽位）：支持优先级抢占、**虚声道（Voice Virtualization，不混音只推进播放游标并可无缝恢复）**、Pitch 重采样、循环区间、以及毫秒级参数平滑斜坡（Ramp，杜绝音量/静音/暂停/位置突变咔哒爆音）；
  - **有向无环总线树与基础 DSP**：内置 `Master` ← `BGM` / `SFX` / `UI` / `Voice` 与辅助发送总线 `Reverb`；支持各总线音量/静音/独奏、双二阶滤波器（Biquad LowPass/HighPass）、轻量 Freeverb/Schroeder 混响 Send/Return、Mixer 快照平滑切换与侧链闪避（Ducking），以及 `Master` 软限幅器（Limiter）；
  - **3D 空间化与声学扩展挂点**：`Listener` + `Source` 位置/朝向、反比/对数/线性距离衰减、等功率立体声 Panning、外部可注入遮挡参数（项目侧可用 `Packages/Jolt` 射线结果驱动，**`Packages/Audio` 不依赖 `Packages/Jolt`**），并预留 HRTF / Steam Audio 空间化挂点；
  - **离线确定性渲染模式（`RenderOffline` / `NullDevice`）**：不依赖物理声卡直接驱动同一份混音核输出 `float32` 波形，支持无头 CI 逐样本验证能量、声像、衰减、限幅、去爆音、虚声道与流式断流保护。
- **C# 托管层与 `Samples/PhysicsSandbox3D` 接入**：
  - 参照 `Packages/Jolt/JoltRuntime.cs` 与 `JoltSceneWorld.cs` 提供安全句柄封装、`IDisposable` 与 `PlayLifetime` 自动清理；
  - 复用既有 `[AssetType]` + `[CreateAssetMenu]`（`partial class` 自动继承 `ResourceBase`）与 `[SceneComponent]`（`public struct`）提供 `SoundCueAsset`（`.cue`：变体随机防机枪效应、随机音高/音量抖动、冷却时间、最大并发实例数、目标总线、空间参数）、`AudioMixerSnapshotAsset`（`.mix`）、`audio.listener` 与 `audio.source`（强类型 `AssetRef<SoundCueAsset>`，天然享受 `3D-08` 稳定引用、Inspector 选择/拖放与 `3D-09` 子场景实例化复用）；
  - 在 `Samples/PhysicsSandbox3D` 工程侧构建脚本与玩法中可选接入 `Packages/Audio`（内置极小体积的程序化无版权 `.wav` 夹具：脚步、跳跃、箱体碰撞与环境音），覆盖编辑器 Play / Pause / Stop 试玩隔离与无声卡/无头自动化环境静默回退（不破坏 `Sandbox.scene` 既有实体 ID 与布局）。

## Non-goals

- 不把音频依赖接入引擎默认构建、根 `CMakeLists.txt`、`Scripting.Managed` 核心程序集或 `TwoPass2D`/`Empty` 样例。
- 不修改任何 C++ 引擎核心反向/正向接口（`IResource`、`IImGui`、`CRenderBackend` 等）及 `CodeGen` 绑定产物，不修改 `PROTOCOL.md` v1 协议。
- 本期不内置 Steam Audio / FMOD / Wwise 等重型第三方 SDK，也不引入受版权限制的外部音频素材（所有示例/测试音频由脚本程序化合成）。
- 本期不制作独立的节点图可视化混音器编辑器窗口（资产编辑直接复用既有 Inspector 面板）。

## Capabilities

### New Capabilities
- `optional-audio-engine`: 定义独立可选包 `Packages/Audio` 的双载荷 `CAAU`（`.aud`）二进制音频导入产物格式、自研 C++ 无锁实时混音核（SPSC 命令队列、Voice 池/优先级/虚声道、参数平滑、总线树、Biquad/Reverb/Limiter/Ducking DSP、3D 空间化与离线确定性渲染）、C# 托管封装（`SoundCue`、`audio.listener`、`audio.source`、`AudioSceneWorld` 与试玩生命周期隔离）及工程侧接入契约。

### Modified Capabilities
<!-- None: 本次不改变任何引擎核心规范要求；资产浏览器隐藏产物与协议 v1 保持零破坏。 -->

## Impact

- **新增目录与文件**：`Packages/Audio/`（`CMakeLists.txt`、`Cascaded.Audio.csproj`、`native/`、C# 运行时与组件/导入器；`miniaudio` `0.11.21` 通过 CMake `FetchContent` 离线缓存于 `out/audio/_deps/miniaudio-src` 不入库）、`Test/Audio/`（C++ `AudioMixerTests` 与 C# `AudioPackageTests`）、`Samples/PhysicsSandbox3D/CAResources/Audio/`（轻量程序化无版权示例音频与 `.cue`）。
- **受影响工程侧文件**：`Samples/PhysicsSandbox3D/build.py`、`Samples/PhysicsSandbox3D/Scripting/Game/`（可选挂载 `Packages/Audio` 并接入角色/箱子音效，默认静默/无设备安全回退）。
- **引擎核心零影响**：默认 `build.py` 构建、`TwoPass2D`、`Empty`、所有既有绑定产物、`check_interface_encapsulation.py` 与既有 12/12 编辑器 GPU 套件零改动零回归。
