## Context

审读 `Interface/RenderInterface/header/ShaderLibraryArtifact.h`、`ShaderLibraryMount.h` 与 `ShaderCompilerSlang/private/ParameterLayout.h` 确认：
1. 当前 `ShaderLibraryArtifact::Read` 支持读取 `shLib-v1`、`shLib-v2`、`shLib-v3`、`shLib-v4` 四代清单，其中只有 `shLib-v3` 和 `shLib-v4` 附带 `target_layout::Modules`（记录每个纹理字段的 `scalar` / `columns` 等标量返回类型）。读取 `shLib-v1`/`shLib-v2` 时，`layouts` 为空，且版本字符串在读取结束后即被丢弃，没有保存到 `ShaderLibraryGeneration` 或挂载表中。
2. 当调用方对已挂载的 `shLib-v2` 旧库调用 `CRenderBackend::CreateDeclaredShaderStruct(...)` 或 `IShaderLibraryMounts::RequireTargetLayout(...)` 时，由于 `ResolveShaderLayout` 返回空 `ShaderLayoutRef`，`ShaderParameters.cpp:20` 只抛出泛泛的 `<lib>::<entry> missing shader library or layout`，无法区分「库未挂载」「模块不存在」与「挂载的是缺少纹理返回类型布局的旧版 `shLib-v2` 库，需要重新导入着色器并重生成参数」。
3. 同时，Slang 参数导出 `ParameterLayout.h:483` 已对非默认 `float4` 纹理显式写出 `resultScalar`/`resultColumns`、`ShaderResourceValidation.cpp:354-362` 已校验 `uint32`/`int32`/`float32` 纹理格式与着色器标量类型匹配，但尚无专项端到端测试留存真实旧版 `shLib-v2` 样本 + `float4`/`uint4` 同布局不同标量类型的双后端对照验收。

## Goals / Non-Goals

**Goals:**
- 在 `ShaderLibraryArtifact::Read` 与 `ShaderLibraryGeneration` / `ShaderLibraryMounts` 中显式保存已挂载库的清单版本（`formatVersion`，如 `"shLib-v2"` / `"shLib-v4"`）。
- 对旧库（`shLib-v1` / `shLib-v2`，即无 `target_layout`）执行强类型声明绑定或 `RequireTargetLayout` 时，抛出精确可操作的迁移诊断（明确包含库名、参数块/模块名、旧格式版本 `shLib-v1`/`shLib-v2`、无法证明纹理返回类型及重新导入指引），阻止静默误配。
- 保留旧库按名查询路径（`CreateShaderStruct(NameHash)`、`FindShaderStructData`）向后兼容，确保历史库不回归。
- 双后端（Vulkan & D3D12）实测验证：① 旧 `shLib-v2` 强类型绑定被明确诊断拒绝且按名查询可用；② 同布局 `Texture2D<float4>` 与 `Texture2D<uint4>` 的错误纹理格式/声明组合在双后端零提交拒绝；③ 重导为 `shLib-v4` 后正确组合可正常绘制并读回预期像素；④ 迁移/重载损坏库失败时原已挂载库保持完好可用。

**Non-Goals:**
- 不改变 `shLib-v4` 线格式、不破坏历史 `shLib-v1`/`v2`/`v3` 字节读取。
- 不做任何旧布局键反推纹理返回类型的启发式猜测。

## Decisions

### 1. 在 `ShaderLibraryGeneration` 显式保留 `formatVersion` 并于挂载层区分旧库诊断
- `ShaderLibraryArtifact::Read` 新增可选输出参数 `std::string* outFormatVersion = nullptr`（默认 `nullptr`，保持所有既有调用方源码兼容），在读取清单首行后写回 `version`（`shLib-v1`..`shLib-v4`）。
- `ShaderLibraryGeneration` 新增 `std::string formatVersion;` 字段（位于非 `CA_BIND` 的内部元数据结构体，零 C# 绑定影响），`ShaderLibraryMounts::Mount` 挂载时将读取到的 `formatVersion` 存入 `generation->formatVersion`。
- 在 `IShaderLibraryMounts` 新增只读辅助查询 `virtual std::string MountedLibraryFormatVersion(std::string const& library) const { return {}; }`（由 `ShaderLibraryMounts` 覆写返回当前挂载版本的 `formatVersion`）。
- 在 `CRenderBackend::CreateDeclaredShaderStruct`（`ShaderParameters.cpp`）与 `IShaderLibraryMounts::RequireTargetLayout`（`ShaderLibraryMount.h`）中：当 `ResolveShaderLayout` / `FindTargetLayout` 未命中时，查询 `MountedLibraryFormatVersion(ref.library)`：
  - 若该库已挂载且版本为 `shLib-v1` 或 `shLib-v2`，明确抛出包含库名、参数块/模块名、版本号（`shLib-v1`/`shLib-v2`）、原因（缺少 `target_layout` 无法证明纹理返回类型）与操作建议（重新从源 `.slang` 导入着色器库至 `shLib-v4` 并重生成参数）的 `std::invalid_argument` / `std::runtime_error`。

### 2. 双后端端到端专项测试（真实 `shLib-v2` 样本 + `float4`/`uint4` 对照）
- 新增一对最小 `.slang` 测试着色器（结构完全相同、仅纹理结果类型分别为 `Texture2D<float4>` 与 `Texture2D<uint4>`），编译生成标准 `shLib-v4`；同时在测试中基于真实序列化表段构造合法 SHA-256 清单的真实 `shLib-v2` 样本（剥离 `target_layout` 段、保留有效字节码与反射表，验证可成功挂载并按名查询）。
- 在 Vulkan 与 D3D12 上分别验证：
  1. 挂载真实 `shLib-v2`：按名 `CreateShaderStruct` 可用，但 `CreateDeclaredShaderStruct` 与 `RequireTargetLayout` 抛出带库名、参数块、`shLib-v2` 与重导提示的异常；
  2. 尝试以损坏的迁移产物重挂载同一库名：重挂载失败并保持旧库仍可查询；
  3. 重导/挂载 `shLib-v4`：
     - 将 `E_R32G32B32A32_UINT` 纹理绑给 `Texture2D<float4>`（及将 `E_R8G8B8A8_UNORM` 绑给 `Texture2D<uint4>`）→ 提交前拒绝，零提交；
     - 用 `float4` 声明去匹配 `uint4` 着色器块（以及反之）→ `CreateDeclaredShaderStruct` 明确以声明不匹配拒绝；
     - 正确匹配（`E_R8G8B8A8_UNORM` → `Texture2D<float4>`；`E_R32G32B32A32_UINT` → `Texture2D<uint4>`）→ 双后端均成功绘制并读回精确像素。

## Risks / Trade-offs

- **既有 `ShaderVersionTests` / `ShaderMountTests` 对精确异常文案的匹配** → 仅在「库已挂载且为 `shLib-v1`/`shLib-v2`」分支替换异常诊断文案；对未挂载库或 `shLib-v3`/`shLib-v4` 中确实不存在的模块/块，保持原有诊断文案不变，确保零破坏既有回归。
- **公共头 `ShaderLibraryMount.h` / `ShaderLibraryArtifact.h` 封装合规性** → 新增字段与方法全部属于生产挂载契约（零测试探针、零宏开关），验收必跑 `Tools/check_interface_encapsulation.py` 验证 0 违规。
