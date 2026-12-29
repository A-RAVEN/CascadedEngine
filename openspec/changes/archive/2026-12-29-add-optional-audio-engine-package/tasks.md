## 1. 独立可选包骨架与底层 `miniaudio` 裁剪接入（`Packages/Audio`）

- [x] 1.1 [US1] 建立独立可选包骨架 `Packages/Audio/CMakeLists.txt` 与 `Packages/Audio/Cascaded.Audio.csproj`：通过 CMake `FetchContent` 拉取 MIT-0 `miniaudio`（`0.11.21`，自带 `extras/stb_vorbis.c` 解 OGG）并支持 `FETCHCONTENT_SOURCE_DIR_MINIAUDIO` 离线缓存（不向 Git 提交大体积第三方源码），强制启用 `MA_NO_ENGINE` / `MA_NO_NODE_GRAPH` / `MA_NO_GENERATION` / `MA_NO_ENCODING`，确保不修改根 `CMakeLists.txt` 与任何引擎核心 C++ 接口/绑定。
- [x] 1.2 [US1] 设计并冻结 C ABI 头文件 `Packages/Audio/native/AudioNativeApi.h`：仅使用不透明句柄、POD 结构体与显式错误码，支持 `RealDevice`（无设备自动降级 `NullDevice`）与 `Offline` 确定性渲染模式。

## 2. 双载荷二进制音频产物 `CAAU`（`.aud`）格式与导入器

- [x] 2.1 [US2] 实现 `CAAU`（`.aud`）64 字节固定二进制头编解码与校验器（C++ 与 C# 共享同一字节序/魔数/版本契约）：覆盖 `Preload` 预解码 `PcmFloat32`/`PcmInt16` 载荷与 `Stream` 压缩流载荷（WAV/OGG/MP3/FLAC），显式拒绝截断/非法魔数/越界循环区间。
- [x] 2.2 [US2] 实现音频导入器 `AudioSourceImporter`：支持读取可选 `3D-08` 旁路 `<file>.meta` 中的 `"import"` 配置（`loadMode`、`forceMono`、`targetSampleRate`、`loopStartFrame`、`loopEndFrame`），无 `.meta` 时按时长阈值（≤5s `Preload`、>5s `Stream`）自动决策且不擅自写盘；使用 `ma_decoder` 在导入期完成短音效解码、重采样（默认 48 kHz）与可选单声道折叠，并产出 `CAAssets/<mirror>.aud`。

## 3. 自研 C++20 无锁实时混音核、总线树、DSP 与 3D 空间化

- [x] 3.1 [US3] 实现无锁并发基础设施：定长 SPSC 命令队列（游戏线程 → 音频线程）、原子双缓冲 Listener/Source 快照、独立后台流式解码线程与无锁 SPSC PCM 环形缓冲（欠载平滑静音 + `underrunCount` 诊断），音频回调内严禁互斥锁、堆分配、文件 IO 与日志。
- [x] 3.2 [US3] 实现固定容量预分配 Voice 池（默认 64 物理槽 + 64 虚声道槽）：支持优先级与响度抢占、虚声道游标/循环推进与无缝恢复、Pitch 重采样、循环区间以及毫秒级参数平滑斜坡（Ramp 防咔哒爆音），并启用 FTZ/DAZ 与 NaN/Inf 清洗。
- [x] 3.3 [US4] 实现有向无环总线树与基础 DSP：`Master` ← `BGM` / `SFX` / `UI` / `Voice` + `ReverbReturn` 辅助发送总线、单总线音量/静音/独奏、2 阶 Biquad 低通/高通滤波器、预分配定长轻量 Freeverb 混响、Mixer 快照平滑过渡、侧链闪避（`Voice` → `BGM` Ducking）以及 `Master` 软限幅器（输出严格 ≤ 1.0）。
- [x] 3.4 [US4] 实现 `ISpatializer` 策略接口与默认 `StereoPannerSpatializer`：右手 Y 向上坐标系距离衰减（Inverse/Logarithmic/Linear）、等功率立体声 Panning、外部可注入遮挡参数（`0..1` 驱动低通衰减，零 `Packages/Jolt` 依赖），预留 HRTF / Steam Audio 扩展挂点；提供 `ca_audio_render_offline` 离线渲染入口。

## 4. C# 托管创作层与 `Samples/PhysicsSandbox3D` 接入

- [x] 4.1 [US5] 在 `Packages/Audio/` 实现托管封装 `AudioEngineRuntime`（安全句柄、`IDisposable`、`PlayLifetime` 自动清理与有序关停）、`[AssetType("audio.sound-cue", Version = 1, Extension = ".cue")]` + `[CreateAssetMenu("Audio/Sound Cue", Icon = "audio")]` `SoundCueAsset`（变体随机、音量/音高抖动、冷却、最大并发数、目标总线、空间参数，支持 `3D-08` 稳定引用）、`[AssetType("audio.mixer-snapshot", Version = 1, Extension = ".mix")]` `AudioMixerSnapshotAsset`、`[SceneComponent("audio.listener")]` / `[SceneComponent("audio.source")]`（持强类型 `AssetRef<SoundCueAsset>` 及 `AudioSceneComponents.Register`）与 `AudioSceneWorld`（同步变换与 Play/Pause/Stop 隔离）。
- [x] 4.2 [US5] 扩展 `Samples/PhysicsSandbox3D/build.py`（镜像 `ensure_jolt_native` 增加 `ensure_audio_native` 编译复制 `CascadedAudioNative.dll`）与 `Samples/PhysicsSandbox3D/Scripting/Game/`：用脚本程序化生成无版权示例 `.wav`（脚步、跳跃、箱体碰撞、轻柔环境音）与 `.cue` 资产并接入角色/物理箱事件，无头/测试环境下自动走静默模式不发声。

## 5. 离线确定性测试、双配置全量构建与回归验收

- [x] 5.1 [P] [US3] [US4] 新增原生离线确定性测试 `Test/Audio/AudioMixerTests.cpp`（编译为 `AudioMixerTests.exe`）：零声卡逐样本验证 SPSC 命令、线程局部 `operator new` 探针实证零堆分配实时回调、Preload 与 Stream `.aud` 渲染、去爆音最大跳变、优先级抢占与虚声道游标恢复、3D 左右声像与距离衰减、Biquad 低通/遮挡、Reverb Send、侧链闪避、`Master` 限幅器与 NaN/Inf 清洗及重复启停无泄漏。
- [x] 5.2 [P] [US2] [US5] 新增托管测试 `Test/Audio/AudioPackageTests`：覆盖 `CAAU` 导入与 `.meta` 导入配置、坏文件诊断、`SoundCue` 冷却/并发上限/变体选择、`AudioSceneWorld` Play/Pause/Stop 隔离与 `3D-08` 移动改名 / `3D-09` 子场景实例化音源复用。
- [x] 5.3 编译验证与全量回归：运行 `python build.py --config RelWithDebInfo --render-fixtures`（及 `build.bat` 路径）、`python build.py --config Debug --render-fixtures`、`python Samples/PhysicsSandbox3D/build.py`，跑通 `AudioMixerTests.exe`、`AudioPackageTests`、`CoreTests`、`GameInputTests`、`Tools/check_interface_encapsulation.py`（双配置 0 违规，确认默认构建与 `TwoPass2D` 零音频依赖）、`Tools/run_gpu_regression.py`、双后端 `TestPhysicsSandbox3D` 及双配置静默启动门禁（若失败则分析并修复直至全部 `BUILD SUCCESSFUL` 且全绿），在 `evidence/verification.md` 记录完整实测证据。
