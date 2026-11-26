# 面07：`ShaderImporter` 的 `GetSourceDirectory` / 源根 —— 本面未发现 blocking（1 条 misleading 另计）

攻击面：⑦ 工件点名「shader 导入扫 `CAResources/`（ShaderImporter）」「源导入器扫 env 目录」是否真实。时点：2026-11-27 00:19 前后。只读。

## 一、`GetSourceDirectory` 的真实形状

`GeneralResources/header/CAResource/ResourceImporter.h`（逐字）：

```cpp
	//   * `GetSourceDirectory()` / `GetDestDirectory()` 返回**空** = 导入器跟随管线传入的根；
	//     GetSourceDirectory()/GetDestDirectory() 里声明目录 —— 不能留空。
	...
		virtual castl::string GetSourceDirectory() const = 0;
```

两个 shader 导入器（逐字）：

```cpp
// VulkanRenderBackendNew/private/ShaderLibrary/ShaderImporter_Vulkan.h 第 47 行
		virtual castl::string GetSourceDirectory() const override { return castl::string(); }
```

```cpp
// D3D12RenderBackend/private/ShaderLibrary/ShaderImporter_D12.h 第 28 行
		virtual castl::string GetSourceDirectory() const override { return castl::string(); }
```

→ 空串是**登记语义**（跟随管线扫描根），不是缺失。真实扫描根在 `Produce()` 里取（逐字）：

```cpp
		// 有效源根：管线写入的本次扫描根优先；它不存在时用 SetSourceDirectory 配的回退目录。
		cafs::path effectiveSourcePath(GetScanSourceDirectory(), cafs::path::format::generic_format);
```

## 二、shader 源根确实指向 `CAResources`

`VulkanRenderBackendNew/private/RenderBackend_Vulkan.cpp`（逐字）：

```cpp
							if (std::filesystem::exists(p / "CAResources"))
							{
								m_ShaderImporter.SetSourceDirectory(p / "CAResources");
								CA_LOG("ShaderImporter_Vulkan: Fallback source directory set to {}", (p / "CAResources").string());
```

`ShaderImporter_Vulkan::Produce()` 递归扫 `.slang`（逐字 `if (postfix == ".slang")`），相对路径以扫描根为基准 —— 与 design「shader 导入扫 `CAResources/**/*.slang`」吻合。

## 三、源导入器（C#）

`Scripting/Managed/Assets/Importers/SourceImporterSupport.cs`（逐字）：

```csharp
        internal const string SourceDirectoryVariable = "CASCADED_SOURCE_IMPORTERS_DIR";
```

```csharp
        internal const string DefaultSourceDirectory = "CAResources";
```

→ 「源导入器扫 env 目录」成立（`CASCADED_SOURCE_IMPORTERS_DIR`），且默认值已经是 `CAResources`。

## 四、结论

- 「`GetSourceDirectory` 存在、shader 源根是 `CAResources`」——**真实成立**，本面未发现 blocking。
- 「源导入器 env 默认改 CAResources」——默认值**已经是** `CAResources`，属空改动，记 `主张-存在-004.json`（misleading）。
- 另：`ShaderImporter_Vulkan.cpp` / `ShaderImporter_D12.cpp` 的 `Test()` 里有写死绝对路径（逐字 `castl::string sourcePath = "E:/Projects/CascadedEngine/CAResources/Shaders";`），只影响 `Test()`，不影响本 change 的扫描根判据（附注）。
