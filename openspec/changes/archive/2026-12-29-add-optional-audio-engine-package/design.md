## Context

CascadedEngine 坚持“引擎默认构建最小化、领域能力以可选包按需挂载”的架构原则（已在 `Packages/Math3D`、`Packages/Ecs`、`Packages/Jolt` 验证通过）。在完成 `3D-08`（Godot 4 混合稳定资源身份）与 `3D-09`（统一 `.scene` 嵌套子场景）后，游戏运行期仍缺少音频引擎。经过方案评审，确立 `AUD-01`（`Packages/Audio`）的架构路线：
1. **底层设备与解码借力 `miniaudio`**：仅编译 `ma_device` + `ma_decoder`（禁用 `MA_NO_ENGINE` / `MA_NO_NODE_GRAPH`），跨平台对接 WASAPI/CoreAudio/ALSA 与 WAV/MP3/FLAC/OGG 解码及重采样；
2. **核心混音、Voice 调度、总线树、DSP 与 3D 空间化 100% 自研 C++20**：确保严格实时线程纪律（零锁/零分配/零 IO/防 NaN）、清晰的数据所有权，并天然支持无物理声卡的**纯内存离线确定性渲染验收**；
3. **参照 `.tex`（`CATX`）与 `.mesh`（`CAMH`）建立双载荷二进制音频产物 `CAAU`（`.aud`）**：短音效在导入期预解码+重采样为裸 PCM，长音频保留压缩载荷走流式解码，兼顾零延迟读取与包体控制；
4. **C# 创作层复用既有 `[GameAsset]` 与 `[SceneComponent]`**：自然获得 Inspector 编辑、试玩隔离、`3D-08` 稳定引用与 `3D-09` 子场景实例化复用。

## Goals / Non-Goals

**Goals:**
- `Packages/Audio` 完全独立于引擎默认构建（独立 `Packages/Audio/CMakeLists.txt` 与 `Packages/Audio/Cascaded.Audio.csproj`，经 C ABI 产出 `CascadedAudioNative.dll` 与 `Cascaded.Audio.dll`，零核心 C++ 接口/绑定改动）。
- 定义并实现 `CAAU`（`.aud`）统一二进制头 + 双载荷（`Preload` 预解码 PCM / `Stream` 压缩流载荷）音频导入器与读取器，支持可选 `.meta` `"import"` 配置与无 `.meta` 自动策略回退。
- 自研 C++20 无锁实时混音核：SPSC 命令队列、原子双缓冲变换快照、64 槽固定容量 Voice 池（优先级抢占 + 虚声道时间推进）、Pitch 重采样、毫秒级参数平滑斜坡（防爆音）、`Master ← BGM/SFX/UI/Voice + Reverb Send` 总线树、Biquad 低通/高通、轻量混响、Mixer 快照与侧链 Ducking、`Master` 软限幅器 + NaN/Inf/Denormal 保护、3D 距离衰减/立体声 Panning/可注入遮挡参数/HRTF 扩展挂点。
- 提供 `NullDevice` / `RenderOffline(float* out, uint32_t frames)` 确定性离线渲染入口，让 C++ `AudioMixerTests` 与 C# `AudioPackageTests` 在任何无声卡 CI/静默环境下 100% 逐样本回归验证。
- 接入 `Samples/PhysicsSandbox3D`（内置程序化合成的无版权 WAV 夹具 + `.cue` 资产 + 角色/箱体音效 + Play/Pause/Stop 隔离），保持无头测试零出声/零弹窗。

**Non-Goals:**
- 不将 `Packages/Audio` 接入根 `CMakeLists.txt`、`Scripting.Managed` 或 `TwoPass2D`/`Empty` 样例。
- 不让 `Packages/Audio` 依赖 `Packages/Jolt` 或 `Packages/Math3D`（遮挡参数通过标量接口由项目侧注入，空间化只接受基础 `float3` 位置/朝向）。
- 不修改 `PROTOCOL.md` v1 协议、不改动既有 C++ 绑定表、不引入受版权限制的外部音频文件。
- 本期不实现图形化节点连线混音器 UI 或内置 Steam Audio SDK（仅预留空间化器扩展接口）。

## Decisions

### D1. 可选包边界与 `miniaudio` 极简裁剪（复用 `Packages/Jolt` 范式）
- `Packages/Audio/CMakeLists.txt` 独立构建 `CascadedAudioNative.dll` 与测试程序 `AudioMixerTests.exe`；采用与 `Packages/Jolt/CMakeLists.txt` 完全一致的 CMake `FetchContent`（`GIT_REPOSITORY https://github.com/mackron/miniaudio.git`，`GIT_TAG 0.11.21`，`GIT_SHALLOW TRUE`）拉取并离线缓存至 `out/audio/_deps/miniaudio-src`（支持 `FETCHCONTENT_SOURCE_DIR_MINIAUDIO` 离线构建，**零大体积第三方文件入库**），同时直接使用其仓库内置的 `extras/stb_vorbis.c` 支持 OGG 解码。编译时强制定义：
  - `MA_NO_ENGINE`、`MA_NO_NODE_GRAPH`、`MA_NO_GENERATION`、`MA_NO_ENCODING`（仅保留底层 `ma_device` + `ma_decoder`）；
- C ABI（`Packages/Audio/native/AudioNativeApi.h`）只暴露不透明句柄（`ca_audio_engine*`）、命令提交函数、缓冲区加载/卸载函数、3D Listener/Source 更新函数、总线/快照控制函数与 `ca_audio_render_offline`；所有资源生命周期遵循 RAII 与显式销毁，严禁把 C++ STL/异常跨过 ABI。

### D2. 双载荷二进制音频产物 `CAAU`（`.aud`）格式设计
参照 `CATX`/`.tex` 与 `CAMH`/`.mesh` 的 `CAResources → CAAssets` 镜像路径机制，音频源（`.wav`/`.ogg`/`.mp3`/`.flac`）导入为 `<mirror>.aud`：
- **固定 64 字节小端文件头**（版本 1）：
  - `magic[4] = "CAAU"`、`formatVersion = 1`
  - `sampleRate`（uint32，Preload 默认 `48000`）、`channels`（uint16，`1` 或 `2`）、`loadMode`（uint8：`0 = Preload`, `1 = Stream`）、`encoding`（uint8：`1 = PcmFloat32`, `2 = PcmInt16`, `3 = EncodedWav`, `4 = EncodedOgg`, `5 = EncodedMp3`, `6 = EncodedFlac`）
  - `totalFrames`（uint64）、`loopStartFrame`（uint64）、`loopEndFrame`（uint64，`0` 表示到末尾）
  - `payloadOffset`（uint32，`>= 64`）、`payloadBytes`（uint64）
  - `sourceHash64`（uint64，用于增量重导跳过）
- **导入策略判定**（读取同目录可选 `<file>.meta` 中的 `"import"` 字段，缺失时用安全默认值）：
  - `loadMode == "auto"`（默认）：解码探测时长 ≤ 5 秒自动选 `Preload`（预解码+重采样为 `PcmFloat32`，3D 音效可选 `forceMono: true` 折叠单声道省 50% 内存）；时长 > 5 秒自动选 `Stream`（校验合法后原样封装压缩字节，写入精确 `totalFrames`/`sampleRate`/`channels` 到头）。
  - 坏文件、截断载荷、不支持声道数或越界循环区间在导入与读取两端均显式抛异常并点名路径与原因（绝不静默返回空波形）。

### D3. 三线程数据流与实时音频线程红线
```text
[后台 IO/解码线程] ──(无锁 SPSC PCM 环形缓冲)──┐
                                                  ▼
[游戏主线程] ──(无锁 SPSC 命令队列 + 原子双缓冲快照)──▶ [实时音频回调线程 (5~10ms)] ──▶ miniaudio/WASAPI ──▶ 耳机
```
- **实时音频回调内硬性约束**：
  1. 零 `std::mutex` / 阻塞等待（SPSC 队列满时返回可观测错误计数而非阻塞，流式环形缓冲欠载时平滑淡出至静音并累加 `underrunCount` 诊断读数）；
  2. 零 `new`/`delete`/`malloc`/`std::vector` 动态扩容（所有 64 个 `VoiceSlot`、总线混音缓冲、Reverb 延迟线与临时块缓冲在 `AudioEngine` 构造期按最大 `maxBlockFrames = 1024` 一次性预分配；并在 `AudioMixerTests.cpp` 中通过线程局部全局 `operator new` 计数探针实测验证渲染回调严格 0 次堆分配）；
  3. 零磁盘 IO 与日志输出；
  4. 回调入口启用 CPU FTZ/DAZ（或显式防非规格化常数偏置），每块输出经 `Master` 软限幅器 `tanh` 曲线与 `!std::isfinite` 清洗，保证输出严格落在 `[-1.0, 1.0]` 且零 NaN/Inf。
- **反爆音参数平滑（Parameter Smoothing）**：
  - 每个 Voice 的增益、左右声道目标权重、Pitch、暂停/停止状态以及每条总线的音量/滤波截止频率，统一经一阶平滑或线性 Ramp（默认 5–10 ms，约 240–480 样本）过渡；停止/静音先 Ramp 至 `0.0` 再释放槽位，避免阶跃脉冲咔哒声。

### D4. Voice 池、优先级抢占与虚声道（Voice Virtualization）
- 预分配 `kMaxVoices = 64`（可配置上限，默认 64）个常规活跃 Voice 槽位 + 固定容量虚声道槽位（默认 64）：
  - 新播放请求到达时若物理 Voice 已满，计算每个活跃 Voice 的评分（`priority` 主序 + 当前有效响度次序）：若新声评分更高，将最低分活跃 Voice 降级为虚声道（或当 `stealPolicy = Stop` 时平滑淡出停止）；
  - 当 3D 声源超出 `maxDistance` 且配置为可虚拟化时，自动转入虚声道：**不参与取样与混音（零 DSP 开销），但每个渲染块仍精确累加 `cursorFrames += blockFrames * pitch`**（含循环取模）；一旦听者走近或有空闲槽位即无缝恢复至精确时间点并淡入。

### D5. 总线树、基础 DSP 与 3D 空间化扩展挂点
- 固定拓扑总线树（编译期/初始化期静态布局，无环）：
  - `BusId`: `Master (0)` ← `BGM (1)` / `SFX (2)` / `UI (3)` / `Voice (4)` / `ReverbReturn (5)`；
  - 任意子总线可配置 `reverbSendGain` 向 `ReverbReturn` 发送信号，再经内置轻量 Freeverb（4 组并联梳状滤波 + 2 组全通滤波，预分配定长环缓冲）汇入 `Master`；
  - 每条总线内置可选 2 阶 Biquad 滤波器（Bypass / LowPass / HighPass）与平滑增益；
  - 内置轻量侧链闪避（Ducking）：当 `Voice` 总线 RMS 超过阈值时，按 `attackMs` / `releaseMs` 平滑压低 `BGM` 总线增益；
  - `Master` 末端固定挂软限幅器（Limiter），输出交错立体声 `float32`。
- 3D 空间化接口抽象（`ISpatializer` C++ 内部策略接口）：
  - 默认实现 `StereoPannerSpatializer`：右手 Y 向上坐标（与 `Packages/Math3D` 一致），计算距离衰减（Inverse / Logarithmic / Linear）、声源相对听者 `Right` 轴点积驱动的等功率立体声 Panning（`cos/sin`）、以及外部可注入的 `occlusion`（`0..1` 驱动每 Voice 低通截止频率与增益衰减）；
  - 通过 `ISpatializer` 保留后续挂接双耳 HRTF / Steam Audio 的干净扩展点，无需改动混音核或 C# 接口。

### D6. C# 托管层、创作资产与试玩生命周期
- `Packages/Audio/Cascaded.Audio.csproj`（引用 `Scripting.Managed.dll` 与 `Cascaded.AssetGenerator`，与 `Packages/Jolt` 一致，不引用 `Packages/Math3D` 或 `Packages/Jolt`）：
  - `AudioEngineRuntime`：托管安全句柄包装、`PlayLifetime` 清理钩子、支持 `RealDevice`（有硬件走声卡，无硬件自动降级 `NullDevice` 记诊断而不崩溃）与 `Offline` 模式（在 `CASCADED_AUDIO_NULL=1`、headless 或自动化测试门禁下默认静默零出声）；
  - `[AssetType("audio.sound-cue", Version = 1, Extension = ".cue")]` + `[CreateAssetMenu("Audio/Sound Cue", Icon = "audio")]` `public sealed partial class SoundCueAsset`（`AssetGenerator` 自动继承 `ResourceBase` 并生成 `GeneratedCodec`）：包含变体源路径数组 `string[] Clips`、音量/音高基准与随机范围、目标总线、空间模式（2D/3D）、`MinDistance`/`MaxDistance`、优先级、冷却时间（`CooldownSeconds`）、最大同播数（`MaxInstances`）；
  - `[AssetType("audio.mixer-snapshot", Version = 1, Extension = ".mix")]` + `[CreateAssetMenu("Audio/Mixer Snapshot", Icon = "audio")]` `public sealed partial class AudioMixerSnapshotAsset`：各总线增益与低通截止频率预设；
  - `[SceneComponent("audio.listener")] public struct AudioListenerComponent` 与 `[SceneComponent("audio.source")] public struct AudioSourceComponent`（持强类型 `public AssetRef<SoundCueAsset> Cue;` 及播放/空间参数字段，并提供 `AudioSceneComponents.Register(registry)` 镜像 `JoltSceneComponents.Register`）；
  - `AudioSceneWorld`：每帧将 `Scene` 中活跃实体的 `Transform` 同步到 `AudioEngineRuntime` 的 Listener 与 Source；响应 `Play` / `Pause` / `Stop`（暂停时平滑静音并保持状态，停止时立即停止全部 Voice 并释放试玩态所有句柄，绝不回写编辑文档）。

## Risks / Trade-offs

- **[Risk] 无头 CI 或无物理音频输出设备的测试机器打开 WASAPI 设备可能失败或意外发声** → **Mitigation**：混音核与 `ma_device` 完全解耦；提供显式 `AudioDeviceMode.Offline` / `NullDevice`（测试与 `--headless` 默认使用），`RealDevice` 初始化失败时清晰记录诊断并安全回退 `NullDevice`，永不崩溃也不在静默门禁发声。
- **[Risk] 流式解码线程关闭竞态或 C# 脚本热重载卸载 ALC 时 Native 回调仍在触发** → **Mitigation**：`AudioEngineRuntime.Dispose` 严格按序执行「停 `ma_device` 回调（保证回调已退出）→ 唤醒并 `join` 解码线程 → 释放缓冲与句柄」，并绑定 `PlayLifetime` / `AppDomain` 清理钩子，在 `AudioPackageTests` 中加入重复启停与卸载回归测试。
- **[Risk] 第三方源码拉取受网络波动影响** → **Mitigation**：采用与 `Packages/Jolt` 相同的 CMake `FetchContent` + `out/audio/_deps/miniaudio-src` 本地缓存机制（构建脚本自动探测本地缓存并传 `-DFETCHCONTENT_SOURCE_DIR_MINIAUDIO=...`），首次拉取后完全离线可复现构建，且零大体积第三方源码入库。
- **[Risk] 大量短音效同时触发引起叠加削波或音头爆音** → **Mitigation**：所有增益/停播切换走 Ramp 平滑 + `Master` 软限幅器，并在 `AudioMixerTests` 用数学断言强制校验最大相邻样本跳变（de-click）与峰值上限（`<= 1.0`）。
