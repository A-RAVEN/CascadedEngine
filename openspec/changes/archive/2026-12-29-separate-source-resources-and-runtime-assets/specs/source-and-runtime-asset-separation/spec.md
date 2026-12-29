# source-and-runtime-asset-separation Specification

## Purpose
确立工程目录下 `CAResources/`（纯源文件，引擎运行时绝不直接读取）与 `CAAssets/`（全部引擎运行时直接使用的资产，含导入/编译产物与引擎原生可读资产）的严格边界，统一编辑器双根创建/浏览分流、音频 `.aud` 直引无源运行与静态目录边界校验。

## ADDED Requirements

### Requirement: CAResources 与 CAAssets 的严格目录职责边界

工程目录 MUST 严格区分两类根目录：`CAResources/` MUST 仅存放引擎运行时绝不直接读取的纯源文件（`.cs`、`.slang`、`.hslang`、原始音视频/贴图/模型 `.wav`/`.ogg`/`.mp3`/`.flac`/`.png`/`.jpg`/`.obj`/`.fbx` 及源 `.meta`）；`CAAssets/` MUST 存放引擎运行时会直接使用的全部文件（包括 `.shLib`/`.aud`/`.tex`/`.mesh` 等编译导入产物，以及 `.scene`/`.cue`/`.mix`/`.mat`/`.rml`/`.rcss` 等引擎原生资产）。

#### Scenario: 运行时在完全移除 CAResources 后仍可完整运行

- **WHEN** `Samples/PhysicsSandbox3D` 已构建完成，将 `CAAssets/` 拷贝至独立目录且不存在任何 `CAResources/` 目录时运行场景加载、3D 物理、音频播放（`.cue` → `.aud`）与 RuntimeUI（`.rml`/`.rcss`）
- **THEN** 场景、音频与 UI 全部仅从 `CAAssets/` 正常加载并运行，零 `FileNotFoundException`，不访问也不依赖 `CAResources/`

#### Scenario: 静态校验脚本拦截跨目录混放

- **WHEN** 在工程目录运行 `Tools/check_assets.py --project <dir>`，且向 `CAResources/` 放入 `.scene`/`.cue`/`.rml`/`.rcss`/`.mat`/`.aud` 或向 `CAAssets/` 放入 `.cs`/`.slang`/`.wav`/`.obj`/`.meta`
- **THEN** 校验脚本 MUST 报告明确的边界违规错误并以非零退出码失败；合规的 `Samples/PhysicsSandbox3D` 与 `Samples/Mesh3D` 通过校验且 `errors=0`

#### Scenario: 版本控制追踪 CAAssets 原生资产且忽略机器产物

- **WHEN** 开发者在 `CAAssets/` 下编辑 `.scene`/`.cue`/`.rml`/`.rcss`/`.mat` 并同时执行本地着色器编译与音频导入生成 `.shLib` 与 `.aud`
- **THEN** `.gitignore` 仅忽略 `.shLib`/`.aud`/`.tex`/`.mesh` 等可重建机器产物与 `CAAssets.shader-manifests/`，`CAAssets/` 下的引擎原生资产可正常被 Git 追踪提交

### Requirement: 编辑器双根加载与按类型创建落盘分流

编辑器（`CascadedEditor`、`EditorService`、`EditorSceneDocument`、`AssetAuthoring`、`ImGuiEditorShell`）MUST 以 `CAAssets/` 作为引擎资产与场景运行根，以 `CAResources/` 作为源码与源导入根，并按 `IAssetCreator` 声明的目标根将新建资产落盘到对应目录。

#### Scenario: 编辑器打开/保存场景与试玩全程读写 CAAssets

- **WHEN** 使用 `CascadedEditor.exe --project Samples/PhysicsSandbox3D`（含 `--headless` 与交互模式）打开 `Scenes/Sandbox.scene`、编辑保存并点击运行
- **THEN** 场景从 `CAAssets/Scenes/Sandbox.scene` 读取并写回 `CAAssets/`，试玩期 `Scene.ContentRoot` 指向 `CAAssets/`，无头模式隔离拷贝不污染工作区 `CAAssets/`

#### Scenario: 新建引擎资产落盘 CAAssets，新建源码落盘 CAResources

- **WHEN** 用户在资产浏览器右键分别新建 `.scene` / `.rml` / `.rcss` / `.cue`（引擎资产）与 `.cs` / `.slang`（源码）
- **THEN** 引擎资产写入 `CAAssets/`，源码文件写入 `CAResources/` 并正常触发脚本/着色器热重载；两者不会混写入对方目录

### Requirement: 音频 SoundCue 直接引用 `.aud` 产物并支持开发期自动导入

`Packages/Audio` MUST 支持 `.cue` 直接引用 `CAAssets/` 内的 `.aud` 二进制音频产物，并在无 `CAResources/` 时直接加载播放；开发期若 `.aud` 缺失且 `CAResources/` 中存在同名源音频文件，则自动导入后播放。

#### Scenario: PhysicsSandbox3D 构建预导入 `.aud` 且 `.cue` 直引 `.aud`

- **WHEN** 运行 `python Samples/PhysicsSandbox3D/build.py` 并校验 `Samples/PhysicsSandbox3D/CAAssets/Audio/*.cue`
- **THEN** 构建脚本自动将 `CAResources/Audio/*.wav` 导入为 `CAAssets/Audio/*.aud`，三个 `.cue` 文件直接引用对应 `.aud` 路径且 `AudioPackageTests` 离线电平与无源播放校验全部通过
