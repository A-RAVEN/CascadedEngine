# 编辑器面板控件绑定

`before.txt` 记录场景相机归档后本地 Debug 构建的 233 个产物，包含当时已扩展的 `SceneViewRect`。在同一个构建目录生成 `Selectable`、`SameLine`、`SeparatorText` 后，`after.txt` 仍有 233 条。新增和删除均为 0，内容变化 2 个。

| 产物 | 变化 |
| --- | --- |
| imgui_display__IImGui.Bindings.cpp | 原生函数表末尾追加三个控件入口 |
| imgui_display__IImGui.Bindings.cs | 托管函数表、调用封装与公开控件方法 |

在仓库根目录核对新基线：

```powershell
python Tools/CodeGen/check_binding_baseline.py --baseline openspec/specs/editor-imgui-framework/evidence/workspace-style/after.txt --product-dir out/build/x64-debug/codegen/bindings
```
