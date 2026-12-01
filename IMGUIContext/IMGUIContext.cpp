#include <GPUTexture.h>
#include <glm/mat4x4.hpp>
#include "IMGUIContext.h"
// imgui-docking-sceneview 3.1 / design D2：DockBuilder* 与窗口矩形读数都在内部头里
// （TimerSystem_Editor 也 include 它，本批的版本耦合面不变）。
#include <imgui_internal.h>
#include <CaCore/CAKeyCodes.h>
#include <CASTL/CAString.h>
#include <CAWindow/WindowSystem.h>
#include <TimerSystemEditor/TimerSystem_Editor.h>
#define CA_IMPLEMENT_MODULE 1
#include <CACore/CAModuleImplementation.h>
#include <stb_image_write.h>
#include <stb_image.h>
#include <iostream>
// imgui-editor-framework 1.2：宿主接口（登记 ImGuiBinding 实例）与生成的接口编号常量。
#include <ScriptHost/IScriptHost.h>
#include "BindingRegistry.Bindings.h"
// 中文字体门控用 Win32 `GetEnvironmentVariableA` 读取（见 Initialize 里的注释：`std::getenv` 看不到
// 同一进程里 `SetEnvironmentVariableA` 写入的值），并校验字体文件是否存在。
#include <filesystem>
#include <string>
#include <cstdio>
#include <windows.h>

namespace imgui_display
{
	using namespace graphics_backend;
	using namespace cawindow;
	using namespace resource_management;
	void InitImGUIPlatformFunctors();

	// ---- imgui-docking-sceneview：门控新帧路径的开关、窗口名契约与相位标记（2.1 / 3.1）----
	// 门控（design D1）：默认关 = 生产/TestIMGUI 仍走原来的 `UpdateIMGUI` demo。开 = C++ 驱动
	// NewFrame → dockspace/布局 → OnFrame → Render。测试用环境变量打开；值非空且不是 "0" 即开。
	static char const* const kDockingFrameGateVariable = "CASCADED_IMGUI_DOCKING_FRAME";
	// 共享帧号（2.1）：C++ 在调 OnFrame 之前把**自己这一帧的调用序号**写进这个环境变量，C# 侧的相位行
	// 用它当帧号 —— 两侧序列由同一个号合成，且这个号来自 C++ 的独立标记，不由被测函数自报。
	static char const* const kDockingFrameIndexVariable = "CASCADED_IMGUI_DOCKING_FRAME_INDEX";
	// 相位读数文件（2.1）：非空时门控帧的每个相位追加一行 `frame=<ImGui 帧号> call=<第几次 OnFrame> phase=<名>`。
	static char const* const kDockingTraceVariable = "CASCADED_IMGUI_DOCKING_TRACE";
	// 红态构造（2.1）：`before-dockspace` = 把 OnFrame 挪到 dockspace 提交之前（合法但顺序错，
	// 相位序列必须判红）。"Render 之后"在 ImGui 里不合法（窗口提交必须在 Render 前），所以红态
	// 只造这个可执行的方向。
	static char const* const kDockingPhaseMisplaceVariable = "CASCADED_IMGUI_DOCKING_PHASE_MISPLACE";
	// 红态构造（3.1）：`1` = 跳过 dockspace 提交与默认布局（窗矩形浮动）。
	static char const* const kDockingNoDockSpaceVariable = "CASCADED_IMGUI_DOCKING_NODOCKSPACE";
	// 红态构造（4.1 零尺寸显式态）：`1` = 把 SceneView/spike 的内容区强制成 0x0。
	static char const* const kDockingZeroSizeVariable = "CASCADED_IMGUI_DOCKING_ZERO_SIZE";
	// 窗口名契约（design D2）：C++ `DockBuilderDockWindow` 按这些名字分配默认节点，C# 画同名窗口。
	// C# 侧逐字相同（Scripting/Managed/DockingFrameProbe.cs）。
	static char const* const kDockSpaceHostWindow = "Cascaded DockSpace";
	static char const* const kDockSpaceName = "CascadedDockSpace";
	static char const* const kSceneViewWindow = "SceneView";
	// 5.2：第二个 SceneView 的窗口名（C# 探针 mode=two-scenes 里逐字相同）。
	static char const* const kSceneView2Window = "SceneView2";
	// 多原生窗口测试（TestImGuiMultiViewport）：浮窗 SceneView 的标题（C# 的 SceneViewFloatWindow 逐字相同）。
	// 它**故意不在**上面 DockBuilderDockWindow 的分配名单里，所以保持浮动。
	static char const* const kSceneViewFloatWindow = "SceneView Float";
	// 多视口测试门控（默认关、零行为）：值 = 目标 SceneView 标题。命中时在 Begin 之前给窗口设位置 ——
	// 默认放到主视口矩形右边界之外（位置相对主视口算，不依赖 OS 窗口/屏幕绝对坐标），ImGui 的
	// `WindowSelectViewport` 会因此判定它不被主视口包含 → `AddUpdateViewport` 建独立平台视口 →
	// `UpdatePlatformWindows` 调 `Platform_CreateWindow`（本模块的 ImGui_Impl_CreateWindow →
	// IWindowSystem::NewWindow）开一个次级 OS 窗口。配 `..._INSIDE=1` 时改为放在主视口内部（红态：
	// 窗口合并回主视口、平台视口数回到 1，证明"多视口"读数不是恒真）。
	static char const* const kDockingFloatViewportVariable = "CASCADED_IMGUI_DOCKING_FLOAT_VIEWPORT";
	static char const* const kDockingFloatInsideVariable = "CASCADED_IMGUI_DOCKING_FLOAT_INSIDE";
	static char const* const kHierarchyWindow = "Hierarchy";
	static char const* const kInspectorWindow = "Inspector";
	static char const* const kConsoleWindow = "Console";
	// imgui-asset-browser 2.1 / design D3：资产浏览器窗的标题（C# `AssetBrowserProbe.WindowTitle` 逐字相同）。
	// 必须进下面的 DockBuilder 分配名单，否则 C# 按标题 Begin 出来的只是个浮动窗；而且**不能与 Console
	// 同节点页签**（页签只有选中页渲染，截图会拍到 Console）—— 底部再拆一个独立子节点给它。
	static char const* const kAssetBrowserWindow = "资产浏览器";

	// 用 Win32 读环境变量（与中文字体门控同一理由：测试在同一进程里 SetEnvironmentVariableA
	// 打开门控，CRT 的 std::getenv 读的是启动时快照）。
	static bool ReadEnvFlag(char const* name)
	{
		char value[64] = {};
		DWORD const length = ::GetEnvironmentVariableA(name, value, static_cast<DWORD>(sizeof(value)));
		if (length == 0)
		{
			return false;
		}
		return !(value[0] == '0' && value[1] == '\0');
	}

	static std::string ReadEnvText(char const* name)
	{
		char value[1024] = {};
		::GetEnvironmentVariableA(name, value, static_cast<DWORD>(sizeof(value)));
		return std::string(value);
	}

	IMGUIContext* GetIMGUIContext()
	{
		ImGuiIO& io = ImGui::GetIO();
		return static_cast<IMGUIContext*>(io.BackendPlatformUserData);
	}

	static ImGuiKey ImGui_ImplGlfw_KeyToImGuiKey(int key)
	{
		switch (key)
		{
		case CA_KEY_TAB: return ImGuiKey_Tab;
		case CA_KEY_LEFT: return ImGuiKey_LeftArrow;
		case CA_KEY_RIGHT: return ImGuiKey_RightArrow;
		case CA_KEY_UP: return ImGuiKey_UpArrow;
		case CA_KEY_DOWN: return ImGuiKey_DownArrow;
		case CA_KEY_PAGE_UP: return ImGuiKey_PageUp;
		case CA_KEY_PAGE_DOWN: return ImGuiKey_PageDown;
		case CA_KEY_HOME: return ImGuiKey_Home;
		case CA_KEY_END: return ImGuiKey_End;
		case CA_KEY_INSERT: return ImGuiKey_Insert;
		case CA_KEY_DELETE: return ImGuiKey_Delete;
		case CA_KEY_BACKSPACE: return ImGuiKey_Backspace;
		case CA_KEY_SPACE: return ImGuiKey_Space;
		case CA_KEY_ENTER: return ImGuiKey_Enter;
		case CA_KEY_ESCAPE: return ImGuiKey_Escape;
		case CA_KEY_APOSTROPHE: return ImGuiKey_Apostrophe;
		case CA_KEY_COMMA: return ImGuiKey_Comma;
		case CA_KEY_MINUS: return ImGuiKey_Minus;
		case CA_KEY_PERIOD: return ImGuiKey_Period;
		case CA_KEY_SLASH: return ImGuiKey_Slash;
		case CA_KEY_SEMICOLON: return ImGuiKey_Semicolon;
		case CA_KEY_EQUAL: return ImGuiKey_Equal;
		case CA_KEY_LEFT_BRACKET: return ImGuiKey_LeftBracket;
		case CA_KEY_BACKSLASH: return ImGuiKey_Backslash;
		case CA_KEY_RIGHT_BRACKET: return ImGuiKey_RightBracket;
		case CA_KEY_GRAVE_ACCENT: return ImGuiKey_GraveAccent;
		case CA_KEY_CAPS_LOCK: return ImGuiKey_CapsLock;
		case CA_KEY_SCROLL_LOCK: return ImGuiKey_ScrollLock;
		case CA_KEY_NUM_LOCK: return ImGuiKey_NumLock;
		case CA_KEY_PRINT_SCREEN: return ImGuiKey_PrintScreen;
		case CA_KEY_PAUSE: return ImGuiKey_Pause;
		case CA_KEY_KP_0: return ImGuiKey_Keypad0;
		case CA_KEY_KP_1: return ImGuiKey_Keypad1;
		case CA_KEY_KP_2: return ImGuiKey_Keypad2;
		case CA_KEY_KP_3: return ImGuiKey_Keypad3;
		case CA_KEY_KP_4: return ImGuiKey_Keypad4;
		case CA_KEY_KP_5: return ImGuiKey_Keypad5;
		case CA_KEY_KP_6: return ImGuiKey_Keypad6;
		case CA_KEY_KP_7: return ImGuiKey_Keypad7;
		case CA_KEY_KP_8: return ImGuiKey_Keypad8;
		case CA_KEY_KP_9: return ImGuiKey_Keypad9;
		case CA_KEY_KP_DECIMAL: return ImGuiKey_KeypadDecimal;
		case CA_KEY_KP_DIVIDE: return ImGuiKey_KeypadDivide;
		case CA_KEY_KP_MULTIPLY: return ImGuiKey_KeypadMultiply;
		case CA_KEY_KP_SUBTRACT: return ImGuiKey_KeypadSubtract;
		case CA_KEY_KP_ADD: return ImGuiKey_KeypadAdd;
		case CA_KEY_KP_ENTER: return ImGuiKey_KeypadEnter;
		case CA_KEY_KP_EQUAL: return ImGuiKey_KeypadEqual;
		case CA_KEY_LEFT_SHIFT: return ImGuiKey_LeftShift;
		case CA_KEY_LEFT_CONTROL: return ImGuiKey_LeftCtrl;
		case CA_KEY_LEFT_ALT: return ImGuiKey_LeftAlt;
		case CA_KEY_LEFT_SUPER: return ImGuiKey_LeftSuper;
		case CA_KEY_RIGHT_SHIFT: return ImGuiKey_RightShift;
		case CA_KEY_RIGHT_CONTROL: return ImGuiKey_RightCtrl;
		case CA_KEY_RIGHT_ALT: return ImGuiKey_RightAlt;
		case CA_KEY_RIGHT_SUPER: return ImGuiKey_RightSuper;
		case CA_KEY_MENU: return ImGuiKey_Menu;
		case CA_KEY_0: return ImGuiKey_0;
		case CA_KEY_1: return ImGuiKey_1;
		case CA_KEY_2: return ImGuiKey_2;
		case CA_KEY_3: return ImGuiKey_3;
		case CA_KEY_4: return ImGuiKey_4;
		case CA_KEY_5: return ImGuiKey_5;
		case CA_KEY_6: return ImGuiKey_6;
		case CA_KEY_7: return ImGuiKey_7;
		case CA_KEY_8: return ImGuiKey_8;
		case CA_KEY_9: return ImGuiKey_9;
		case CA_KEY_A: return ImGuiKey_A;
		case CA_KEY_B: return ImGuiKey_B;
		case CA_KEY_C: return ImGuiKey_C;
		case CA_KEY_D: return ImGuiKey_D;
		case CA_KEY_E: return ImGuiKey_E;
		case CA_KEY_F: return ImGuiKey_F;
		case CA_KEY_G: return ImGuiKey_G;
		case CA_KEY_H: return ImGuiKey_H;
		case CA_KEY_I: return ImGuiKey_I;
		case CA_KEY_J: return ImGuiKey_J;
		case CA_KEY_K: return ImGuiKey_K;
		case CA_KEY_L: return ImGuiKey_L;
		case CA_KEY_M: return ImGuiKey_M;
		case CA_KEY_N: return ImGuiKey_N;
		case CA_KEY_O: return ImGuiKey_O;
		case CA_KEY_P: return ImGuiKey_P;
		case CA_KEY_Q: return ImGuiKey_Q;
		case CA_KEY_R: return ImGuiKey_R;
		case CA_KEY_S: return ImGuiKey_S;
		case CA_KEY_T: return ImGuiKey_T;
		case CA_KEY_U: return ImGuiKey_U;
		case CA_KEY_V: return ImGuiKey_V;
		case CA_KEY_W: return ImGuiKey_W;
		case CA_KEY_X: return ImGuiKey_X;
		case CA_KEY_Y: return ImGuiKey_Y;
		case CA_KEY_Z: return ImGuiKey_Z;
		case CA_KEY_F1: return ImGuiKey_F1;
		case CA_KEY_F2: return ImGuiKey_F2;
		case CA_KEY_F3: return ImGuiKey_F3;
		case CA_KEY_F4: return ImGuiKey_F4;
		case CA_KEY_F5: return ImGuiKey_F5;
		case CA_KEY_F6: return ImGuiKey_F6;
		case CA_KEY_F7: return ImGuiKey_F7;
		case CA_KEY_F8: return ImGuiKey_F8;
		case CA_KEY_F9: return ImGuiKey_F9;
		case CA_KEY_F10: return ImGuiKey_F10;
		case CA_KEY_F11: return ImGuiKey_F11;
		case CA_KEY_F12: return ImGuiKey_F12;
		case CA_KEY_F13: return ImGuiKey_F13;
		case CA_KEY_F14: return ImGuiKey_F14;
		case CA_KEY_F15: return ImGuiKey_F15;
		case CA_KEY_F16: return ImGuiKey_F16;
		case CA_KEY_F17: return ImGuiKey_F17;
		case CA_KEY_F18: return ImGuiKey_F18;
		case CA_KEY_F19: return ImGuiKey_F19;
		case CA_KEY_F20: return ImGuiKey_F20;
		case CA_KEY_F21: return ImGuiKey_F21;
		case CA_KEY_F22: return ImGuiKey_F22;
		case CA_KEY_F23: return ImGuiKey_F23;
		case CA_KEY_F24: return ImGuiKey_F24;
		default: return ImGuiKey_None;
		}
	}

	// X11 does not include current pressed/released modifier key in 'mods' flags submitted by GLFW
	// See https://github.com/ocornut/imgui/issues/6034 and https://github.com/glfw/glfw/issues/1630
	static void ImGui_ImplGlfw_UpdateKeyModifiers(IWindow* window)
	{
		ImGuiIO& io = ImGui::GetIO();
		io.AddKeyEvent(ImGuiMod_Ctrl, window->GetKeyState(CA_KEY_LEFT_CONTROL, CA_PRESS) || window->GetKeyState(CA_KEY_RIGHT_CONTROL, CA_PRESS));
		io.AddKeyEvent(ImGuiMod_Shift, window->GetKeyState(CA_KEY_LEFT_SHIFT, CA_PRESS) || window->GetKeyState(CA_KEY_RIGHT_SHIFT, CA_PRESS));
		io.AddKeyEvent(ImGuiMod_Alt, window->GetKeyState(CA_KEY_LEFT_ALT, CA_PRESS) || window->GetKeyState(CA_KEY_RIGHT_ALT, CA_PRESS));
		io.AddKeyEvent(ImGuiMod_Super, window->GetKeyState(CA_KEY_LEFT_SUPER, CA_PRESS) || window->GetKeyState(CA_KEY_RIGHT_SUPER, CA_PRESS));
	}

	void ImGui_ImplGlfw_KeyCallback(IWindow* window, int keycode, int scancode, int action, int mods)
	{
		if (action != CA_PRESS && action != CA_RELEASE)
			return;

		ImGui_ImplGlfw_UpdateKeyModifiers(window);

		ImGuiIO& io = ImGui::GetIO();
		ImGuiKey imgui_key = ImGui_ImplGlfw_KeyToImGuiKey(keycode);
		io.AddKeyEvent(imgui_key, (action == CA_PRESS));
		io.SetKeyEventNativeData(imgui_key, keycode, scancode); // To support legacy indexing (<1.87 user code)
	}

	void ImGui_ImplGlfw_WindowFocusCallback(IWindow* window, bool focused)
	{
		ImGuiIO& io = ImGui::GetIO();
		io.AddFocusEvent(focused);
	}

	void ImGui_ImplGlfw_CursorPosCallback(IWindow* window, float x, float y)
	{
		IMGUIContext* bd = GetIMGUIContext();
		ImGuiIO& io = ImGui::GetIO();
		if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
		{
			int posX, posY;
			window->GetWindowPos(posX, posY);
			x += posX;
			y += posY;
		}
		io.AddMousePosEvent((float)x, (float)y);
		bd->m_LastValidMousePos = ImVec2((float)x, (float)y);
	}

	// Workaround: X11 seems to send spurious Leave/Enter events which would make us lose our position,
	// so we back it up and restore on Leave/Enter (see https://github.com/ocornut/imgui/issues/4984)
	void ImGui_ImplGlfw_CursorEnterCallback(IWindow* window, int entered)
	{
		IMGUIContext* bd = GetIMGUIContext();

		ImGuiIO& io = ImGui::GetIO();
		if (entered)
		{
			bd->m_MouseWindow = window;
			io.AddMousePosEvent(bd->m_LastValidMousePos.x, bd->m_LastValidMousePos.y);
		}
		else if (!entered && bd->m_MouseWindow == window)
		{
			bd->m_LastValidMousePos = io.MousePos;
			bd->m_MouseWindow = nullptr;
			io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
		}
	}

	void ImGui_ImplGlfw_CharCallback(IWindow* window, unsigned int c)
	{
		ImGuiIO& io = ImGui::GetIO();
		io.AddInputCharacter(c);
	}

	void ImGui_ImplGlfw_MouseButtonCallback(IWindow* window, int button, int action, int mods)
	{

		ImGui_ImplGlfw_UpdateKeyModifiers(window);

		ImGuiIO& io = ImGui::GetIO();
		if (button >= 0 && button < ImGuiMouseButton_COUNT)
			io.AddMouseButtonEvent(button, action == CA_PRESS);
	}

	void ImGui_ImplGlfw_ScrollCallback(IWindow* window, float xoffset, float yoffset)
	{

#ifdef __EMSCRIPTEN__
		// Ignore GLFW events: will be processed in ImGui_ImplEmscripten_WheelCallback().
		return;
#endif

		ImGuiIO& io = ImGui::GetIO();
		io.AddMouseWheelEvent((float)xoffset, (float)yoffset);
	}

	static void ImGui_ImplGlfw_WindowCloseCallback(IWindow* window)
	{
		if (ImGuiViewport* viewport = ImGui::FindViewportByPlatformHandle(window))
		{
			if (viewport == nullptr)
				return;
			viewport->PlatformRequestClose = true;
		}
	}

	// GLFW may dispatch window pos/size events after calling glfwSetWindowPos()/glfwSetWindowSize().
	// However: depending on the platform the callback may be invoked at different time:
	// - on Windows it appears to be called within the glfwSetWindowPos()/glfwSetWindowSize() call
	// - on Linux it is queued and invoked during glfwPollEvents()
	// Because the event doesn't always fire on glfwSetWindowXXX() we use a frame counter tag to only
	// ignore recent glfwSetWindowXXX() calls.
	static void ImGui_ImplGlfw_WindowPosCallback(IWindow* window, int x, int y)
	{
		if (ImGuiViewport* viewport = ImGui::FindViewportByPlatformHandle(window))
		{
			if (IMGUIViewportContext* vd = (IMGUIViewportContext*)viewport->PlatformUserData)
			{
				bool ignore_event = (ImGui::GetFrameCount() <= vd->IgnoreWindowPosEventFrame + 1);
				if (ignore_event)
					return;
			}
			viewport->PlatformRequestMove = true;
		}
	}

	static void ImGui_ImplGlfw_WindowSizeCallback(IWindow* window, int width, int height)
	{
		if (ImGuiViewport* viewport = ImGui::FindViewportByPlatformHandle(window))
		{
			if (viewport == nullptr)
				return;
			if (IMGUIViewportContext* vd = (IMGUIViewportContext*)viewport->PlatformUserData)
			{
				bool ignore_event = (ImGui::GetFrameCount() <= vd->IgnoreWindowSizeEventFrame + 1);
				//data->IgnoreWindowSizeEventFrame = -1;
				if (ignore_event)
					return;
			}
			viewport->PlatformRequestResize = true;
		}
	}


	void DrawFrame(int id)
	{
		ImGui::Begin(("FrameID" + castl::to_string(id)).c_str(), 0, 0);
		ImGui::Text("FrameID %d", ImGui::GetFrameCount());
		ImGui::End();
	}

	void IMGUIContext::CustomTexture(ImVec2 const& offset, ImVec2 const& size, int id)
	{
		IMGUITextureViewContext newWindowHandle{ {}, {}, {offset.x, offset.y, size.x, size.y}, {}, id };
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)ImGui::GetWindowViewport()->PlatformUserData;
		if (pUserData != nullptr)
		{
			newWindowHandle.m_WindowHandle = pUserData->pWindowHandle;
		}
		m_TextureViewContexts.push_back(newWindowHandle);
		ImTextureID texID = (uint64_t)(&m_TextureViewContexts.back());
		ImGui::Image(texID, size, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f));
	}


	void IMGUIContext::DrawView(int id)
	{

		ImGui::SetNextWindowSize(ImVec2(1024, 512), ImGuiCond_FirstUseEver);
		ImGui::Begin("View");

		ImVec2 vMin = ImGui::GetWindowContentRegionMin();
		ImVec2 vMax = ImGui::GetWindowContentRegionMax();

		vMin.x += ImGui::GetWindowPos().x;
		vMin.y += ImGui::GetWindowPos().y;
		vMax.x += ImGui::GetWindowPos().x;
		vMax.y += ImGui::GetWindowPos().y;

		IMGUITextureViewContext newWindowHandle{ {}, {}, {vMin.x, vMin.y, vMax.x - vMin.x, vMax.y - vMin.y}, {}, id };
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)ImGui::GetWindowViewport()->PlatformUserData;
		if (pUserData != nullptr)
		{
			newWindowHandle.m_WindowHandle = pUserData->pWindowHandle;
		}
		m_TextureViewContexts.push_back(newWindowHandle);
		ImTextureID texID = (uint64_t)(&m_TextureViewContexts.back());
		ImGui::Image(texID, ImVec2(vMax.x - vMin.x, vMax.y - vMin.y), ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f));
		ImGui::End();
	}

	// ---------------------------------------------------------------------------------------
	// imgui-docking-sceneview：反向帧回调 + 门控新帧路径（2.1）、docking 默认布局（3.1）、
	// SceneView 显示侧（4.1）与 1.1 spike 的临时显示钩子。
	// ---------------------------------------------------------------------------------------

	bool IMGUIContext::IsDockingFrameGateEnabled()
	{
		return ReadEnvFlag(kDockingFrameGateVariable);
	}

	void IMGUIContext::TraceFramePhase(char const* phase, int callIndex)
	{
		std::string const path = ReadEnvText(kDockingTraceVariable);
		if (path.empty())
		{
			return;
		}
		FILE* file = std::fopen(path.c_str(), "a");
		if (file == nullptr)
		{
			CA_LOG_ERR("IMGUIContext：相位读数文件打不开：{}", path.c_str());
			return;
		}
		std::fprintf(file, "frame=%d call=%d phase=%s\n", ImGui::GetFrameCount(), callIndex, phase);
		std::fclose(file);
	}

	void IMGUIContext::SubmitDockingFrame(int callIndex)
	{
		m_HasDockNode = false;
		if (ReadEnvFlag(kDockingNoDockSpaceVariable))
		{
			// 红态构造（3.1）：整段不提交 —— 之前建过的节点也拆掉，被 dock 的窗口变回浮动窗
			// （只跳过提交的话，窗口会留在不可见节点里、不是"浮动"）。
			if (m_DockSpaceId != 0)
			{
				ImGui::DockBuilderRemoveNode(m_DockSpaceId);
				m_DockSpaceId = 0;
				m_DockCenterNodeId = 0;
				m_DockSceneView2NodeId = 0;
				m_DockLayoutBuilt = false;
			}
			TraceFramePhase("dockspace-skipped", callIndex);
			return;
		}
		ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->WorkPos);
		ImGui::SetNextWindowSize(viewport->WorkSize);
		ImGui::SetNextWindowViewport(viewport->ID);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGuiWindowFlags const hostFlags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar |
			ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoBackground;
		ImGui::Begin(kDockSpaceHostWindow, nullptr, hostFlags);
		ImGui::PopStyleVar(3);
		ImGuiID const dockspaceId = ImGui::GetID(kDockSpaceName);
		m_DockSpaceId = dockspaceId;
		if (!m_DockLayoutBuilt)
		{
			// 默认布局（design D2，DockBuilder 全在 C++）：左侧 25% 放 Hierarchy/Inspector，剩余区域
			// 下方放 Console，上方左侧给 SceneView、右侧给 SceneView2（5.2）。DockBuilder 必须在
			// 被 dock 的窗口首次 Begin 之前跑；首帧建完节点后不再重建（本批不做拖拽布局持久化）。
			ImGui::DockBuilderRemoveNode(dockspaceId);
			ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
			ImGui::DockBuilderSetNodeSize(dockspaceId, viewport->WorkSize);
			ImGuiID center = dockspaceId;
			ImGuiID const left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.25f, nullptr, &center);
			// imgui-asset-browser 2.1 / design D3：底部带从 30% 加到 **55%** —— 底部分左右两个独立节点
			// （Console 左 / 资产浏览器右），30% 时（480 高的测试窗）资产浏览器内容区只有约 109px，
			// 480x320 的网页纹理被压进 109px，资产树行全部叠在一起不可读（4.2 截图实测）；
			// 55% 给内容区约 230px，接近真实编辑器 dock 的 240px 高度，截图能看清目录名与文件名。
			ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.55f, nullptr, &center);
			// imgui-asset-browser 2.1 / design D3：底部再向右拆一个**独立节点**给资产浏览器窗 ——
			// 与 Console 同节点会变成页签（页签只有选中页渲染），独立节点才能两窗同屏可见、截图能同时拍到。
			ImGuiID const bottomRight = ImGui::DockBuilderSplitNode(bottom, ImGuiDir_Right, 0.35f, nullptr, &bottom);
			// 5.2 双 SceneView：中央节点再向右拆一半给 SceneView2。选拆分而不是同节点页签，因为页签
			// 只有选中页窗真的渲染（另一个 `DockTabIsVisible=false`、内容被跳过），两窗各自捕获中心
			// 当帧色就不可行；拆成左右两个子节点后两窗同屏可见、各自独立采样。
			// 中央节点保留 CentralNode 标记（拆分时归"留在原位"的那个子节点），所以没画 SceneView2
			// 时右侧空节点自动隐藏、中央节点照旧占满剩余区域（3.1 的默认布局读数不受影响）。
			ImGuiID right = 0;
			// 注意：返回值是"位于 split 方向"的节点（= out_id_at_dir），不能赋回 center；留在原位的
			// 那个子节点（out_id_at_opposite_dir）才是新的中央节点。
			ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.5f, &right, &center);
			ImGui::DockBuilderDockWindow(kHierarchyWindow, left);
			ImGui::DockBuilderDockWindow(kInspectorWindow, left);
			ImGui::DockBuilderDockWindow(kSceneViewWindow, center);
			ImGui::DockBuilderDockWindow(kSceneView2Window, right);
			ImGui::DockBuilderDockWindow(kConsoleWindow, bottom);
			ImGui::DockBuilderDockWindow(kAssetBrowserWindow, bottomRight);
			ImGui::DockBuilderFinish(dockspaceId);
			m_DockCenterNodeId = center;
			m_DockSceneView2NodeId = right;
			m_DockLayoutBuilt = true;
			CA_LOG("IMGUIContext：默认 docking 布局已建（左侧 Hierarchy/Inspector、上方左 SceneView / 右 SceneView2、"
				"下方 Console 与右侧独立节点的资产浏览器；中央节点 {}、右侧节点 {}、底部资产浏览器节点 {}）",
				static_cast<unsigned int>(center), static_cast<unsigned int>(right),
				static_cast<unsigned int>(bottomRight));
		}
		ImGui::DockSpace(dockspaceId, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);
		ImGui::End();
		if (ImGuiDockNode* node = ImGui::DockBuilderGetNode(m_DockCenterNodeId); node != nullptr)
		{
			m_DockNodeRect = cacore::Rect<float>{ node->Pos.x, node->Pos.y, node->Size.x, node->Size.y };
			m_HasDockNode = true;
		}
		// 5.2：双 SceneView 布局结果（只打一次）。窗口由 C# 在 dockspace 之后才提交，所以这里查到的是
		// 上一帧的状态：两窗都 docked 时把节点矩形与两窗矩形一起写进日志，作为"按名分配结果"的证据。
		if (!m_TwoSceneLayoutLogged)
		{
			ImGuiWindow* sceneWindow = ImGui::FindWindowByName(kSceneViewWindow);
			ImGuiWindow* secondSceneWindow = ImGui::FindWindowByName(kSceneView2Window);
			if (sceneWindow != nullptr && secondSceneWindow != nullptr &&
				sceneWindow->DockIsActive && secondSceneWindow->DockIsActive)
			{
				ImGuiDockNode* centerNode = ImGui::DockBuilderGetNode(m_DockCenterNodeId);
				ImGuiDockNode* secondNode = ImGui::DockBuilderGetNode(m_DockSceneView2NodeId);
				if (centerNode != nullptr && secondNode != nullptr)
				{
					CA_LOG("IMGUIContext：双 SceneView 布局结果（拆分成左右两个子节点、同屏可见，不是同节点页签）—— "
						"SceneView 窗 ({:.0f},{:.0f} {:.0f}x{:.0f})、SceneView2 窗 ({:.0f},{:.0f} {:.0f}x{:.0f})，两窗 docked=1；"
						"中央节点 ({:.0f},{:.0f} {:.0f}x{:.0f})、右侧节点 ({:.0f},{:.0f} {:.0f}x{:.0f})",
						sceneWindow->Pos.x, sceneWindow->Pos.y, sceneWindow->Size.x, sceneWindow->Size.y,
						secondSceneWindow->Pos.x, secondSceneWindow->Pos.y, secondSceneWindow->Size.x,
						secondSceneWindow->Size.y, centerNode->Pos.x, centerNode->Pos.y, centerNode->Size.x,
						centerNode->Size.y, secondNode->Pos.x, secondNode->Pos.y, secondNode->Size.x, secondNode->Size.y);
					m_TwoSceneLayoutLogged = true;
				}
			}
		}
		TraceFramePhase("dockspace", callIndex);
	}

	void IMGUIContext::UpdateDockingFrame()
	{
		m_TextureViewContexts.clear();
		NewFrame();
		ImGuiIO& io = ImGui::GetIO();
		ImGuiViewport* mainViewport = ImGui::GetMainViewport();
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)mainViewport->PlatformUserData;
		int sizeX = 0;
		int sizeY = 0;
		if (pUserData != nullptr && pUserData->pWindowHandle)
		{
			pUserData->pWindowHandle->GetWindowSize(sizeX, sizeY);
		}
		io.DisplaySize = ImVec2(static_cast<float>(sizeX), static_cast<float>(sizeY));
		io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
		ImGui::NewFrame();
		++m_DockingFrameCalls;
		int const callIndex = m_DockingFrameCalls;
		TraceFramePhase("newframe", callIndex);

		// 4.1 拖回兜底：真实输入把浮出的窗口拖回主窗停靠区松手时，当前帧循环下 ImGui 的跨视口停靠
		// 没有触发（窗口跟手移动、无停靠预览、松手不重停靠，platform_viewports 保持 2）。这里记下
		// 「正在被 ImGui 拖动的窗口是不是浮在平台视口里的资产浏览器」；松手时若它仍浮着且鼠标落在
		// 主窗内，就重建默认 docking 布局把它（和其它窗）重新停靠。只在「松手时窗口仍是浮的」时动作
		// ——原生停靠成功时窗口已回主视口，不会重复重建。
		if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
		{
			ImGuiContext* context = ImGui::GetCurrentContext();
			ImGuiViewport* mainViewport = ImGui::GetMainViewport();
			if (context != nullptr && mainViewport != nullptr)
			{
				if (context->MovingWindow != nullptr && context->MovingWindow->Viewport != mainViewport)
				{
					m_FloatingWindowDragActive = true;
					m_FloatingDragWasAsset =
						ImGui::FindWindowByName(kAssetBrowserWindow) == context->MovingWindow;
				}
				if (m_FloatingWindowDragActive && ImGui::IsMouseReleased(0))
				{
					bool const draggedAsset = m_FloatingDragWasAsset;
					m_FloatingWindowDragActive = false;
					m_FloatingDragWasAsset = false;
					bool const insideMain = io.MousePos.x >= mainViewport->Pos.x &&
						io.MousePos.y >= mainViewport->Pos.y &&
						io.MousePos.x < mainViewport->Pos.x + mainViewport->Size.x &&
						io.MousePos.y < mainViewport->Pos.y + mainViewport->Size.y;
					ImGuiWindow* assetWindow = ImGui::FindWindowByName(kAssetBrowserWindow);
					if (draggedAsset && insideMain && assetWindow != nullptr &&
						assetWindow->Viewport != mainViewport)
					{
						m_DockLayoutBuilt = false;
						CA_LOG("IMGUIContext：浮出的资产浏览器在主窗上松手（原生跨视口停靠未触发），"
						       "重建默认 docking 布局把它重新停靠");
					}
				}
			}
		}

		std::string const misplaced = ReadEnvText(kDockingPhaseMisplaceVariable);
		bool const callbackBeforeDockspace = misplaced == "before-dockspace";
		auto invokeCallback = [this, callIndex]() {
			TraceFramePhase("onframe-begin", callIndex);
			// 共享帧号：C# 侧相位行用这个号（C++ 独立标记的一部分，不由 C# 自报）。
			char indexText[24] = {};
			std::snprintf(indexText, sizeof(indexText), "%d", callIndex);
			::SetEnvironmentVariableA(kDockingFrameIndexVariable, indexText);
			if (m_FrameCallback != nullptr)
			{
				m_FrameCallback->OnFrame();
			}
			else if (!m_NoFrameCallbackLogged)
			{
				// 空态（spec：未注册回调 MUST 不崩）：只打一行日志，本帧照样 Render/Draw。
				CA_LOG_ERR("IMGUIContext：门控新帧路径没有注册 IImGuiUI 回调（空态：本帧不画 C# 内容，继续 Render）");
				m_NoFrameCallbackLogged = true;
			}
			TraceFramePhase("onframe-end", callIndex);
		};
		if (callbackBeforeDockspace)
		{
			// 红态构造（2.1）：OnFrame 挪到 dockspace 之前。顺序读数必须判红（相位序列不再是
			// NewFrame → dockspace → OnFrame → Render）。
			invokeCallback();
		}
		SubmitDockingFrame(callIndex);
		if (!callbackBeforeDockspace)
		{
			invokeCallback();
		}
		ImGui::Render();
		TraceFramePhase("render", callIndex);
		if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
		{
			ImGui::UpdatePlatformWindows();
		}
	}

	bool IMGUIContext::GetDockNodeRect(cacore::Rect<float>* outRect) const
	{
		if (outRect == nullptr || m_DockCenterNodeId == 0)
		{
			return false;
		}
		// 每次现查：节点会随窗口尺寸/布局调整变化（构造时记的是快照，读数要的是当前值）。
		ImGuiDockNode* node = ImGui::DockBuilderGetNode(m_DockCenterNodeId);
		if (node == nullptr)
		{
			return false;
		}
		outRect->x = node->Pos.x;
		outRect->y = node->Pos.y;
		outRect->width = node->Size.x;
		outRect->height = node->Size.y;
		return true;
	}

	bool IMGUIContext::GetDockSpaceRootRect(cacore::Rect<float>* outRect) const
	{
		if (outRect == nullptr || m_DockSpaceId == 0)
		{
			return false;
		}
		ImGuiDockNode* node = ImGui::DockBuilderGetNode(m_DockSpaceId);
		if (node == nullptr)
		{
			return false;
		}
		outRect->x = node->Pos.x;
		outRect->y = node->Pos.y;
		outRect->width = node->Size.x;
		outRect->height = node->Size.y;
		return true;
	}

	bool IMGUIContext::GetWindowRect(char const* title, cacore::Rect<float>* outRect) const
	{
		if (title == nullptr || outRect == nullptr)
		{
			return false;
		}
		ImGuiWindow* window = ImGui::FindWindowByName(title);
		if (window == nullptr)
		{
			return false;
		}
		outRect->x = window->Pos.x;
		outRect->y = window->Pos.y;
		outRect->width = window->Size.x;
		outRect->height = window->Size.y;
		return true;
	}

	bool IMGUIContext::IsWindowDocked(char const* title) const
	{
		if (title == nullptr)
		{
			return false;
		}
		ImGuiWindow* window = ImGui::FindWindowByName(title);
		return window != nullptr && window->DockIsActive;
	}

	bool IMGUIContext::GetLastSceneViewContentRect(cacore::Rect<float>* outRect) const
	{
		if (outRect == nullptr || !m_HasLastSceneViewContentRect)
		{
			return false;
		}
		*outRect = m_LastSceneViewContentRect;
		return true;
	}

	bool IMGUIContext::GetSceneViewContentRect(int32_t sceneId, cacore::Rect<float>* outRect) const
	{
		if (outRect == nullptr)
		{
			return false;
		}
		auto const found = m_SceneViewContentRects.find(sceneId);
		if (found == m_SceneViewContentRects.end())
		{
			return false;
		}
		*outRect = found->second;
		return true;
	}

	SceneViewRect IMGUIContext::DrawExternalTextureInCurrentWindow(
		castl::shared_ptr<GPUTexture> const& texture, int32_t sceneId)
	{
		ImVec2 const viewportPos = ImGui::GetMainViewport()->Pos;
		ImVec2 const contentMin = ImGui::GetCursorScreenPos();
		ImVec2 avail = ImGui::GetContentRegionAvail();
		bool const forcedZero = ReadEnvFlag(kDockingZeroSizeVariable);
		if (forcedZero)
		{
			avail = ImVec2(0.0f, 0.0f);
		}
		SceneViewRect rect{ contentMin.x - viewportPos.x, contentMin.y - viewportPos.y, avail.x, avail.y };
		m_LastSceneViewContentRect = cacore::Rect<float>{ rect.x, rect.y, rect.width, rect.height };
		m_HasLastSceneViewContentRect = true;
		// 5.2：每个 scene id 各存一份，双 SceneView 的 C# 自报矩形逐个与独立 oracle 核对。
		m_SceneViewContentRects[sceneId] = m_LastSceneViewContentRect;
		if (avail.x <= 0.0f || avail.y <= 0.0f)
		{
			++m_ZeroSizeSceneViewSkips;
			// 零尺寸显式态（design D5）：具名日志 + 不画 `ImGui::Image`。没有 draw cmd，也就不存在
			// 在显示侧被回退成字体纹理的那条路（MUST NOT 静默绑字体纹理）。
			CA_LOG("IMGUIContext::SceneView：活窗内容区 {}x{}（scene index {}，强制零尺寸={}）—— 显式跳过绘制、不绑字体纹理",
				avail.x, avail.y, sceneId, forcedZero ? 1 : 0);
			return rect;
		}
		IMGUITextureViewContext viewContext{ {}, {}, { contentMin.x, contentMin.y, avail.x, avail.y }, {}, sceneId };
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)ImGui::GetWindowViewport()->PlatformUserData;
		if (pUserData != nullptr)
		{
			viewContext.m_WindowHandle = pUserData->pWindowHandle;
		}
		viewContext.m_ExternalTexture = texture;
		viewContext.m_TextureDescriptor = texture->GetDescriptor();
		m_TextureViewContexts.push_back(viewContext);
		IMGUITextureViewContext* pViewContext = &m_TextureViewContexts.back();
		ImTextureID texID = (uint64_t)(pViewContext);
		ImGui::Image(texID, avail, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f));
		return rect;
	}

	SceneViewRect IMGUIContext::DrawSceneView(castl::string const& title, int32_t id,
		castl::shared_ptr<GPUTexture> const& texture)
	{
		if (title.empty() || texture == nullptr)
		{
			++m_ZeroSizeSceneViewSkips;
			CA_LOG_ERR("IMGUIContext::SceneView：标题为空或外部纹理为空（scene index {}，标题 \"{}\"）—— 本帧显式跳过、不绑字体纹理",
				id, title.c_str());
			return {};
		}
		// 浮动（红态 / 未 dock）时给一个确定尺寸；dock 时被节点尺寸覆盖。
		ImGui::SetNextWindowSize(ImVec2(512.0f, 320.0f), ImGuiCond_FirstUseEver);
		// 多视口测试门控（见 kDockingFloatViewportVariable）：标题命中时把窗口放到主视口外（或内）
		// 并给固定尺寸。**必须放在上面的通用尺寸之后**（SetNextWindowSize 后调用者覆盖先调用者），
		// 否则 `ImGuiCond_FirstUseEver` 会盖掉这里的 `Always`。默认关时这段零行为，生产路径不变。
		std::string const floatWindowTitle = ReadEnvText(kDockingFloatViewportVariable);
		if (!floatWindowTitle.empty() && floatWindowTitle == kSceneViewFloatWindow &&
			floatWindowTitle == title.c_str())
		{
			ImGuiViewport* mainViewport = ImGui::GetMainViewport();
			bool const forceInside = ReadEnvFlag(kDockingFloatInsideVariable);
			ImVec2 const windowPos = forceInside
				? ImVec2(mainViewport->Pos.x + 40.0f, mainViewport->Pos.y + 40.0f)
				: ImVec2(mainViewport->Pos.x + mainViewport->Size.x + 120.0f, mainViewport->Pos.y + 80.0f);
			ImGui::SetNextWindowPos(windowPos, ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(420.0f, 260.0f), ImGuiCond_Always);
		}
		// editor-imgui-shell 交互验收：SceneView 的内容就是一张 1:1 的纹理，**不需要 ImGui 自己的滚动条**；
		// 不关它会和网页纹理里烤进去的滚动条并存（用户实测「滚动条还有两个」）。
		ImGui::Begin(title.c_str(), nullptr, ImGuiWindowFlags_NoScrollbar);
		SceneViewRect const rect = DrawExternalTextureInCurrentWindow(texture, id);
		ImGui::End();
		return rect;
	}

	cacore::Rect<float> IMGUIContext::DrawExternalTextureForSpike(castl::shared_ptr<GPUTexture> const& texture,
		int32_t sceneId, castl::string const& title)
	{
		// 1.1 spike 的临时显示钩子：固定窗口铺满主视口（无标题栏、无 padding），让捕获 RT 的中心
		// 像素就是这张外部纹理的中心。只给 spike 用例用。
		ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->Pos);
		ImGui::SetNextWindowSize(viewport->Size);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGui::Begin(title.c_str(), nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
		SceneViewRect const rect = DrawExternalTextureInCurrentWindow(texture, sceneId);
		ImGui::End();
		ImGui::PopStyleVar();
		return { rect.x, rect.y, rect.width, rect.height };
	}

	SceneViewRect ImGuiBinding::SceneView(castl::string const& title, int32_t id,
		castl::shared_ptr<graphics_backend::GPUTexture> const& tex)
	{
		if (m_Context == nullptr)
		{
			CA_LOG_ERR("ImGuiBinding::SceneView：IMGUIContext 指针未注入（Init 里的 SetContext 没生效）");
			return {};
		}
		return m_Context->DrawSceneView(title, id, tex);
	}

	void ShowExampleAppDockSpace(bool* p_open)
	{
		// READ THIS !!!
		// TL;DR; this demo is more complicated than what most users you would normally use.
		// If we remove all options we are showcasing, this demo would become:
		//     void ShowExampleAppDockSpace()
		//     {
		//         ImGui::DockSpaceOverViewport(ImGui::GetMainViewport());
		//     }
		// In most cases you should be able to just call DockSpaceOverViewport() and ignore all the code below!
		// In this specific demo, we are not using DockSpaceOverViewport() because:
		// - (1) we allow the host window to be floating/moveable instead of filling the viewport (when opt_fullscreen == false)
		// - (2) we allow the host window to have padding (when opt_padding == true)
		// - (3) we expose many flags and need a way to have them visible.
		// - (4) we have a local menu bar in the host window (vs. you could use BeginMainMenuBar() + DockSpaceOverViewport()
		//      in your code, but we don't here because we allow the window to be floating)

		static bool opt_fullscreen = true;
		static bool opt_padding = false;
		static ImGuiDockNodeFlags dockspace_flags = ImGuiDockNodeFlags_None;

		// We are using the ImGuiWindowFlags_NoDocking flag to make the parent window not dockable into,
		// because it would be confusing to have two docking targets within each others.
		ImGuiWindowFlags window_flags = ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoDocking;
		if (opt_fullscreen)
		{
			const ImGuiViewport* viewport = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(viewport->WorkPos);
			ImGui::SetNextWindowSize(viewport->WorkSize);
			ImGui::SetNextWindowViewport(viewport->ID);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
			window_flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
			window_flags |= ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
		}
		else
		{
			dockspace_flags &= ~ImGuiDockNodeFlags_PassthruCentralNode;
		}

		// When using ImGuiDockNodeFlags_PassthruCentralNode, DockSpace() will render our background
		// and handle the pass-thru hole, so we ask Begin() to not render a background.
		if (dockspace_flags & ImGuiDockNodeFlags_PassthruCentralNode)
			window_flags |= ImGuiWindowFlags_NoBackground;

		// Important: note that we proceed even if Begin() returns false (aka window is collapsed).
		// This is because we want to keep our DockSpace() active. If a DockSpace() is inactive,
		// all active windows docked into it will lose their parent and become undocked.
		// We cannot preserve the docking relationship between an active window and an inactive docking, otherwise
		// any change of dockspace/settings would lead to windows being stuck in limbo and never being visible.
		if (!opt_padding)
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGui::Begin("DockSpace Demo", p_open, window_flags);
		if (!opt_padding)
			ImGui::PopStyleVar();

		if (opt_fullscreen)
			ImGui::PopStyleVar(2);

		// Submit the DockSpace
		ImGuiIO& io = ImGui::GetIO();
		if (io.ConfigFlags & ImGuiConfigFlags_DockingEnable)
		{
			ImGuiID dockspace_id = ImGui::GetID("MyDockSpace");
			ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f), dockspace_flags);
		}
		else
		{
			//ShowDockingDisabledMessage();
		}

		if (ImGui::BeginMenuBar())
		{
			if (ImGui::BeginMenu("Options"))
			{
				// Disabling fullscreen would allow the window to be moved to the front of other windows,
				// which we can't undo at the moment without finer window depth/z control.
				ImGui::MenuItem("Fullscreen", NULL, &opt_fullscreen);
				ImGui::MenuItem("Padding", NULL, &opt_padding);
				ImGui::Separator();

				if (ImGui::MenuItem("Flag: NoDockingOverCentralNode", "", (dockspace_flags & ImGuiDockNodeFlags_NoDockingOverCentralNode) != 0)) { dockspace_flags ^= ImGuiDockNodeFlags_NoDockingOverCentralNode; }
				if (ImGui::MenuItem("Flag: NoDockingSplit", "", (dockspace_flags & ImGuiDockNodeFlags_NoDockingSplit) != 0)) { dockspace_flags ^= ImGuiDockNodeFlags_NoDockingSplit; }
				if (ImGui::MenuItem("Flag: NoUndocking", "", (dockspace_flags & ImGuiDockNodeFlags_NoUndocking) != 0)) { dockspace_flags ^= ImGuiDockNodeFlags_NoUndocking; }
				if (ImGui::MenuItem("Flag: NoResize", "", (dockspace_flags & ImGuiDockNodeFlags_NoResize) != 0)) { dockspace_flags ^= ImGuiDockNodeFlags_NoResize; }
				if (ImGui::MenuItem("Flag: AutoHideTabBar", "", (dockspace_flags & ImGuiDockNodeFlags_AutoHideTabBar) != 0)) { dockspace_flags ^= ImGuiDockNodeFlags_AutoHideTabBar; }
				if (ImGui::MenuItem("Flag: PassthruCentralNode", "", (dockspace_flags & ImGuiDockNodeFlags_PassthruCentralNode) != 0, opt_fullscreen)) { dockspace_flags ^= ImGuiDockNodeFlags_PassthruCentralNode; }
				ImGui::Separator();

				if (ImGui::MenuItem("Close", NULL, false, p_open != NULL))
					*p_open = false;
				ImGui::EndMenu();
			}
			//HelpMarker(
			//	"When docking is enabled, you can ALWAYS dock MOST window into another! Try it now!" "\n"
			//	"- Drag from window title bar or their tab to dock/undock." "\n"
			//	"- Drag from window menu button (upper-left button) to undock an entire node (all windows)." "\n"
			//	"- Hold SHIFT to disable docking (if io.ConfigDockingWithShift == false, default)" "\n"
			//	"- Hold SHIFT to enable docking (if io.ConfigDockingWithShift == true)" "\n"
			//	"This demo app has nothing to do with enabling docking!" "\n\n"
			//	"This demo app only demonstrate the use of ImGui::DockSpace() which allows you to manually create a docking node _within_ another window." "\n\n"
			//	"Read comments in ShowExampleAppDockSpace() for more details.");

			ImGui::EndMenuBar();
		}

		ImGui::End();
	}

	IMGUIContext::IMGUIContext() :
		m_ImguiShaderConstantsBuilder("IMGUIConstants"),
		m_ImguiShaderBindingBuilder("IMGUIBinding"),
		p_RenderBackend(nullptr)
	{
		m_ImguiShaderConstantsBuilder
			.Vec4<float>("IMGUIScale_Pos");
		m_ImguiShaderBindingBuilder.ConstantBuffer(m_ImguiShaderConstantsBuilder)
			.Texture2D<float, 4>("FontTexture")
			.SamplerState("FontSampler");
	}

	void IMGUIContext::Init(cacore::IModuleManager* pModuleManager)
	{
		p_RenderBackend = pModuleManager->GetInstance<CRenderBackend>();
		p_WindowSystem = pModuleManager->GetInstance<IWindowSystem>();
		// imgui-docking-sceneview 4.1：SceneView 要回调 IMGUIContext 的显示侧（开窗 / 绑外部纹理 /
		// 记录矩形），绑定实例跟着拿到指针；其余五方法仍是无状态转发。
		m_ImGuiBinding.SetContext(this);

		// imgui-editor-framework 1.2 / design D1：把 IImGui 的实现登记给 CSharpHost —— 与
		// `IResourceRegistry` 在 CSharpHost.cpp 里 `SetInterfaceInstance(...)` 的登记方式同形。
		// C# 侧经 `get_interface_api` 按编号取表 + 取实例；缺了这次登记，取表会因"默认实例不存在"
		// 返回 0（`kBindingPolicies` 缺行时则更早被 ApplyPolicies 判 Unregistered）。
		// 宿主模块不存在时（CoreTests 之类）不登记、只报一行，构建与其它模块不受影响。
		if (auto* pScriptHost = pModuleManager->GetInstance<cs_script::IScriptHost>(); pScriptHost != nullptr)
		{
			pScriptHost->SetInterfaceInstance(kBindingInterfaceIdimgui_display__IImGui, nullptr, &m_ImGuiBinding);
			void* registered = pScriptHost->GetInterfaceInstance(kBindingInterfaceIdimgui_display__IImGui, nullptr);
			CA_LOG("IMGUIContext：IImGui 绑定实例{}（编号 {}；实例地址 {:X}；登记表读数 {:X}）",
				registered == &m_ImGuiBinding ? "已登记" : "未登记",
				kBindingInterfaceIdimgui_display__IImGui,
				reinterpret_cast<uintptr_t>(&m_ImGuiBinding),
				reinterpret_cast<uintptr_t>(registered));
		}
		else
		{
			CA_LOG_ERR("IMGUIContext：IScriptHost 取不到；IImGui 绑定实例未登记（C# 侧取表会失败）");
		}
	}

	void IMGUIContext::Initialize(castl::string const& editorConfigPath
		, castl::shared_ptr<IWindow> const& mainWindowHandle
		, GPUGraph* initializeGraph
	)
	{
		//p_RenderBackend = renderBackend;
		//p_WindowSystem = windowSystem;
		ImGui::CreateContext();
		ImGuiIO& io = ImGui::GetIO();
		io.BackendPlatformUserData = this;
		io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
		io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		io.BackendFlags |= ImGuiBackendFlags_PlatformHasViewports;
		io.BackendFlags |= ImGuiBackendFlags_RendererHasViewports;
		io.ConfigWindowsMoveFromTitleBarOnly = true;
		io.ConfigDockingTransparentPayload = true;

		io.Fonts->AddFontDefault();

		catimer::SetupFonts(editorConfigPath);

		// imgui-editor-framework 2.1（截图核对需要可读中文标签）：默认**不加载**任何额外字体，
		// 生产行为与之前一致；`CASCADED_IMGUI_CJK_FONT` 非空时把系统中文字体按合并模式并入默认字形图集。
		// 取值语义：
		//   - 值本身是存在的字体文件路径（.ttf/.ttc）→ 用它；
		//   - 否则（例如 `CASCADED_IMGUI_CJK_FONT=1`，或外部设的任意非空开关）→ 依次找
		//     simhei.ttf / msyh.ttc / simsun.ttc。
		// 找不到字体时只打一行日志并跳过，**绝不**把非路径值传给 AddFontFromFileTTF（它内部是断言级失败；
		// 2026-11-29 实测：`CASCADED_IMGUI_CJK_FONT=1` 被当成路径 → "Could not load font file!" 崩溃）。
		// 注意这里必须用 Win32 `GetEnvironmentVariableA` 读取：测试在同一进程里用 `SetEnvironmentVariableA`
		// 打开门控，MSVC 的 `std::getenv` 读的是启动时快照的 CRT 环境，看不到运行期写入的值 ——
		// 之前用 `std::getenv` 时门控"看起来没生效"（中文全变 '?'），正是这个原因。
		char cjkFontSetting[512] = {};
		DWORD const cjkFontSettingLength = ::GetEnvironmentVariableA(
			"CASCADED_IMGUI_CJK_FONT", cjkFontSetting, static_cast<DWORD>(sizeof(cjkFontSetting)));
		if (cjkFontSettingLength > 0)
		{
			std::string cjkFontPath;
			std::error_code ignored;
			// 1) 值本身就是存在的字体文件 → 直接用。
			if (std::filesystem::is_regular_file(std::filesystem::path(cjkFontSetting), ignored))
			{
				cjkFontPath = cjkFontSetting;
			}
			else
			{
				// 2) 否则当作开关：找系统里第一份可用的中文字体（黑体是普通 TTF，stb_truetype 直接吃得下；
				//    雅黑/宋体是 TTC，AddFontFromFileTTF 默认取 0 号字面也能用）。
				for (char const* candidate : { "C:/Windows/Fonts/simhei.ttf", "C:/Windows/Fonts/msyh.ttc",
				                              "C:/Windows/Fonts/simsun.ttc" })
				{
					std::error_code candidateError;
					if (std::filesystem::is_regular_file(std::filesystem::path(candidate), candidateError))
					{
						cjkFontPath = candidate;
						break;
					}
				}
			}
			if (cjkFontPath.empty())
			{
				CA_LOG("IMGUIContext：CASCADED_IMGUI_CJK_FONT={} 但没找到可用的中文字体（simhei.ttf / msyh.ttc / "
				       "simsun.ttc），跳过",
				       cjkFontSetting);
			}
			else
			{
				ImFontConfig cjkConfig;
				cjkConfig.MergeMode = true;
				// 字号与默认字体一致（AddFontDefault 用 13px）：合并字体的字形按自己的 SizePixels 烘焙，
				// 但基线/行高取第一个字体的 —— 字号不同会把中文字形的上下沿顶出去。
				//
				// 字形范围：常用简体 2500 字（`GetGlyphRangesChineseSimplifiedCommon`）+ **本批 ImGui 窗标题
				// 固定契约「资产浏览器」显式补入** —— 「浏」（U+6D4F）不在 common 范围里，实测标签页标题
				// 渲成「资产?览器」（4.2 核对记录），补 5 个码点即可，不整块换成 ChineseFull（那会撑爆图集）。
				// 范围数组用 static 保存：`AddFontFromFileTTF` 只存指针，图集 Build 在本函数末尾才读它。
				static ImVector<ImWchar> s_cjkGlyphRanges;
				ImFontGlyphRangesBuilder glyphBuilder;
				glyphBuilder.AddRanges(io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
				glyphBuilder.AddText("资产浏览器");
				glyphBuilder.BuildRanges(&s_cjkGlyphRanges);
				io.Fonts->AddFontFromFileTTF(cjkFontPath.c_str(), 13.0f, &cjkConfig, s_cjkGlyphRanges.Data);
				CA_LOG("IMGUIContext：测试中文字体已并入字形图集（{}；范围=常用简体 + 窗标题「资产浏览器」）",
				       cjkFontPath);
			}
		}

		unsigned char* fontData;
		int texWidth, texHeight;
		// 规范做法：字体位图按 RGBA32 上传 —— `GetTexDataAsRGBA32` 写的是 RGB 恒 255 + A=覆盖率，
		// 所以 Imgui.slang 采样完整 `.rgba` 后，文字输出 = 顶点色 × (1,1,1,覆盖率)（颜色与覆盖率都对）。
		// 早先用 GetTexDataAsAlpha8 + E_R8_UNORM，要靠采样视图的 SingleChannel(eR) 把 R 复制到 RGBA
		// 才能让覆盖率读到 alpha —— 那条链依赖 swizzle 在每个后端都被忠实应用，换成 identity 就白块。
		io.Fonts->GetTexDataAsRGBA32(&fontData, &texWidth, &texHeight);

		m_Fontimage = p_RenderBackend->CreateGPUTexture(GPUTextureDescriptor::Create(texWidth, texHeight
			, ETextureFormat::E_R8G8B8A8_UNORM)
			, ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);;
		m_Fontimage->SetName("FontImage");

		initializeGraph->ScheduleData(m_Fontimage, fontData, texWidth * texHeight * 4);
		initializeGraph->Finalize(m_Fontimage, ETextureAccessType::eSampled);
		IM_FREE(fontData);

		InitImGUIPlatformFunctors();

		ImGuiViewport* main_viewport = ImGui::GetMainViewport();

		PrepareInitViewportContext(main_viewport, mainWindowHandle, true);

		//Register Callbacks
		p_WindowSystem->SetWindowFocusCallback(ImGui_ImplGlfw_WindowFocusCallback);
		p_WindowSystem->SetCursorEnterCallback(ImGui_ImplGlfw_CursorEnterCallback);
		p_WindowSystem->SetCursorPosCallback(ImGui_ImplGlfw_CursorPosCallback);
		p_WindowSystem->SetMouseButtonCallback(ImGui_ImplGlfw_MouseButtonCallback);
		p_WindowSystem->SetScrollCallback(ImGui_ImplGlfw_ScrollCallback);
		p_WindowSystem->SetKeyCallback(ImGui_ImplGlfw_KeyCallback);
		p_WindowSystem->SetCharCallback(ImGui_ImplGlfw_CharCallback);
		p_WindowSystem->SetWindowCloseCallback(ImGui_ImplGlfw_WindowCloseCallback);
		p_WindowSystem->SetWindowPosCallback(ImGui_ImplGlfw_WindowPosCallback);
		p_WindowSystem->SetWindowSizeCallback(ImGui_ImplGlfw_WindowSizeCallback);
	}



	void ImGui_Impl_CreateWindow(ImGuiViewport* viewport)
	{
		auto windowSystem = GetIMGUIContext()->GetWindowSystem();
		auto backend = GetIMGUIContext()->GetRenderBackend();
		auto window = windowSystem->NewWindow(viewport->Size.x, viewport->Size.y, ""
			, false, false
			, (viewport->Flags & ImGuiViewportFlags_NoDecoration) ? false : true
			, (viewport->Flags & ImGuiViewportFlags_TopMost) ? true : false).lock();
		GetIMGUIContext()->PrepareInitViewportContext(viewport, window);
	}

	void ImGui_Impl_DestroyWindow(ImGuiViewport* viewport)
	{
		GetIMGUIContext()->ReleaseViewportContext(viewport);
	}
	void ImGui_Impl_ShowWindow(ImGuiViewport* viewport)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
		pUserData->pWindowHandle->ShowWindow();
	}

	ImVec2 ImGui_Impl_GetWindowPos(ImGuiViewport* viewport)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
		int posX, posY;
		pUserData->pWindowHandle->GetWindowPos(posX, posY);
		return ImVec2((float)posX, (float)posY);
	}


	void ImGui_Impl_SetWindowPos(ImGuiViewport* viewport, ImVec2 pos)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
		pUserData->IgnoreWindowPosEventFrame = ImGui::GetFrameCount();
		pUserData->pWindowHandle->SetWindowPos(pos.x, pos.y);
	}


	ImVec2 ImGui_Impl_GetWindowSize(ImGuiViewport* viewport)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
		pUserData->IgnoreWindowSizeEventFrame = ImGui::GetFrameCount();
		int sizeX, sizeY;
		pUserData->pWindowHandle->GetWindowSize(sizeX, sizeY);
		return ImVec2((float)sizeX, (float)sizeY);
	}

	static void ImGui_Impl_SetWindowSize(ImGuiViewport* viewport, ImVec2 size)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
		pUserData->pWindowHandle->SetWindowSize(size.x, size.y);
	}

	void ImGui_Impl_SetWindowFocus(ImGuiViewport* viewport)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
		pUserData->pWindowHandle->Focus();
	}

	bool ImGui_Impl_GetWindowFocus(ImGuiViewport* viewport)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
		return pUserData->pWindowHandle->GetWindowFocus();
	}

	static bool ImGui_Impl_GetWindowMinimized(ImGuiViewport* viewport)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
		return pUserData->pWindowHandle->GetWindowMinimized();
	}

	static void ImGui_Impl_SetWindowTitle(ImGuiViewport* viewport, const char* title)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
		pUserData->pWindowHandle->SetWindowName(title);
	}

	static void ImGui_Impl_SetWindowAlpha(ImGuiViewport* viewport, float alpha)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
		pUserData->pWindowHandle->SetWindowAlpha(alpha);
	}

	void InitImGUIPlatformFunctors()
	{
		ImGuiIO& io = ImGui::GetIO();
		auto& platform_io = ImGui::GetPlatformIO();
		platform_io.Platform_CreateWindow = ImGui_Impl_CreateWindow;
		platform_io.Platform_DestroyWindow = ImGui_Impl_DestroyWindow;
		platform_io.Platform_ShowWindow = ImGui_Impl_ShowWindow;
		platform_io.Platform_SetWindowPos = ImGui_Impl_SetWindowPos;
		platform_io.Platform_GetWindowPos = ImGui_Impl_GetWindowPos;
		platform_io.Platform_SetWindowSize = ImGui_Impl_SetWindowSize;
		platform_io.Platform_GetWindowSize = ImGui_Impl_GetWindowSize;
		platform_io.Platform_SetWindowFocus = ImGui_Impl_SetWindowFocus;
		platform_io.Platform_GetWindowFocus = ImGui_Impl_GetWindowFocus;
		platform_io.Platform_GetWindowMinimized = ImGui_Impl_GetWindowMinimized;
		platform_io.Platform_SetWindowTitle = ImGui_Impl_SetWindowTitle;
		//platform_io.Platform_RenderWindow = ImGui_ImplGlfw_RenderWindow;
		//platform_io.Platform_SwapBuffers = ImGui_ImplGlfw_SwapBuffers;
	//#if GLFW_HAS_WINDOW_ALPHA
		platform_io.Platform_SetWindowAlpha = ImGui_Impl_SetWindowAlpha;
	//#endif
	//#if GLFW_HAS_VULKAN
	//	platform_io.Platform_CreateVkSurface = ImGui_ImplGlfw_CreateVkSurface;
	//#endif
	}

	void IMGUIContext::Release()
	{
		m_Fontimage = {};
		ImGui::DestroyContext();
	}

	void IMGUIContext::UpdateIMGUI()
	{
		// imgui-docking-sceneview 2.1 / design D1：门控新帧路径（默认关 = 下面原来的 demo 完全不变）。
		if (IsDockingFrameGateEnabled())
		{
			UpdateDockingFrame();
			return;
		}
		m_TextureViewContexts.clear();
		NewFrame();
		auto& io = ImGui::GetIO();

		ImGuiViewport* main_viewport = ImGui::GetMainViewport();
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)main_viewport->PlatformUserData;
		
		int sizeX, sizeY;
		pUserData->pWindowHandle->GetWindowSize(sizeX, sizeY);
		io.DisplaySize = ImVec2(sizeX, sizeY);
		io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);


		ImGui::NewFrame();
		//SRS - ShowDemoWindow() sets its own initial position and size, cannot override here
		bool show = true;
		ShowExampleAppDockSpace(&show);
		//ImGui::ShowDemoWindow();
		DrawView(0);

		catimer::DrawTimerSystemEditor();
		//DrawProfilerHUD();
		//DrawFrame(0);
		//DrawFrame(1);

		ImGui::Render();

		//Multi-Viewport
		if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
		{
			ImGui::UpdatePlatformWindows();
		}
	}

	// imgui-editor-framework 2.1 / design D4：测试用的分帧驱动。与 UpdateIMGUI 的区别只有一件 ——
	// 它不在中间画编辑器 UI，把 `ImGui::NewFrame` 与 `ImGui::Render` 之间的时段留给调用方
	// （宿主 Tick 里的 C# 探针在那里调 IImGui::Begin/Button/Checkbox/End 画自己的窗口）。
	void IMGUIContext::BeginFrameForTest(int width, int height)
	{
		m_TextureViewContexts.clear();
		NewFrame();
		ImGuiIO& io = ImGui::GetIO();
		io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
		io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
		ImGui::NewFrame();
	}

	void IMGUIContext::EndFrameForTest()
	{
		ImGui::Render();
		ImGuiIO& io = ImGui::GetIO();
		if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
		{
			ImGui::UpdatePlatformWindows();
		}
	}

	void IMGUIContext::PrepareDrawData(GPUGraph* pRenderGraph)
	{
		auto& io = ImGui::GetIO();
		m_WindowHandles.clear();
		if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
		{
			ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();
			for (uint32_t i = 0; i < platform_io.Viewports.Size; i++)
			{
				ImGuiViewport* viewport = platform_io.Viewports[i];
				PrepareSingleViewGUIResources(viewport, pRenderGraph);
			}
		}
	}

	void IMGUIContext::Draw(GPUGraph* pRenderGraph, ImageHandle captureTarget)
	{
		auto& io = ImGui::GetIO();
		if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
		{
			ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();
			for (int i = 0; i < platform_io.Viewports.Size; i++)
			{
				ImGuiViewport* viewport = platform_io.Viewports[i];
				// Original single-target capture: only the main viewport (CanHostOtherWindows) draws into
				// the shared main-window-sized RT; a secondary viewport would last-writer-wins + clip wrong.
				bool isMainViewport = (viewport->Flags & ImGuiViewportFlags_CanHostOtherWindows) != 0;
				ImageHandle target = (captureTarget.IsValid() && isMainViewport) ? captureTarget : ImageHandle();
				DrawSingleView(viewport, pRenderGraph, target);
			}
		}
	}

	void IMGUIContext::Draw(GPUGraph* pRenderGraph, castl::vector<ImageHandle> const& captureTargets)
	{
		auto& io = ImGui::GetIO();
		if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
		{
			ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();
			// Drawn viewports consume capture targets 1:1, in the SAME order GetWindowHandles() built
			// m_WindowHandles (both iterate platform_io.Viewports and skip !m_Draw). Track a running
			// "drawn" index so a minimized/empty viewport doesn't shift the alignment.
			size_t drawn = 0;
			for (int i = 0; i < platform_io.Viewports.Size; i++)
			{
				ImGuiViewport* viewport = platform_io.Viewports[i];
				IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
				ImageHandle target;
				if (pUserData->m_Draw && drawn < captureTargets.size())
					target = captureTargets[drawn];
				DrawSingleView(viewport, pRenderGraph, target);
				if (pUserData->m_Draw)
					++drawn;
			}
		}
	}

	void IMGUIContext::LogViewports() const
	{
		auto& io = ImGui::GetIO();
		if (!(io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable))
		{
			std::cerr << "[imgui] ViewportsEnable not set; no platform viewports" << std::endl;
			return;
		}
		ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();
		for (int i = 0; i < platform_io.Viewports.Size; i++)
		{
			ImGuiViewport* viewport = platform_io.Viewports[i];
			IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
			int posX = 0, posY = 0, sizeX = 0, sizeY = 0;
			uint32_t bbW = 0, bbH = 0;
			if (pUserData && pUserData->pWindowHandle)
				pUserData->pWindowHandle->GetWindowPos(posX, posY);
			if (pUserData && pUserData->pWindowHandle)
				pUserData->pWindowHandle->GetWindowSize(sizeX, sizeY);
			if (pUserData && pUserData->pWindowSurface)
			{
				auto const& d = pUserData->pWindowSurface->GetBackbufferDescriptor();
				bbW = d.width; bbH = d.height;
			}
			bool isMain = (viewport->Flags & ImGuiViewportFlags_CanHostOtherWindows) != 0;
			bool minimized = (viewport->Flags & ImGuiViewportFlags_IsMinimized) != 0;
			std::cerr << "[imgui] viewport[" << i << "] main=" << (isMain ? 1 : 0)
				<< " minimized=" << (minimized ? 1 : 0)
				<< " draw=" << (pUserData ? (pUserData->m_Draw ? 1 : 0) : 0)
				<< " imguipos=(" << (int)viewport->Pos.x << "," << (int)viewport->Pos.y << ")"
				<< " imguisize=(" << (int)viewport->Size.x << "," << (int)viewport->Size.y << ")"
				<< " windowpos=(" << posX << "," << posY << ")"
				<< " windowsize=(" << sizeX << "," << sizeY << ")"
				<< " backbuffer=(" << bbW << "x" << bbH << ")" << std::endl;
		}
	}

	void IMGUIContext::NewFrame()
	{
		ImGuiIO& io = ImGui::GetIO();
		ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();
		auto monitorCount = p_WindowSystem->GetMonitorCount();

		platform_io.Monitors.resize(0);
		for (uint32_t i = 0; i < monitorCount; ++i)
		{
			auto monitorHandle = p_WindowSystem->GetMonitor(i);
			ImGuiPlatformMonitor monitor;
			monitor.MainPos = ImVec2(monitorHandle.m_MonitorRect.x, monitorHandle.m_MonitorRect.y);
			monitor.MainSize = ImVec2(monitorHandle.m_MonitorRect.width, monitorHandle.m_MonitorRect.height);
			monitor.WorkPos = ImVec2(monitorHandle.m_WorkAreaRect.x, monitorHandle.m_WorkAreaRect.y);
			monitor.WorkSize = ImVec2(monitorHandle.m_WorkAreaRect.width, monitorHandle.m_WorkAreaRect.height);
			monitor.DpiScale = monitorHandle.m_DPIScale;
			platform_io.Monitors.push_back(monitor);
		}
	}

	void IMGUIContext::PrepareSingleViewGUIResources(ImGuiViewport* viewPort, GPUGraph* renderGraph)
	{
		ImGuiIO& io = ImGui::GetIO();
		glm::vec4 meshScale_Pos = glm::vec4(2.0f / viewPort->Size.x, 2.0f / viewPort->Size.y, viewPort->Pos.x, viewPort->Pos.y);
		ImDrawData* imDrawData = viewPort->DrawData;
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewPort->PlatformUserData;
		pUserData->Reset();

		pUserData->m_Draw = !(viewPort->Flags & ImGuiViewportFlags_IsMinimized);
		if (!pUserData->m_Draw)
		{
			return;
		}

		size_t vertexBufferSize = imDrawData->TotalVtxCount * sizeof(ImDrawVert);
		size_t indexBufferSize = imDrawData->TotalIdxCount * sizeof(ImDrawIdx);

		if ((vertexBufferSize == 0) || (indexBufferSize == 0)) {
			pUserData->m_Draw = false;
		}

		if (!pUserData->m_Draw)
		{
			return;
		}

		m_WindowHandles.push_back(pUserData->pWindowSurface);
		auto shaderArgs = GetRenderBackend()->CreateShaderStruct("ImguiContext");
		pUserData->m_ShaderStruct = shaderArgs;
		shaderArgs->SetValue(CANAME("IMGUIScale_Pos"), meshScale_Pos);
		shaderArgs->SetSampler(CANAME("IMGUITextureSampler"), TextureSamplerDescriptor::LinearClamp());

		auto defaultImageArgs = GetRenderBackend()->CreateShaderStruct("IMGUITextureBinding");
		// 字体纹理是 RGBA32（RGB=255、A=覆盖率），采样视图用 identity（不挂任何单通道 swizzle）：
		// 挂 SingleChannel(eR) 会把 R=255 灌进 alpha，覆盖率恒为满值、白块原样复现。
		defaultImageArgs->SetImage(CANAME("IMGUITexture"), m_Fontimage
			, GPUTextureView::CreateDefaultForSampling(ETextureFormat::E_R8G8B8A8_UNORM));

		pUserData->m_VertexBuffer = BufferHandle("IMGUI Buffer Handle", true);
		pUserData->m_IndexBuffer = BufferHandle("IMGUI Index Buffer Handle", true);
		renderGraph->AllocBuffer(pUserData->m_VertexBuffer, GPUBufferDescriptor::Create(imDrawData->TotalVtxCount, sizeof(ImDrawVert)));
		renderGraph->AllocBuffer(pUserData->m_IndexBuffer, GPUBufferDescriptor::Create(imDrawData->TotalIdxCount, sizeof(ImDrawIdx)));

		//castl::vector<char> vertexData;
		//castl::vector<char> indexData;
		//vertexData.resize(imDrawData->TotalVtxCount * sizeof(ImDrawVert));
		//indexData.resize(imDrawData->TotalIdxCount * sizeof(ImDrawIdx));

		size_t vtxOffset = 0;
		size_t idxOffset = 0;
		for (int n = 0; n < imDrawData->CmdListsCount; n++) {
			const ImDrawList* cmd_list = imDrawData->CmdLists[n];

			//memcpy(vertexData.data() + vtxOffset * sizeof(ImDrawVert), cmd_list->VtxBuffer.Data, cmd_list->VtxBuffer.Size * sizeof(ImDrawVert));
			//memcpy(indexData.data() + idxOffset * sizeof(ImDrawIdx), cmd_list->IdxBuffer.Data, cmd_list->IdxBuffer.Size * sizeof(ImDrawIdx));

			renderGraph->ScheduleData(pUserData->m_VertexBuffer, cmd_list->VtxBuffer.Data, cmd_list->VtxBuffer.Size * sizeof(ImDrawVert), vtxOffset * sizeof(ImDrawVert));
			renderGraph->ScheduleData(pUserData->m_IndexBuffer, cmd_list->IdxBuffer.Data, cmd_list->IdxBuffer.Size * sizeof(ImDrawIdx), idxOffset * sizeof(ImDrawIdx));

			for (int j = 0; j < cmd_list->CmdBuffer.Size; ++j)
			{
				const ImDrawCmd* pcmd = &cmd_list->CmdBuffer[j];
				pUserData->m_IndexDataOffsets.push_back(castl::make_tuple(idxOffset, vtxOffset, pcmd->ElemCount));
				pUserData->m_Sissors.push_back(glm::ivec4(pcmd->ClipRect.x - viewPort->Pos.x, pcmd->ClipRect.y - viewPort->Pos.y, pcmd->ClipRect.z - pcmd->ClipRect.x, pcmd->ClipRect.w - pcmd->ClipRect.y));
				idxOffset += pcmd->ElemCount;
				ImTextureID id = pcmd->GetTexID();
				IMGUITextureViewContext* textureContext = (IMGUITextureViewContext*)id;
				if (textureContext != nullptr)
				{
					// imgui-docking-sceneview 4.1（design D3）：外部 GPUTexture（C# 创建、OnFrame 内
					// 渲好）直接绑成采样纹理 —— 跨图共享同一个纹理对象，**不**在图内 AllocImage，
					// 也不因矩形尺寸改动它。零尺寸的外部纹理根本不会产生这条 draw cmd（SceneView
					// 侧已显式跳过），这里的顺序保证它绝不会被换成字体纹理。
					if (textureContext->m_ExternalTexture != nullptr)
					{
						auto externalImageArgs = GetRenderBackend()->CreateShaderStruct("IMGUITextureBinding");
						externalImageArgs->SetImage(CANAME("IMGUITexture"), textureContext->m_ExternalTexture,
							GPUTextureView::CreateDefaultForSampling(
								textureContext->m_ExternalTexture->GetDescriptor().format));
						pUserData->m_TextureBindings.push_back(externalImageArgs);
					}
					else if (textureContext->m_ViewportRect.width > 0 && textureContext->m_ViewportRect.height > 0)
					{
						//ETextureAccessType::eSampled | ETextureAccessType::eTransferDst | ETextureAccessType::eRT
						textureContext->m_TextureDescriptor = GPUTextureDescriptor::Create(
							(uint32_t)textureContext->m_ViewportRect.width
							, (uint32_t)textureContext->m_ViewportRect.height
							, ETextureFormat::E_R8G8B8A8_UNORM);

						textureContext->m_RenderTarget = ImageHandle("ExtraViewport", true);
						renderGraph->AllocImage(textureContext->m_RenderTarget, textureContext->m_TextureDescriptor);

						auto customImageArgs = GetRenderBackend()->CreateShaderStruct("IMGUITextureBinding");
						customImageArgs->SetImage(CANAME("IMGUITexture"), textureContext->m_RenderTarget, GPUTextureView::CreateDefaultForSampling(textureContext->m_TextureDescriptor.format));
						pUserData->m_TextureBindings.push_back(customImageArgs);
					}
					else
					{
						// 历史 `CustomTexture` 路径的零尺寸分支：显式打日志（不再静默）后回退字体纹理。
						// SceneView 的外部纹理走上面的分支，不会到这里（design D5 的 MUST NOT）。
						CA_LOG("IMGUIContext：纹理视图矩形宽/高<=0（{}x{}，scene index {}）—— 显式跳过内容绘制（历史 CustomTexture 路径回退字体纹理）",
							textureContext->m_ViewportRect.width, textureContext->m_ViewportRect.height,
							textureContext->m_SceneViewIndex);
						pUserData->m_TextureBindings.push_back(defaultImageArgs);
					}
				}
				else
				{
					pUserData->m_TextureBindings.push_back(defaultImageArgs);
				}
			}
			vtxOffset += cmd_list->VtxBuffer.Size;
		}
		//renderGraph->ScheduleData(pUserData->m_VertexBuffer, vertexData.data(), vertexData.size());
		//renderGraph->ScheduleData(pUserData->m_IndexBuffer, indexData.data(), indexData.size());
	}

	VertexInputsDescriptor vertexInputDesc = VertexInputsDescriptor::Create(
		sizeof(ImDrawVert),
		{
			VertexAttribute::Create(offsetof(ImDrawVert, pos), VertexInputFormat::eR32G32_SFloat, "POSITION")
			, VertexAttribute::Create(offsetof(ImDrawVert, uv), VertexInputFormat::eR32G32_SFloat, "TEXCOORD")
			, VertexAttribute::Create(offsetof(ImDrawVert, col), VertexInputFormat::eR8G8B8A8_UNorm, "COLOR")
		}
	);

	void IMGUIContext::DrawSingleView(ImGuiViewport* viewPort, GPUGraph* renderGraph, ImageHandle captureTarget)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewPort->PlatformUserData;
		if (!pUserData->m_Draw)
			return;
		auto backBuffer = p_RenderBackend->GetWindowHandle(pUserData->pWindowHandle);

		// Build the IMGUI pass targeting a given image. It is emitted to the window backbuffer always
		// (so vkQueuePresent / present semaphores stay valid) and, when a capture target is supplied,
		// also to an external offscreen RT that a test harness can Readback — the presented backbuffer
		// has no eTransferSrc usage, so it cannot be a readback source (design D2/D5).
		auto buildViewPass = [&](ImageHandle target) {
			auto renderPass = RenderPass::New(target, AttachmentConfig::Clear())
				.Name(CANAME("IMGUI View"))
				.SetPipelineState({ {}, {}, ColorAttachmentsBlendStates::AlphaTransparent()})
				.SetParam(CANAME("imguiCommon"), pUserData->m_ShaderStruct)
				.SetShaderInfo({"Shaders/Imgui"});

			for (uint32_t i = 0; i < pUserData->m_IndexDataOffsets.size(); ++i)
			{
				auto& sissors = pUserData->m_Sissors[i];
				auto& indexDataOffset = pUserData->m_IndexDataOffsets[i];
				auto bindings = pUserData->m_TextureBindings[i];

				renderPass.DrawCall
				(
					DrawCallBatch::New()
					.SetParam(CANAME("imguiTextureBinding"), bindings)
					.VertexStream(CANAME("ImguiVertexBuf"), vertexInputDesc)
					.DrawCall
					(
						DrawCall::New()
						.SetIndexBuffer(EIndexBufferType::e16, pUserData->m_IndexBuffer, 0)
						.SetVertexBuffer(CANAME("ImguiVertexBuf"), pUserData->m_VertexBuffer)
						.Scissor(sissors.x, sissors.y, sissors.z, sissors.w)
						.DrawIndexed(castl::get<2>(indexDataOffset), 1, castl::get<0>(indexDataOffset), castl::get<1>(indexDataOffset))
					)
				);
			}
			renderGraph->AddPass(renderPass);
		};
		buildViewPass(backBuffer);
		// When a capture target is supplied (per-viewport, sized to THIS window's backbuffer), mirror the
		// same IMGUI pass into it so a test harness can Readback the pixel-accurate content of this window.
		// The readback target must be same-size as the backbuffer — the offset we want to observe is a
		// vertex-positioning artifact in the NDC->framebuffer mapping, and a same-size target reproduces it.
		if (captureTarget.IsValid())
			buildViewPass(captureTarget);
	}



	void IMGUIContext::PrepareInitViewportContext(ImGuiViewport* viewport, castl::shared_ptr<IWindow> const& pWindow, bool mainWindow)
	{
		auto viewportContext = m_ViewportContextPool.Alloc();
		viewportContext->pWindowHandle = pWindow;
		viewportContext->pWindowSurface = p_RenderBackend->GetWindowHandle(pWindow);
		viewportContext->pContext = this;
		viewport->PlatformUserData = viewportContext;
		viewport->PlatformHandle = viewportContext;

		if (!mainWindow)
		{
			ImGui_Impl_SetWindowPos(viewport, viewport->Pos);
			ImGui_Impl_SetWindowSize(viewport, viewport->Size);
		}
	}

	void IMGUIContext::ReleaseViewportContext(ImGuiViewport* viewport)
	{
		IMGUIViewportContext* viewportContext = (IMGUIViewportContext*)viewport->PlatformUserData;
		viewportContext->pWindowHandle->CloseWindow();
		m_ViewportContextPool.Release(viewportContext);
		viewport->PlatformUserData = nullptr;
	}
	
}

CA_MODULE_INSTANCE(imgui_display::IMGUIContext, imgui_display::IMGUIContext, IMGUIContext);