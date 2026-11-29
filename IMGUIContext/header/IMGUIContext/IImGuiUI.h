#pragma once
#include <CodeGenMeta.h>

// 反向帧回调接口（imgui-docking-sceneview 2.1 / design D1）：**C# 实现、C++ 每帧调**。
//
// 方向与 `IImGui` 相反：`IImGui` 是引擎实现、C# 调；这里是 C# 实现（生成的托管抽象基类
// `IImGuiUIBase`），C++ 在门控新帧路径里经 `IMGUIContext::SetFrameCallback` 拿到代理后调用。
//
// 形状约定（落在生成器现有反向投影里，本批不改生成器）：
//   * 只有一个 `void OnFrame()`：无参、无返回 —— 生成器给反向接口的每个被绑定虚方法出一条
//     函数指针槽；`void` 无参是夹具 `IBindReverseShape::Reset` 已验证过的形状；
//   * 线程边界（spec MUST）：**主线程**。C++ 只在渲染线程的帧循环里调它，实现方不得自行跨线程；
//   * 相位（spec MUST）：门控新帧路径为 NewFrame → C++ dockspace/布局 → OnFrame → Render → Draw。
//     OnFrame 是**唯一**的 C# 回调，实现方在它里面画窗、渲 SceneView、提交图。
//
// docking 布局不经这个接口暴露：`DockBuilder` 全在 C++ 侧（design D2），这里只有 OnFrame。
namespace imgui_display
{
	CA_BIND_REVERSE()
	class IImGuiUI
	{
	public:
		virtual ~IImGuiUI() {}

		// 主线程、dockspace 提交之后、`ImGui::Render` 之前调用一次（每个门控帧一次）。
		virtual void OnFrame() = 0;
	};
}
