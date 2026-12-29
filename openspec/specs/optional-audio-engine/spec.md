# optional-audio-engine Specification

## Purpose

定义独立可选包 `Packages/Audio` 的双载荷 `CAAU`（`.aud`）二进制音频导入产物格式、基于极简裁剪 `miniaudio` 与自研 C++20 无锁实时混音核的音频引擎架构、离线确定性渲染验收契约，以及基于 `[AssetType]` / `[SceneComponent]` 的 C# 玩法创作层与试玩隔离规范。

## Requirements

### Requirement: 独立可选包架构与零核心引擎耦合

音效引擎 MUST 作为独立可选包 `Packages/Audio` 交付（含独立 `Packages/Audio/CMakeLists.txt` 与 `Packages/Audio/Cascaded.Audio.csproj`，编译产出 `CascadedAudioNative.dll` 与 `Cascaded.Audio.dll`）。引擎默认构建（`build.py`）、根 `CMakeLists.txt`、`Scripting.Managed` 核心程序集、`TwoPass2D`/`Empty` 样例以及既有 C++ 核心接口与绑定产物 MUST 保持对 `Packages/Audio` 零依赖、零改动；`Packages/Audio` MUST NOT 依赖 `Packages/Jolt` 或 `Packages/Math3D`。底层设备与解码仅使用 `miniaudio` 的 `ma_device` 与 `ma_decoder`（禁用 `MA_NO_ENGINE` / `MA_NO_NODE_GRAPH`）。

#### Scenario: 引擎默认构建与无音频工程零耦合

- **WHEN** 在不构建 `Packages/Audio` 的前提下执行 `python build.py --config RelWithDebInfo --render-fixtures`、`Tools/check_interface_encapsulation.py` 与 `Samples/TwoPass2D` 启动检查
- **THEN** 引擎默认构建、封装校验（0 违规）与 `TwoPass2D` MUST 全部通过且产出目录不包含任何音频原生 DLL 或音频依赖

### Requirement: 双载荷二进制音频产物 `CAAU`（`.aud`）与受控导入链

`Packages/Audio` MUST 提供参照 `CATX`/`CAMH` 模式的二进制音频产物格式 `CAAU`（扩展名 `.aud`），包含固定小端二进制头（魔数 `CAAU`、版本、采样率、声道数、总帧数、加载模式 `Preload`/`Stream`、编码类型、循环区间、载荷偏移/长度与源哈希）及双载荷模式：短音效（`Preload`）MUST 在导入期解码并重采样至目标混音采样率（默认 48000 Hz，支持可选 `forceMono` 单声道折叠）为预解码 PCM 载荷；长音频（`Stream`）MUST 在导入期校验格式并原样封装压缩字节载荷以供运行时流式解码。导入参数 MAY 存于 `3D-08` 旁路 `<file>.meta` 的 `"import"` 段，缺失时按时长阈值自动回退默认策略且不得擅自写盘。坏文件、截断载荷或非法头字段 MUST 显式抛错并点名路径与原因。

#### Scenario: 短音效 Preload 与长音频 Stream 双载荷导入往返

- **WHEN** 分别导入 0.5 秒 WAV 音效（配置或自动为 `Preload` + `forceMono=true` + `48000Hz`）与 8 秒音频（配置或自动为 `Stream`），以及一个截断损坏的 WAV 文件
- **THEN** 短音效产出的 `.aud` 头 MUST 标记 `Preload`、`sampleRate=48000`、`channels=1` 且载荷为可直接读取的 `float32` PCM；长音频产出的 `.aud` 头 MUST 标记 `Stream` 且文件体积接近原始压缩体积而不展开为全量 PCM；损坏文件 MUST 抛出含文件路径与原因的显式异常

### Requirement: 实时无锁 C++ 混音核、Voice 池与防爆音平滑

`Packages/Audio` 的 C++ 实时混音核 MUST 满足实时音频线程纪律：音频渲染路径（`RenderBlock` / `AudioDataCallback`）内 MUST 零互斥锁、零堆内存分配/释放、零文件 IO 与日志输出，并清除或钳制任何 NaN/Inf/非规格化输入。游戏线程与音频线程之间 MUST 通过定长无锁 SPSC 命令队列与原子双缓冲快照通信；流式解码 MUST 运行在独立后台线程并通过无锁环形缓冲向音频线程供帧（欠载时平滑静音并递增诊断计数）。混音核 MUST 提供固定容量预分配 Voice 池（默认 64 槽）、优先级抢占、虚声道（转入虚声道后停止混音但继续精确推进播放游标与循环，恢复时无缝续播）、Pitch 重采样以及毫秒级参数平滑斜坡（Ramp），保证音量突变、静音、暂停或停播时无阶跃爆音。

#### Scenario: 离线确定性验证去爆音、虚声道恢复、NaN 清洗与流式播放

- **WHEN** 在无物理声卡的 `Offline` 模式下驱动混音核：① 播放正弦波并在中途发起硬停播与音量阶跃；② 超出物理 Voice 容量或超出最大听距触发虚声道，经过若干渲染块后再恢复为物理 Voice；③ 注入含 NaN/Inf 的非法参数或极端高增益信号；④ 播放 `Stream` 模式 `.aud` 文件
- **THEN** ① 相邻采样点最大跳变 MUST 受 Ramp 斜坡约束（显著低于无平滑硬切跳变）；② 恢复后的 Voice 播放游标 MUST 与连续推进的期望帧位置误差在 1 个渲染块以内；③ 所有输出样本 MUST 有限且绝对值 ≤ 1.0；④ 流式渲染输出能量 MUST 与原音频匹配且关闭引擎后后台解码线程干净退出零泄漏

### Requirement: 有向无环总线树、基础 DSP 与 3D 空间化

混音核 MUST 提供有向无环总线树（`Master` ← `BGM` / `SFX` / `UI` / `Voice` + 辅助发送 `Reverb` 总线），支持单总线音量/静音/独奏、Biquad 低通/高通滤波、轻量混响 Send/Return、Mixer 快照平滑切换、侧链闪避（如 `Voice` 信号压低 `BGM`）以及 `Master` 软限幅器（Limiter）。3D 空间化 MUST 支持右手 Y 向上坐标系下的 `Listener` 与 `Source` 变换、距离衰减（`minDistance`/`maxDistance` 与反比/对数/线性曲线）、等功率立体声 Panning、外部可注入遮挡参数（`0..1` 驱动低通衰减）以及可替换空间化策略挂点（不耦合 `Packages/Jolt`）。

#### Scenario: 离线验证 3D 左右声像、距离衰减、低通滤波、闪避与限幅器

- **WHEN** 在离线混音核中分别测试：① 声源位于听者正右侧 `(5,0,0)` 与正左侧 `(-5,0,0)`；② 声源从 `minDistance` 移至远距与超出 `maxDistance`；③ 开启低通滤波与遮挡参数；④ 在 `Voice` 总线播放高电平信号同时在 `BGM` 总线播放持续音；⑤ 叠加 16 路满幅正弦波进入 `Master`
- **THEN** ① 声源在右侧时右声道 RMS 能量 MUST 显著大于左声道（左侧反之）；② 远距 RMS MUST 严格小于近距；③ 高频测试音经低通/遮挡后能量 MUST 显著衰减；④ `BGM` 总线输出能量 MUST 被侧链闪避压低并在 `Voice` 停止后平滑恢复；⑤ `Master` 限幅器输出绝对值 MUST 严格 ≤ 1.0

### Requirement: C# 托管创作层、试玩生命周期隔离与沙盒接入

`Packages/Audio/Cascaded.Audio.csproj` MUST 复用引擎既有 `[AssetType]` + `[CreateAssetMenu]` 与 `[SceneComponent]` 契约提供 `SoundCueAsset`（`.cue`，支持变体随机、音量/音高抖动、冷却时间、最大同播数、目标总线与空间参数，兼容 `3D-08` 稳定引用）、`AudioMixerSnapshotAsset`（`.mix`）、`audio.listener` 与 `audio.source`（支持强类型 `AssetRef<SoundCueAsset>`）组件，以及 `AudioSceneWorld` 场景同步器。`AudioEngineRuntime` MUST 在无音频设备或无头/自动化测试环境下安全降级至 `NullDevice`/静默模式而不崩溃；试玩期间（Play/Pause/Stop）MUST 自动联动暂停/恢复与停止全部 Voice 并释放原生资源，严禁污染编辑文档，且完全兼容 `3D-09` 子场景实例化复用。`Samples/PhysicsSandbox3D` MUST 通过其工程侧构建脚本接入 `Packages/Audio` 与程序化合成的无版权测试音效，验证角色脚步、跳跃与物理箱碰撞发声且保持静默与真桌面双门禁全绿。

#### Scenario: SoundCue 规则、子场景复用与试玩隔离

- **WHEN** 配置带 2 个变体、冷却时间 `0.2s` 与 `maxInstances=2` 的 `SoundCue`，在含 `audio.listener` 与 `audio.source`（含通过 `3D-09` 实例化的子 `.scene` 音源）的场景上启动 `AudioSceneWorld` 试玩、连续触发 5 次播放、切换 Pause 再执行 Stop/Dispose
- **THEN** 冷却窗口内与超出 `maxInstances` 的多余触发 MUST 被拦截；Pause 期间渲染输出衰减至静音；Stop/Dispose 后全部活跃 Voice 归零、原生句柄安全释放、编辑场景文档保持未修改状态
