# IImGui 生成表面对账

本次构建前后，对绑定目录顶层的 226 个文件逐一计算 SHA-256。以下文件发生变化，原有槽位顺序保留，InputFloat 追加在 SceneView 之后。

| 文件 | 构建前 | 构建后 |
| --- | --- | --- |
| imgui_display__IImGui.Bindings.cpp | 3e3502890724a2d6e3ffdff7d0ffd6afa349deb7edce2bd5b969acc0affeb0ed | 7f35d729ea8fbf110bf9537493425177586adbf4b8877821e12f0dcabd745c7c |
| imgui_display__IImGui.Bindings.cs | 4dc12d5b194eb418442398cf8662887be4e7caca3f571d28e4627d0dfa18b7ba | 269ba76de6b3557f5ad35baa8bcbfd5fd537e3d1b5969e1945a083f99961b774 |

新锚 binding-baseline.txt 包含 fixture 子目录。上一次归档的锚保存在 openspec/changes/archive/2026-12-04-cef-realtime-web-panel/evidence/3.1-新锚-基线产物哈希.txt。下面是与该归档锚相比、本次开始时就已存在的顶层差异。

- ca_bind_fixture__IBindReverseShape.Bindings.cpp
- ca_bind_fixture__IBindReverseShape.Bindings.cs
- cef_webview__ICefPanelCallback.Bindings.cpp
- cef_webview__ICefPanelCallback.Bindings.cs
- imgui_display__IImGui.Bindings.cpp
- imgui_display__IImGui.Bindings.cs
- imgui_display__IImGuiUI.Bindings.cpp
- imgui_display__IImGuiUI.Bindings.cs
- imgui_display__SceneViewRect.Bindings.cs
- resource_management__IResource.Bindings.cs
- resource_management__IResourceFactory.Bindings.cs
- resource_management__ResourceImporter.Bindings.cs
- resource_management__ResourceImporterProductions.Bindings.cs
