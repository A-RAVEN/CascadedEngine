# 用工程 C# 定义视口绘制

工程在 GameScripts.dll 中实现 `IGameScript`，按需同时实现 `IProjectRendering`。宿主加载一代游戏程序集时调用一次 `RegisterPipelines`。工程可以只提供 Preview、只提供 Game、同时提供两者，或省略整个接口。没有注册的视口显示空背景，场景和玩法仍可更新。设备在创建视口管线及其后续回调时可通过 `ScriptRenderBackend.Current` 取得。

下面的工程同时为两种视口登记同一工厂。每个视口得到独立的管线实例。

```csharp
public void RegisterPipelines(RenderPipelines pipelines)
{
    pipelines.Register(ViewportPurpose.Preview, () => new TwoPass());
    pipelines.Register(ViewportPurpose.Game, () => new TwoPass());
}
```

每个有效尺寸的视口在自己的 `IViewportPipeline.Render(ViewportFrame frame)` 中取得身份、用途、像素尺寸和指针输入。需要场景数据时调用 `frame.GetSceneSnapshot()`，它返回对应视口的独立副本，缺少文档或活动场景时返回 null。过程式绘制可以直接使用尺寸和输出。编辑器的运行按钮仍从打开文档的当前内容创建试玩副本。

工程通过 `frame.Clear`、`frame.AddTrianglePass` 或 `graph.AddDraw(frame, …)` 写入当帧输出。工程自己创建的 `ScriptRenderTarget` 可以传给 `ScriptShaderStruct.SetTargetImage`，作为后续 pass 的采样输入。调用 `device.SubmitGraph` 并在成功后返回 true。返回 false、抛错或提交失败时，宿主在视口显示空背景，其他视口继续显示各自的画面。借用的输出及写入它的图只能在原视口的本次回调中提交。窗口先使用一张视口纹理接收工程提交，回调成功后，宿主单独将这张纹理复制到交换链并呈现一次。编辑器的 SceneView 直接合成成功的视口纹理。

工程在管线的 `Dispose` 中释放自建资源。视口销毁、试玩停止或脚本代际退休时，宿主在相应 GPU 使用完成后释放管线。需要跨脚本重载保留编辑视角等数据的工程可实现 `IViewportReloadState`，用字节传递工程定义的状态。试玩期间完成的编译在停止试玩后生效。候选登记冲突或状态恢复失败会保留原有管线和玩法。

## 可独立构建的工程

| 工程 | 内容 |
| --- | --- |
| [Empty](../Samples/Empty) | 只有玩法入口，没有管线和工程 shader |
| [TwoPass2D](../Samples/TwoPass2D) | 二维顶点与自定义布局，第一遍绘制色块，第二遍采样并换色 |
| [Mesh3D](../Samples/Mesh3D) | 网格与深度、场景相机和编辑观察相机。打开 Triangle.scene 可预览内联几何 |

以 PowerShell 单独构建 2D 游戏程序集：

```powershell
$engine = (Resolve-Path out/build/x64-debug/bin/Scripting.Managed.dll).Path
dotnet build Samples/TwoPass2D/Scripting/Game/Cascaded.Game.csproj "-p:GameHostAssembly=$engine" -o tmp/game-2d
```

启动宿主时，`CASCADED_GAME_ASSEMBLY` 可指定这份 GameScripts.dll 的绝对路径。使用编辑器时，将 `CASCADED_EDITOR_PROJECT_ROOT` 设为所选工程目录以使用该工程的内容、shader 与脚本重编译工程。独立验收夹具通过 `build.bat --config Debug --render-fixtures` 构建到构建目录下的 render-fixtures 中。
