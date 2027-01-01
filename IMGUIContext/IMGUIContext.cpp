#include <GPUTexture.h>
#include <CAWindow/IEmbeddedViewInput.h>
#include <glm/mat4x4.hpp>
#include "IMGUIContext.h"
// DockBuilder* 与窗口矩形读数都在内部头里。
#include <imgui_internal.h>
#include <CaCore/CAKeyCodes.h>
#include <CASTL/CAString.h>
#include <CAWindow/WindowSystem.h>
// editor-agent-control 1.2 / 2.1：agent 三命令的 C++ 侧通道与 WIC PNG 编码（详见两个头文件的注释）。
#include "IMGUIContext/AgentControl.h"
#include "IMGUIContext/PngWic.h"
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
// editor-agent-control 1.2：截图时间戳 / 裁剪的逐行拷贝 / 边界夹取。
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>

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
	static char const* const kGameViewWindow = "Game";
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
	// 资产浏览器窗的标题（C# `CefPanelHost.WindowTitle` 逐字相同）。
	// 必须进下面的 DockBuilder 分配名单，否则 C# 按标题 Begin 出来的只是个浮动窗。默认布局改 Unity 风格后
	// （editor-unity-layout design D1）它与 Console **同节点页签**，默认选中资产页签——页签选中态由
	// 底部节点的 `SelectedTabId` 显式指定，不靠 Begin 顺序兜底。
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

	// editor-agent-control 2.1：agent 读数里的浮点格式化（窗口矩形 / 注入坐标用同一个精度，便于逐字比对）。
	static std::string FormatFloat(float value)
	{
		char text[32] = {};
		std::snprintf(text, sizeof(text), "%.6g", static_cast<double>(value));
		return std::string(text);
	}

	static std::string FormatRect(cacore::Rect<float> const& rect)
	{
		return FormatFloat(rect.x) + "," + FormatFloat(rect.y) + "," + FormatFloat(rect.width) + "," +
			FormatFloat(rect.height);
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

	// Events may be consumed after several physical key changes in one platform pump.
	static void ImGui_ImplGlfw_UpdateKeyModifiers(int mods)
	{
		ImGuiIO& io = ImGui::GetIO();
		io.AddKeyEvent(ImGuiMod_Ctrl, (mods & 2) != 0);
		io.AddKeyEvent(ImGuiMod_Shift, (mods & 1) != 0);
		io.AddKeyEvent(ImGuiMod_Alt, (mods & 4) != 0);
		io.AddKeyEvent(ImGuiMod_Super, (mods & 8) != 0);
	}

	void ImGui_ImplGlfw_KeyCallback(IWindow* window, int keycode, int scancode, int action, int mods)
	{
		if (action != CA_PRESS && action != CA_RELEASE)
			return;

		ImGui_ImplGlfw_UpdateKeyModifiers(mods);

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

		ImGui_ImplGlfw_UpdateKeyModifiers(mods);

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
		bool const projectManagerMode = ReadEnvFlag("CASCADED_EDITOR_PROJECT_MANAGER");
		if (!m_DockLayoutBuilt)
		{
			ImGui::DockBuilderRemoveNode(dockspaceId);
			ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
			ImGui::DockBuilderSetNodeSize(dockspaceId, viewport->WorkSize);
			if (projectManagerMode)
			{
				// Project Manager mode (PROJ-02): single full-viewport host node without the 5-panel editor layout.
				if (ImGuiDockNode* rootNode = ImGui::DockBuilderGetNode(dockspaceId); rootNode != nullptr)
				{
					rootNode->LocalFlags |= ImGuiDockNodeFlags_NoTabBar | ImGuiDockNodeFlags_NoUndocking | ImGuiDockNodeFlags_NoSplit;
				}
				ImGui::DockBuilderDockWindow("Cascaded Project Manager", dockspaceId);
				ImGui::DockBuilderFinish(dockspaceId);
				m_DockCenterNodeId = dockspaceId;
				m_DockSceneView2NodeId = 0;
				m_DockLayoutBuilt = true;
				CA_LOG("IMGUIContext：工程管理器单节点布局已建（全视口宿主 Cascaded Project Manager）");
			}
			else
			{
				// 默认布局（editor-unity-layout design D1，DockBuilder 全在 C++）：Unity 风格 ——
				// 左 25% Hierarchy 通高 → 余量拆右 1/3（= 根宽 25%）Inspector 通高 → 中央拆底 55%
				// 单节点（资产浏览器与 Console 同节点页签）→ 中央余量照旧右侧拆一半给 SceneView2（5.2）。
				// 注意 SplitNode 的比例相对**被拆节点**：直接对余量写 0.25 只得根宽 18.75%，所以右栏写 1/3。
				// DockBuilder 必须在被 dock 的窗口首次 Begin 之前跑；首帧建完节点后不再重建（本批不做布局持久化）。
				ImGuiID center = dockspaceId;
				ImGuiID const left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.25f, nullptr, &center);
				// 右栏：余量的 1/3（= 根宽 0.25，与左栏对称；对称性由测试的左右栏等宽 ±1px 值断言守住）。
				ImGuiID rightColumn = 0;
				ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 1.0f / 3.0f, &rightColumn, &center);
				// 底部单节点：相对中央列 55%（沿用既有值）。资产浏览器与 Console 都 dock 进它 —— 同节点页签。
				ImGuiID bottom = 0;
				ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.55f, &bottom, &center);
				// 5.2 双 SceneView：中央节点再向右拆一半给 SceneView2。选拆分而不是同节点页签，因为页签
				// 只有选中页窗真的渲染（另一个 `DockTabIsVisible=false`、内容被跳过），两窗各自捕获中心
				// 当帧色就不可行；拆成左右两个子节点后两窗同屏可见、各自独立采样。
				// 中央节点保留 CentralNode 标记（拆分时归"留在原位"的那个子节点），所以没画 SceneView2
				// 时右侧空节点自动隐藏、中央节点照旧占满剩余区域（3.1 的默认布局读数不受影响）。
				ImGuiID sceneView2Right = 0;
				// 注意：返回值是"位于 split 方向"的节点（= out_id_at_dir），不能赋回 center；留在原位的
				// 那个子节点（out_id_at_opposite_dir）才是新的中央节点。
				ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.5f, &sceneView2Right, &center);
				ImGui::DockBuilderDockWindow(kHierarchyWindow, left);
				ImGui::DockBuilderDockWindow(kInspectorWindow, rightColumn);
				ImGui::DockBuilderDockWindow(kSceneViewWindow, center);
				ImGui::DockBuilderDockWindow(kGameViewWindow, center);
				ImGui::DockBuilderDockWindow(kSceneView2Window, sceneView2Right);
				ImGui::DockBuilderDockWindow(kConsoleWindow, bottom);
				ImGui::DockBuilderDockWindow(kAssetBrowserWindow, bottom);
				// 默认选中中央节点的 SceneView 页签（ED-04 design D1）：显式写入中央节点 SelectedTabId，
				// 不依赖 BeginOrder 兜底，确保启动默认聚焦 SceneView 而 Game 同节点页签初始隐藏（零冗余渲染）。
				ImGuiID const sceneTabId = ImHashStr("#TAB", 0, ImHashStr(kSceneViewWindow));
				if (ImGuiDockNode* centerNode = ImGui::DockBuilderGetNode(center); centerNode != nullptr)
				{
					centerNode->SelectedTabId = sceneTabId;
				}
				// 默认选中资产页签（design D1 / 对抗验证验收-003）：imgui 1.91.6 没有
				// `DockBuilderSetNodeSelectedTab`；不显式设置时，页签选中由按 BeginOrder 排序后的自动选择决定
				// （实测 1.91.6 的 AutoSelectNewTabs 选中按 BeginOrder 排第一的页签，见本 change 红态②证据：
				// 删掉设置后默认页签会随画窗顺序变）。这里在 `DockBuilderFinish` 之前把底部
				// 节点的 `ImGuiDockNode::SelectedTabId`（imgui_internal.h:1908）显式写成资产窗的页签 ID：
				// 页签 ID = `window->GetID("#TAB")`（imgui_internal.h:2690）= `ImHashStr("#TAB", 0, 窗口 ID)`，
				// 窗口 ID 在窗口尚未 Begin 时也可按名字算出。不许依赖 BeginOrder 兜底。
				ImGuiID const assetTabId = ImHashStr("#TAB", 0, ImHashStr(kAssetBrowserWindow));
				if (ImGuiDockNode* bottomNode = ImGui::DockBuilderGetNode(bottom); bottomNode != nullptr)
				{
					bottomNode->SelectedTabId = assetTabId;
				}
				ImGui::DockBuilderFinish(dockspaceId);
				m_DockCenterNodeId = center;
				m_DockSceneView2NodeId = sceneView2Right;
				m_DockLayoutBuilt = true;
				CA_LOG("IMGUIContext：默认 docking 布局已建（Unity 风格：左 Hierarchy、右 Inspector、中央 SceneView / "
					"SceneView2、底部资产浏览器与 Console 同节点页签且默认选中资产页签；中央节点 {}、SceneView2 右侧节点 {}、"
					"底部页签节点 {}、资产页签 ID {}）",
					static_cast<unsigned int>(center), static_cast<unsigned int>(sceneView2Right),
					static_cast<unsigned int>(bottom), static_cast<unsigned int>(assetTabId));
			}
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
		// editor-agent-control 1.2 / 2.1（design D2 / D3）：agent 三命令的轮询点。放在 `NewFrame` **之前** ——
		// 页签注入必须在新帧开始前进 io 事件队列（design D3 的注入点），上一帧的捕获 RT 也要在开帧前读回。
		// 门控关（或没有请求）时这里只多读一个环境变量：不建 RT、不跑捕获 pass。
		if (IsEditorAgentGateEnabled())
		{
			PublishEditorAgentReady();
			PollAgentChannel();
		}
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
		RebuildFontAtlasIfDirty();
		ImGui::NewFrame();
		// Clear after PollAgentChannel so AnswerAgentQuery reads the completed previous frame's live rects.
		m_SceneViewContentRects.clear();
		++m_DockingFrameCalls;
		int const callIndex = m_DockingFrameCalls;
		TraceFramePhase("newframe", callIndex);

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
			if (m_WebInput && m_WebFrame >= 0 && m_WebFrame != ImGui::GetFrameCount())
			{
				CancelWebInput();
				m_WebInput->SetViewVisible(false);
				m_WebFrame = -1;
			}
			m_ImGuiBinding.EndInputFrame();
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
		// agent 页签注入的探针（editor-agent-control 2.1）：注入那一帧的**帧末**把 ImGui 真实输入状态记进
		// 读数文件（NewFrame 处的 HoveredId 还是上一帧的值，读它等于读错帧）。判据：clicked/down 是否到、
		// HoveredId 是不是目标页签的 TabId、所选 TabBar 的 SelectedTabId 是什么。
		if (m_AgentInjectProbe)
		{
			m_AgentInjectProbe = false;
			ImGuiContext* probeContext = ImGui::GetCurrentContext();
			ImGuiIO& probeIo = ImGui::GetIO();
			ImGuiWindow* probeConsole = ImGui::FindWindowByName(kConsoleWindow);
			ImGuiWindow* probeAsset = ImGui::FindWindowByName(kAssetBrowserWindow);
			std::vector<EditorAgentField> probe;
			probe.emplace_back("agent_probe_clicked", probeIo.MouseClicked[0] ? "1" : "0");
			probe.emplace_back("agent_probe_down", probeIo.MouseDown[0] ? "1" : "0");
			probe.emplace_back("agent_probe_hoveredwindow",
				probeContext != nullptr && probeContext->HoveredWindow != nullptr
					? std::string(probeContext->HoveredWindow->Name)
					: std::string("-"));
			probe.emplace_back("agent_probe_hoveredid",
				probeContext != nullptr ? std::to_string(probeContext->HoveredId) : std::string("0"));
			probe.emplace_back("agent_probe_activeid",
				probeContext != nullptr ? std::to_string(probeContext->ActiveId) : std::string("0"));
			probe.emplace_back("agent_probe_console_tabid",
				probeConsole != nullptr ? std::to_string(probeConsole->TabId) : std::string("0"));
			probe.emplace_back("agent_probe_asset_tabid",
				probeAsset != nullptr ? std::to_string(probeAsset->TabId) : std::string("0"));
			probe.emplace_back("agent_probe_tabbar_selected",
				probeConsole != nullptr && probeConsole->DockNode != nullptr &&
						probeConsole->DockNode->TabBar != nullptr
					? std::to_string(probeConsole->DockNode->TabBar->SelectedTabId)
					: std::string("0"));
			probe.emplace_back("agent_probe_tabbar_next",
				probeConsole != nullptr && probeConsole->DockNode != nullptr &&
						probeConsole->DockNode->TabBar != nullptr
					? std::to_string(probeConsole->DockNode->TabBar->NextSelectedTabId)
					: std::string("0"));
			probe.emplace_back("agent_probe_mouse", FormatFloat(probeIo.MousePos.x) + "," +
				FormatFloat(probeIo.MousePos.y));
			probe.emplace_back("agent_probe_want_capture_mouse", probeIo.WantCaptureMouse ? "1" : "0");
			AppendEditorAgentReadingsLines(probe);
		}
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

	bool IMGUIContext::GetWindowDockNodeId(char const* title, uint32_t* outNodeId) const
	{
		if (title == nullptr || outNodeId == nullptr)
		{
			return false;
		}
		ImGuiWindow* window = ImGui::FindWindowByName(title);
		// `DockNode` 是**当前**节点（页签隐藏时也在，隐不隐藏不影响节点归属），不是本帧兜底分支的自报值。
		if (window == nullptr || window->DockNode == nullptr)
		{
			return false;
		}
		*outNodeId = window->DockNode->ID;
		return true;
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
		castl::shared_ptr<GPUTexture> const& texture, int32_t sceneId, bool fitInside)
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
		ImVec2 drawPos = contentMin;
		ImVec2 drawSize = avail;
		auto const desc = texture->GetDescriptor();
		if (fitInside && desc.width > 0 && desc.height > 0)
		{
			float const texAspect = static_cast<float>(desc.width) / static_cast<float>(desc.height);
			float const availAspect = avail.x / avail.y;
			if (std::abs(texAspect - availAspect) > 0.01f)
			{
				if (availAspect > texAspect)
				{
					drawSize.y = avail.y;
					drawSize.x = (std::min)(avail.x, avail.y * texAspect);
				}
				else
				{
					drawSize.x = avail.x;
					drawSize.y = (std::min)(avail.y, avail.x / texAspect);
				}
				drawPos.x = contentMin.x + (avail.x - drawSize.x) * 0.5f;
				drawPos.y = contentMin.y + (avail.y - drawSize.y) * 0.5f;
				ImGui::SetCursorScreenPos(drawPos);
			}
			m_SceneViewContentRects[sceneId] = cacore::Rect<float>{
				drawPos.x - viewportPos.x, drawPos.y - viewportPos.y, drawSize.x, drawSize.y };
		}
		IMGUITextureViewContext viewContext{ {}, {}, { drawPos.x, drawPos.y, drawSize.x, drawSize.y }, {}, sceneId };
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)ImGui::GetWindowViewport()->PlatformUserData;
		if (pUserData != nullptr)
		{
			viewContext.m_WindowHandle = pUserData->pWindowHandle;
		}
		viewContext.m_ExternalTexture = texture;
		viewContext.m_TextureDescriptor = desc;
		m_TextureViewContexts.push_back(viewContext);
		IMGUITextureViewContext* pViewContext = &m_TextureViewContexts.back();
		ImTextureID texID = (uint64_t)(pViewContext);
		ImGui::Image(texID, drawSize, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f));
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
		// dock-drop-retarget 1.3 / design D4：`Begin` 的返回值就是页签可见性 —— 页签未选中（被并入其它
		// 节点的页签条里但没选中）时为 false，随 `SceneViewRect.visible` 过界给 C#，用于读数与输入隔离。
		if (m_EditorShell) ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
		bool const windowVisible = ImGui::Begin(title.c_str(), nullptr, ImGuiWindowFlags_NoScrollbar);
		if (m_EditorShell) ImGui::PopStyleVar();
		bool const fitInside = (title == kGameViewWindow);
		SceneViewRect rect = DrawExternalTextureInCurrentWindow(texture, id, fitInside);
		rect.visible = windowVisible;
		auto* input = m_EditorShell && m_Modules ? m_Modules->GetInstance<cawindow::IEmbeddedViewInput>() : nullptr;
		if (input && id == input->ViewId())
		{
			auto* data = static_cast<IMGUIViewportContext*>(ImGui::GetWindowViewport()->PlatformUserData);
			auto* owner = data ? data->pWindowHandle.get() : nullptr;
			m_WebInput = input;
			bool const visible = windowVisible && owner && rect.width > 0 && rect.height > 0;
			if (!visible)
			{
				CancelWebInput();
				m_WebFrame = -1;
			}
			input->SetViewVisible(visible);
			if (visible)
			{
				if (owner != m_WebWindow) CancelWebInput();
				m_WebWindowId = ImGui::GetCurrentWindow()->ID;
				m_WebWindow = owner;
				m_WebFrame = ImGui::GetFrameCount();
				int ox, oy; owner->GetWindowPos(ox, oy);
				auto min = ImGui::GetItemRectMin();
				m_WebMin = { min.x - ox, min.y - oy };
				m_WebSize = { rect.width, rect.height };
				if (m_WebInput) m_WebInput->SetInputBounds(m_WebMin.x, m_WebMin.y, rect.width, rect.height);
			}
			rect.pointerEvents = m_WebEventCount;
			rect.wheelEvents = m_WebWheelCount;
		}
		ImGuiIO const& io = ImGui::GetIO();
		bool const hovered = windowVisible && rect.width > 0 && rect.height > 0 && ImGui::IsItemHovered();
		bool const focused = windowVisible && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput;
		ImVec2 const itemMin = ImGui::GetItemRectMin();
		rect.pointerX = io.MousePos.x - itemMin.x;
		rect.pointerY = io.MousePos.y - itemMin.y;
		rect.deltaSeconds = (std::isfinite(io.DeltaTime) && io.DeltaTime > 0.0f)
			? (std::min)(io.DeltaTime, 0.1f) : 0.0f;

		ImGuiStorage* storage = ImGui::GetStateStorage();
		auto drag = [&](ImGuiMouseButton button, char const* key, float& x, float& y, bool startAllowed, bool focusOnStart) -> bool
		{
			ImGuiID const dragId = ImGui::GetID(key);
			if (!windowVisible || !ImGui::IsMouseDown(button))
			{
				storage->SetBool(dragId, false);
				return false;
			}
			if (ImGui::IsMouseClicked(button))
			{
				bool const started = startAllowed;
				storage->SetBool(dragId, started);
				if (started && focusOnStart) ImGui::SetWindowFocus();
				return started;
			}
			if (storage->GetBool(dragId))
			{
				x = io.MouseDelta.x;
				y = io.MouseDelta.y;
				return true;
			}
			return false;
		};

		bool const altDown = io.KeyAlt || ImGui::IsKeyDown(ImGuiKey_LeftAlt) || ImGui::IsKeyDown(ImGuiKey_RightAlt);
		bool const shiftDown = io.KeyShift || ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift);
		bool const ctrlDown = io.KeyCtrl || ImGui::IsKeyDown(ImGuiKey_LeftCtrl) || ImGui::IsKeyDown(ImGuiKey_RightCtrl);

		bool const rightActive = drag(ImGuiMouseButton_Right, "orbit gesture", rect.orbitX, rect.orbitY, hovered, true);
		bool const altOrbitActive = drag(ImGuiMouseButton_Left, "alt orbit gesture", rect.altOrbitX, rect.altOrbitY,
			hovered && altDown && !rightActive, true);
		(void)drag(ImGuiMouseButton_Middle, "pan gesture", rect.panX, rect.panY, hovered, true);
		rect.zoom = (hovered || rightActive) ? io.MouseWheel : 0.0f;

		// Plain left-click pulse (mutually exclusive with Alt+LMB orbit, RMB fly, and drag > 4px).
		ImGuiID const leftClickId = ImGui::GetID("left click gesture");
		ImGuiID const leftClickXId = ImGui::GetID("left click x");
		ImGuiID const leftClickYId = ImGui::GetID("left click y");
		bool leftClicked = false;
		if (!windowVisible)
		{
			storage->SetBool(leftClickId, false);
		}
		else
		{
			if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
			{
				bool const arm = hovered && !altDown && !rightActive && !altOrbitActive;
				storage->SetBool(leftClickId, arm);
				storage->SetFloat(leftClickXId, io.MousePos.x);
				storage->SetFloat(leftClickYId, io.MousePos.y);
			}
			if (storage->GetBool(leftClickId))
			{
				float const dx = io.MousePos.x - storage->GetFloat(leftClickXId);
				float const dy = io.MousePos.y - storage->GetFloat(leftClickYId);
				bool const withinThreshold = (dx * dx + dy * dy <= 16.0f);
				if (altDown || rightActive || altOrbitActive || !withinThreshold)
				{
					storage->SetBool(leftClickId, false);
				}
				else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
				{
					if (hovered) leftClicked = true;
					storage->SetBool(leftClickId, false);
				}
				else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
				{
					storage->SetBool(leftClickId, false);
				}
			}
		}

		// Generic left-button tool drag state (mutually exclusive with Alt+LMB orbit and RMB fly).
		ImGuiID const leftToolId = ImGui::GetID("left tool gesture");
		bool leftPressed = false;
		bool leftDown = false;
		bool leftReleased = false;
		bool cancelPressed = false;
		if (!windowVisible)
		{
			if (storage->GetBool(leftToolId)) cancelPressed = true;
			storage->SetBool(leftToolId, false);
		}
		else
		{
			if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hovered && !altDown && !rightActive && !altOrbitActive)
			{
				storage->SetBool(leftToolId, true);
				ImGui::SetWindowFocus();
				leftPressed = true;
				leftDown = true;
			}
			else if (storage->GetBool(leftToolId))
			{
				if (altDown || rightActive || altOrbitActive || ImGui::IsMouseClicked(ImGuiMouseButton_Right))
				{
					cancelPressed = true;
					storage->SetBool(leftToolId, false);
				}
				else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
				{
					leftReleased = true;
					storage->SetBool(leftToolId, false);
				}
				else
				{
					leftDown = true;
				}
			}
		}

		uint32_t navFlags = kSceneViewNavNone;
		if (hovered) navFlags |= kSceneViewNavHovered;
		if (focused) navFlags |= kSceneViewNavFocused;
		if (rightActive) navFlags |= kSceneViewNavRightHeld;
		if (leftClicked) navFlags |= kSceneViewNavLeftClicked;
		if (leftDown) navFlags |= kSceneViewNavLeftDown;
		if (leftPressed) navFlags |= kSceneViewNavLeftPressed;
		if (leftReleased) navFlags |= kSceneViewNavLeftReleased;

		// Keyboard navigation & generic tool hotkeys strictly gated on !io.WantTextInput.
		if (windowVisible && !io.WantTextInput)
		{
			if (rightActive)
			{
				rect.moveRight = (ImGui::IsKeyDown(ImGuiKey_D) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(ImGuiKey_A) ? 1.0f : 0.0f);
				rect.moveForward = (ImGui::IsKeyDown(ImGuiKey_W) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(ImGuiKey_S) ? 1.0f : 0.0f);
				rect.moveUp = (ImGui::IsKeyDown(ImGuiKey_E) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(ImGuiKey_Q) ? 1.0f : 0.0f);
				if (shiftDown) navFlags |= kSceneViewNavFastModifier;
				if (ctrlDown) navFlags |= kSceneViewNavSlowModifier;
			}
			else if (hovered || focused)
			{
				if (ImGui::IsKeyPressed(ImGuiKey_W, false)) navFlags |= kSceneViewNavToolTranslate;
				if (ImGui::IsKeyPressed(ImGuiKey_E, false)) navFlags |= kSceneViewNavToolRotate;
				if (ImGui::IsKeyPressed(ImGuiKey_R, false)) navFlags |= kSceneViewNavToolScale;
			}
			if ((hovered || focused) && ImGui::IsKeyPressed(ImGuiKey_F, false))
			{
				navFlags |= kSceneViewNavFrameSelectedPressed;
			}
			if ((hovered || focused || leftDown || leftPressed) && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
			{
				cancelPressed = true;
				storage->SetBool(leftToolId, false);
			}
		}
		if (cancelPressed) navFlags |= kSceneViewNavCancelPressed;
		rect.navFlags = navFlags;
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

	void ImGuiBinding::RegisterUtf8Glyphs(std::string_view utf8) const
	{
		if (m_Context != nullptr && !utf8.empty())
		{
			m_Context->EnsureUtf8Glyphs(utf8);
		}
	}

	SceneViewRect ImGuiBinding::SceneView(castl::string const& title, int32_t id,
		castl::shared_ptr<graphics_backend::GPUTexture> const& tex)
	{
		RegisterUtf8Glyphs(title);
		if (m_Context == nullptr)
		{
			CA_LOG_ERR("ImGuiBinding::SceneView：IMGUIContext 指针未注入（Init 里的 SetContext 没生效）");
			return {};
		}
		return m_Context->DrawSceneView(title, id, tex);
	}

	bool IMGUIContext::BeginTopBar(castl::string const& id, float height)
	{
		EnsureUtf8Glyphs(id);
		ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGuiWindowFlags const flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNavFocus;
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
		bool const open = ImGui::BeginViewportSideBar(id.c_str(), viewport, ImGuiDir_Up, height, flags);
		ImGui::PopStyleVar(2);
		return open;
	}

	void IMGUIContext::EndTopBar()
	{
		ImGui::End();
	}

	void IMGUIContext::RequestResetDockLayout()
	{
		m_DockLayoutBuilt = false;
	}

	bool ImGuiBinding::BeginTopBar(castl::string const& id, float height)
	{
		if (m_Context == nullptr) return false;
		return m_Context->BeginTopBar(id, height);
	}

	void ImGuiBinding::EndTopBar()
	{
		if (m_Context != nullptr) m_Context->EndTopBar();
	}

	void ImGuiBinding::RequestResetDockLayout()
	{
		if (m_Context != nullptr) m_Context->RequestResetDockLayout();
	}

	bool ImGuiBinding::KeyChordPressed(int32_t glfwKey, bool ctrl, bool shift, bool alt)
	{
		ImGuiKey const imKey = ImGui_ImplGlfw_KeyToImGuiKey(glfwKey);
		if (imKey == ImGuiKey_None) return false;
		ImGuiIO const& io = ImGui::GetIO();
		bool const ctrlDown = io.KeyCtrl || ImGui::IsKeyDown(ImGuiKey_LeftCtrl) || ImGui::IsKeyDown(ImGuiKey_RightCtrl);
		bool const shiftDown = io.KeyShift || ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift);
		bool const altDown = io.KeyAlt || ImGui::IsKeyDown(ImGuiKey_LeftAlt) || ImGui::IsKeyDown(ImGuiKey_RightAlt);
		bool const superDown = io.KeySuper || ImGui::IsKeyDown(ImGuiKey_LeftSuper) || ImGui::IsKeyDown(ImGuiKey_RightSuper);
		if (superDown || ctrlDown != ctrl || shiftDown != shift || altDown != alt)
			return false;
		return ImGui::IsKeyPressed(imKey, false);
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
		m_Modules = pModuleManager;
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

	static void ApplyEditorStyle(ImGuiStyle& style)
	{
		style.WindowPadding = { 12, 10 };
		style.FramePadding = { 8, 4 };
		style.ItemSpacing = { 7, 6 };
		style.FrameRounding = 3;
		style.TabRounding = 0;
		style.TabBarBorderSize = 0;
		style.TabBarOverlineSize = 2;
		style.DockingSeparatorSize = 3;
		style.ScrollbarSize = 9;
		style.SeparatorTextBorderSize = 1;
		style.SeparatorTextPadding = { 0, 4 };
		style.WindowBorderSize = 0;

		const ImColor panel(35, 38, 40), bar(27, 30, 32), edge(61, 67, 69);
		const ImColor field(46, 51, 53), hover(57, 65, 65), selected(50, 76, 72), accent(115, 204, 179);
		auto* c = style.Colors;
		c[ImGuiCol_Text] = ImColor(229, 233, 231);
		c[ImGuiCol_TextDisabled] = ImColor(157, 168, 165);
		c[ImGuiCol_WindowBg] = c[ImGuiCol_ChildBg] = c[ImGuiCol_PopupBg] = panel;
		c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = bar;
		c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmed] = bar;
		c[ImGuiCol_TabSelected] = c[ImGuiCol_TabDimmedSelected] = panel;
		c[ImGuiCol_TabSelectedOverline] = accent;
		c[ImGuiCol_TabDimmedSelectedOverline] = edge;
		c[ImGuiCol_Border] = c[ImGuiCol_Separator] = edge;
		c[ImGuiCol_Button] = c[ImGuiCol_FrameBg] = field;
		c[ImGuiCol_ButtonHovered] = c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_TabHovered] = hover;
		c[ImGuiCol_Header] = c[ImGuiCol_HeaderActive] = c[ImGuiCol_ButtonActive] = selected;
		c[ImGuiCol_HeaderHovered] = hover;
		c[ImGuiCol_FrameBgActive] = c[ImGuiCol_TextSelectedBg] = selected;
		c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SeparatorActive] = c[ImGuiCol_CheckMark] = accent;
		c[ImGuiCol_NavCursor] = accent;
		c[ImGuiCol_DockingPreview] = ImColor(115, 204, 179, 100);
		c[ImGuiCol_ScrollbarBg] = bar;
		c[ImGuiCol_ScrollbarGrab] = edge;
		c[ImGuiCol_ScrollbarGrabHovered] = c[ImGuiCol_ScrollbarGrabActive] = hover;
	}

	void IMGUIContext::Initialize(castl::string const&
		, castl::shared_ptr<IWindow> const& mainWindowHandle
		, GPUGraph* initializeGraph, ShaderInfo const& uiShader
	)
	{
		if (!p_RenderBackend || !p_WindowSystem)
			throw std::runtime_error("IMGUIContext::Initialize requires linked RenderBackend and WindowSystem");
		if (!mainWindowHandle)
			throw std::invalid_argument("IMGUIContext::Initialize requires a non-null mainWindowHandle");
		if (!initializeGraph)
			throw std::invalid_argument("IMGUIContext::Initialize requires a non-null initializeGraph");
		m_UiShader = uiShader;
		auto ui = graphics_backend::ShaderReference::Parse(uiShader.path.Get());
		m_UiParams = ui.Qualify("ImguiContext");
		m_TextureParams = ui.Qualify("IMGUITextureBinding");
		if (!GetRenderBackend()->FindShaderRootStructData(uiShader.path) ||
			!GetRenderBackend()->FindShaderStructData(m_UiParams) || !GetRenderBackend()->FindShaderStructData(m_TextureParams))
			throw std::runtime_error("Incomplete ImGui shader: " + uiShader.path.string());
		//p_WindowSystem = windowSystem;
		if (m_OwnedContext) Release();
		m_OwnedContext = ImGui::CreateContext();
		try
		{
		ImGui::SetCurrentContext(m_OwnedContext);
		ImGuiIO& io = ImGui::GetIO();
		io.BackendPlatformUserData = this;
		io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
		io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		io.BackendFlags |= ImGuiBackendFlags_PlatformHasViewports;
		io.BackendFlags |= ImGuiBackendFlags_RendererHasViewports;
		io.ConfigWindowsMoveFromTitleBarOnly = true;
		io.ConfigDockingTransparentPayload = true;

		m_EditorShell = _stricmp(ReadEnvText("CASCADED_EDITOR_UI").c_str(), "imgui") == 0;
		m_FontSize = m_EditorShell ? 15.0f : 13.0f;
		if (m_EditorShell) ApplyEditorStyle(ImGui::GetStyle());
		std::error_code segoeErr;
		m_UseSegoeBaseFont = m_EditorShell && std::filesystem::is_regular_file("C:/Windows/Fonts/segoeui.ttf", segoeErr);

		// 编辑器始终合并中文字体。其它宿主可以用 CASCADED_IMGUI_CJK_FONT 显式启用。
		m_CjkFontPath.clear();
		m_ExtraDynamicCodepoints.clear();
		m_FontAtlasDirty = false;
		m_FontUploadPending = false;
		m_DynamicGlyphCapLogged = false;
		m_PendingFontPixels.clear();
		m_PendingFontWidth = 0;
		m_PendingFontHeight = 0;
		m_FontAtlasRebuildCount = 0;
		char cjkFontSetting[512] = {};
		DWORD const cjkFontSettingLength = ::GetEnvironmentVariableA(
			"CASCADED_IMGUI_CJK_FONT", cjkFontSetting, static_cast<DWORD>(sizeof(cjkFontSetting)));
		if (m_EditorShell || cjkFontSettingLength > 0)
		{
			std::error_code ignored;
			if (std::filesystem::is_regular_file(std::filesystem::path(cjkFontSetting), ignored))
			{
				m_CjkFontPath = cjkFontSetting;
			}
			else
			{
				for (char const* candidate : { "C:/Windows/Fonts/msyh.ttc", "C:/Windows/Fonts/simhei.ttf",
				                              "C:/Windows/Fonts/simsun.ttc" })
				{
					std::error_code candidateError;
					if (std::filesystem::is_regular_file(std::filesystem::path(candidate), candidateError))
					{
						m_CjkFontPath = candidate;
						break;
					}
				}
			}
			if (m_CjkFontPath.empty())
			{
				CA_LOG("IMGUIContext：CASCADED_IMGUI_CJK_FONT={} 但没找到可用的中文字体（simhei.ttf / msyh.ttc / "
				       "simsun.ttc），跳过",
				       cjkFontSetting);
			}
		}

		unsigned char* fontData = nullptr;
		int texWidth = 0, texHeight = 0;
		BuildFontAtlasData(io, &fontData, &texWidth, &texHeight);
		m_FontAtlasWidth = texWidth;
		m_FontAtlasHeight = texHeight;

		m_Fontimage = p_RenderBackend->CreateGPUTexture(GPUTextureDescriptor::Create(texWidth, texHeight
			, ETextureFormat::E_R8G8B8A8_UNORM)
			, ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);;
		m_Fontimage->SetName("FontImage");

		initializeGraph->ScheduleData(m_Fontimage, fontData, texWidth * texHeight * 4);
		initializeGraph->Finalize(m_Fontimage, ETextureAccessType::eSampled);
		// ScheduleData copies the pixels. The atlas still owns the original allocation.
		io.Fonts->ClearTexData();

		InitImGUIPlatformFunctors();

		ImGuiViewport* main_viewport = ImGui::GetMainViewport();

		PrepareInitViewportContext(main_viewport, mainWindowHandle, true);

		//Register Callbacks
		m_LegacyInputCallbacks = !dynamic_cast<WindowInputEndpoint*>(mainWindowHandle.get());
		if (m_LegacyInputCallbacks)
		{
			p_WindowSystem->SetWindowFocusCallback(ImGui_ImplGlfw_WindowFocusCallback);
			p_WindowSystem->SetCursorEnterCallback(ImGui_ImplGlfw_CursorEnterCallback);
			p_WindowSystem->SetCursorPosCallback(ImGui_ImplGlfw_CursorPosCallback);
			p_WindowSystem->SetMouseButtonCallback(ImGui_ImplGlfw_MouseButtonCallback);
			p_WindowSystem->SetScrollCallback(ImGui_ImplGlfw_ScrollCallback);
			p_WindowSystem->SetKeyCallback(ImGui_ImplGlfw_KeyCallback);
			p_WindowSystem->SetCharCallback(ImGui_ImplGlfw_CharCallback);
		}
		p_WindowSystem->SetWindowCloseCallback(ImGui_ImplGlfw_WindowCloseCallback);
		p_WindowSystem->SetWindowPosCallback(ImGui_ImplGlfw_WindowPosCallback);
		p_WindowSystem->SetWindowSizeCallback(ImGui_ImplGlfw_WindowSizeCallback);
		}
		catch (...)
		{
			Release();
			throw;
		}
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
		if (!viewport) return;
		if (auto* data = static_cast<IMGUIViewportContext*>(viewport->PlatformUserData))
		{
			if (data->pContext)
				data->pContext->ReleaseViewportContext(viewport);
		}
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
		int sizeX, sizeY;
		pUserData->pWindowHandle->GetWindowSize(sizeX, sizeY);
		return ImVec2((float)sizeX, (float)sizeY);
	}

	static void ImGui_Impl_SetWindowSize(ImGuiViewport* viewport, ImVec2 size)
	{
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewport->PlatformUserData;
		pUserData->IgnoreWindowSizeEventFrame = ImGui::GetFrameCount();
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
		if (!m_OwnedContext) return;
		auto* previous = ImGui::GetCurrentContext();
		auto* owned = m_OwnedContext;
		m_OwnedContext = nullptr;
		ImGui::SetCurrentContext(owned);
		m_FrameCallback = nullptr;
		CancelWebInput();
		m_WebInput = nullptr;
		if (p_WindowSystem)
		{
			if (m_LegacyInputCallbacks)
			{
				p_WindowSystem->SetWindowFocusCallback({});
				p_WindowSystem->SetCursorEnterCallback({});
				p_WindowSystem->SetCursorPosCallback({});
				p_WindowSystem->SetMouseButtonCallback({});
				p_WindowSystem->SetScrollCallback({});
				p_WindowSystem->SetKeyCallback({});
				p_WindowSystem->SetCharCallback({});
			}
			p_WindowSystem->SetWindowCloseCallback({});
			p_WindowSystem->SetWindowPosCallback({});
			p_WindowSystem->SetWindowSizeCallback({});
		}
		m_LegacyInputCallbacks = false;
		for (auto* viewport : ImGui::GetPlatformIO().Viewports)
		{
			if (!viewport) continue;
			auto* data = static_cast<IMGUIViewportContext*>(viewport->PlatformUserData);
			if (data && data->pWindowHandle)
				if (auto* endpoint = dynamic_cast<WindowInputEndpoint*>(data->pWindowHandle.get())) endpoint->inputSink = nullptr;
		}
		m_Fontimage = {};
		m_PendingFontPixels.clear();
		m_PendingFontWidth = 0;
		m_PendingFontHeight = 0;
		m_FontUploadPending = false;
		m_FontAtlasDirty = false;
		m_ExtraDynamicCodepoints.clear();
		m_CjkGlyphRanges.clear();
		m_AgentCaptureTexture.reset();
		m_TextureViewContexts.clear();
		m_WindowHandles.clear();
		ImGui::GetIO().BackendPlatformUserData = nullptr;
		// DestroyContext dispatches Platform_DestroyWindow, including the main viewport.
		ImGui::DestroyContext(owned);
		if (previous != owned) ImGui::SetCurrentContext(previous);
		if (p_RenderBackend)
		{
			try { p_RenderBackend->WaitIdle(); } catch (...) {}
		}
		CA_ASSERT(m_ViewportContextPool.IsEmpty(), "ImGui viewport pool still in use after shutdown");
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


		RebuildFontAtlasIfDirty();
		ImGui::NewFrame();
		//SRS - ShowDemoWindow() sets its own initial position and size, cannot override here
		bool show = true;
		ShowExampleAppDockSpace(&show);
		//ImGui::ShowDemoWindow();
		DrawView(0);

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
	void IMGUIContext::EnsureUtf8Glyphs(std::string_view utf8)
	{
		if (m_CjkFontPath.empty() || utf8.empty() || ImGui::GetCurrentContext() == nullptr)
		{
			return;
		}
		ImFont* font = ImGui::GetFont();
		if (font == nullptr && ImGui::GetIO().Fonts && ImGui::GetIO().Fonts->Fonts.Size > 0)
		{
			font = ImGui::GetIO().Fonts->Fonts[0];
		}
		size_t i = 0;
		size_t const len = utf8.size();
		while (i < len)
		{
			unsigned char const b0 = static_cast<unsigned char>(utf8[i]);
			if (b0 < 0x80u)
			{
				++i;
				continue;
			}
			uint32_t cp = 0;
			size_t adv = 1;
			if ((b0 & 0xE0u) == 0xC0u && i + 1 < len)
			{
				unsigned char const b1 = static_cast<unsigned char>(utf8[i + 1]);
				if ((b1 & 0xC0u) == 0x80u)
				{
					cp = ((static_cast<uint32_t>(b0 & 0x1Fu) << 6) | static_cast<uint32_t>(b1 & 0x3Fu));
					adv = 2;
				}
			}
			else if ((b0 & 0xF0u) == 0xE0u && i + 2 < len)
			{
				unsigned char const b1 = static_cast<unsigned char>(utf8[i + 1]);
				unsigned char const b2 = static_cast<unsigned char>(utf8[i + 2]);
				if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u)
				{
					cp = ((static_cast<uint32_t>(b0 & 0x0Fu) << 12) |
					      (static_cast<uint32_t>(b1 & 0x3Fu) << 6) |
					      static_cast<uint32_t>(b2 & 0x3Fu));
					adv = 3;
				}
			}
			else if ((b0 & 0xF8u) == 0xF0u && i + 3 < len)
			{
				unsigned char const b1 = static_cast<unsigned char>(utf8[i + 1]);
				unsigned char const b2 = static_cast<unsigned char>(utf8[i + 2]);
				unsigned char const b3 = static_cast<unsigned char>(utf8[i + 3]);
				if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u)
				{
					cp = ((static_cast<uint32_t>(b0 & 0x07u) << 18) |
					      (static_cast<uint32_t>(b1 & 0x3Fu) << 12) |
					      (static_cast<uint32_t>(b2 & 0x3Fu) << 6) |
					      static_cast<uint32_t>(b3 & 0x3Fu));
					adv = 4;
				}
			}
			i += adv;
			if (cp < 0x80u || (cp >= 0xD800u && cp <= 0xDFFFu) || cp > static_cast<uint32_t>(IM_UNICODE_CODEPOINT_MAX))
			{
				continue;
			}
			ImWchar const wc = static_cast<ImWchar>(cp);
			if (font != nullptr && font->FindGlyphNoFallback(wc) != nullptr)
			{
				continue;
			}
			if (m_ExtraDynamicCodepoints.find(cp) != m_ExtraDynamicCodepoints.end())
			{
				continue;
			}
			if (m_ExtraDynamicCodepoints.size() >= kMaxDynamicGlyphs)
			{
				if (!m_DynamicGlyphCapLogged)
				{
					CA_LOG("IMGUIContext：动态字形缓存达到上限 {}，忽略后续新增生僻码点", kMaxDynamicGlyphs);
					m_DynamicGlyphCapLogged = true;
				}
				continue;
			}
			m_ExtraDynamicCodepoints.insert(cp);
			m_FontAtlasDirty = true;
		}
	}

	void IMGUIContext::BuildFontAtlasData(ImGuiIO& io, unsigned char** outPixels, int* outWidth, int* outHeight)
	{
		if (!m_UseSegoeBaseFont || !io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/segoeui.ttf", m_FontSize))
		{
			ImFontConfig fallback;
			fallback.SizePixels = m_FontSize;
			io.Fonts->AddFontDefault(&fallback);
		}
		if (!m_CjkFontPath.empty())
		{
			ImFontConfig cjkConfig;
			cjkConfig.MergeMode = true;
			static char const* const kEditorUiExtraGlyphs =
				"资产浏览器层级列表选择对象视口等待场景就绪日志未接入"
				"工程管理器最近新建模板切换导出删除刷新路径覆盖音效物理"
				"夹误称父目勾功返回退页签搜索过滤清理失效记录已有拉起"
				"创建打开取消保存放弃改动确认警告错态进行中完成功失"
				"任会其再务名否命安定所脚至话"
				"下个交共学拟方时显更机构标校状界着示色译非验"
				"一不与中为也于产以件位作例保修值做停先入全关兼内册写冲击函切初到前加动包匹单占双取口句另只可号后含启器围图在场型壳复外失始字存实容寸对少就尺尾局层嵌工已布常并底建开异弃式引当录径待必恢戏或打找择按换撤擎收改放数文新旋无是景暂有期未本板柄染根格模止正步没法注浏消添渲游源版独玩理用留登的相确移程空突窗立端符等管类糖纹线组结继绪续编缩缺网置能自节范菜行表视览认记试请读象败资路转辑输过运选通部配重销闭间限除面顶项须默预"
				"编辑撤销重做复制删除空实体名称变换脚本启用移除缺少"
				"三且世代信则化原参及合同吸处套姿子将崩库应形息意拒拖持挂据控整断来树此段溃点环禁离系绝联脱角解设调越跳身还释链问附题颜"
				"串元分剪匀叠四地均坐奇差得截提欧求生矩精规轴逆量阵降"
				"准发受向增备宽尔尚屏属度护报指摘既条析盘穿终裁要超高"
				"Δ使偏像坏好批损操支直该速镜果浮排集诊核心仅允泛宽块序现许性采装制告丢区缓冲检绑令执"
				"万上主久争优公剖即卸右响境如客宿峰左帧影循微快总户拆柱栈样比池泵活流测深灰照百监瞬算紫统绿耗落蓝计跃踪轨载连迹追逐遥遵锁键阶雅零需"
				"·—…（）【】《》：；，。？！、⚠";
			ImFontGlyphRangesBuilder glyphBuilder;
			glyphBuilder.AddRanges(io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
			glyphBuilder.AddText(kEditorUiExtraGlyphs);
			for (uint32_t cp : m_ExtraDynamicCodepoints)
			{
				glyphBuilder.AddChar(static_cast<ImWchar>(cp));
			}
			m_CjkGlyphRanges.clear();
			glyphBuilder.BuildRanges(&m_CjkGlyphRanges);
			io.Fonts->AddFontFromFileTTF(m_CjkFontPath.c_str(), m_FontSize, &cjkConfig, m_CjkGlyphRanges.Data);
			if (m_ExtraDynamicCodepoints.empty())
			{
				CA_LOG("IMGUIContext：中文字体已并入字形图集（{}；范围=常用简体 + kEditorUiExtraGlyphs）",
				       m_CjkFontPath);
			}
		}
		io.Fonts->GetTexDataAsRGBA32(outPixels, outWidth, outHeight);
	}

	void IMGUIContext::RebuildFontAtlasIfDirty()
	{
		if (!m_FontAtlasDirty || m_CjkFontPath.empty() || ImGui::GetCurrentContext() == nullptr)
		{
			return;
		}
		ImGuiIO& io = ImGui::GetIO();
		io.Fonts->Clear();
		unsigned char* fontData = nullptr;
		int texWidth = 0, texHeight = 0;
		BuildFontAtlasData(io, &fontData, &texWidth, &texHeight);
		size_t const byteCount = static_cast<size_t>(texWidth) * static_cast<size_t>(texHeight) * 4u;
		m_PendingFontPixels.assign(fontData, fontData + byteCount);
		m_PendingFontWidth = texWidth;
		m_PendingFontHeight = texHeight;
		m_FontAtlasWidth = texWidth;
		m_FontAtlasHeight = texHeight;
		io.Fonts->ClearTexData();
		m_FontUploadPending = true;
		m_FontAtlasDirty = false;
		++m_FontAtlasRebuildCount;
		CA_LOG("IMGUIContext：按需动态重建字形图集 #{}（{}x{}，动态码点={}）",
		       m_FontAtlasRebuildCount, texWidth, texHeight, m_ExtraDynamicCodepoints.size());
	}

	void IMGUIContext::UploadPendingFontAtlas(GPUGraph* pRenderGraph)
	{
		if (!m_FontUploadPending || pRenderGraph == nullptr || p_RenderBackend == nullptr ||
		    m_PendingFontWidth <= 0 || m_PendingFontHeight <= 0 || m_PendingFontPixels.empty())
		{
			return;
		}
		auto newFontImage = p_RenderBackend->CreateGPUTexture(
			GPUTextureDescriptor::Create(
				static_cast<uint32_t>(m_PendingFontWidth),
				static_cast<uint32_t>(m_PendingFontHeight),
				ETextureFormat::E_R8G8B8A8_UNORM),
			ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);
		newFontImage->SetName("FontImage");
		pRenderGraph->ScheduleData(newFontImage, m_PendingFontPixels.data(), m_PendingFontPixels.size());
		pRenderGraph->Finalize(newFontImage, ETextureAccessType::eSampled);
		m_Fontimage = std::move(newFontImage);
		m_PendingFontPixels.clear();
		m_PendingFontPixels.shrink_to_fit();
		m_PendingFontWidth = 0;
		m_PendingFontHeight = 0;
		m_FontUploadPending = false;
	}

	void IMGUIContext::BeginFrameForTest(int width, int height)
	{
		m_TextureViewContexts.clear();
		NewFrame();
		ImGuiIO& io = ImGui::GetIO();
		io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
		io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
		RebuildFontAtlasIfDirty();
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
		UploadPendingFontAtlas(pRenderGraph);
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
				// editor-agent-control 1.2（design D2）：请求帧把主视口的同一份绘制数据**额外**镜像进捕获 RT
				// （既有镜像入口 `Draw(GPUGraph*, ImageHandle)` 就是这张 RT 的喂入口）。调用方已经给了捕获目标
				// （Present 证明路径）时不动它；`selftest=wrong-src` 故意不给 —— 源选择分支取空句柄、RT 不被
				// 镜像，红态因此可判红。
				if (isMainViewport && m_AgentCaptureArmed && !captureTarget.IsValid() && !m_AgentCaptureWrongSource &&
					m_AgentCaptureTexture != nullptr)
				{
					target = ImageHandle(m_AgentCaptureTexture);
				}
				DrawSingleView(viewport, pRenderGraph, target);
				if (isMainViewport && m_AgentCaptureArmed)
				{
					// 镜像已提交给本帧的图：下一帧开头读回（读回要求图已执行完，见 CompleteAgentScreenshot）。
					m_AgentCaptureArmed = false;
					m_AgentCaptureAwaiting = true;
					m_AgentCaptureMirrored = target.IsValid();
					RecordAgentCaptureRect(m_AgentCaptureMirrored);
				}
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
		if (platform_io.Monitors.empty())
		{
			ImGuiPlatformMonitor fallback;
			int wx = 0, wy = 0, ww = 1280, wh = 720;
			if (ImGuiViewport* mainVp = ImGui::GetMainViewport())
			{
				if (auto* vpData = static_cast<IMGUIViewportContext*>(mainVp->PlatformUserData);
				    vpData != nullptr && vpData->pWindowHandle)
				{
					vpData->pWindowHandle->GetWindowPos(wx, wy);
					vpData->pWindowHandle->GetWindowSize(ww, wh);
				}
			}
			if (ww <= 0) ww = 1280;
			if (wh <= 0) wh = 720;
			fallback.MainPos = ImVec2(static_cast<float>(wx), static_cast<float>(wy));
			fallback.MainSize = ImVec2(static_cast<float>(ww), static_cast<float>(wh));
			fallback.WorkPos = fallback.MainPos;
			fallback.WorkSize = fallback.MainSize;
			fallback.DpiScale = 1.0f;
			platform_io.Monitors.push_back(fallback);
		}
	}

	void IMGUIContext::PrepareSingleViewGUIResources(ImGuiViewport* viewPort, GPUGraph* renderGraph)
	{
		ImGuiIO& io = ImGui::GetIO();
		ImDrawData* imDrawData = viewPort->DrawData;
		IMGUIViewportContext* pUserData = (IMGUIViewportContext*)viewPort->PlatformUserData;
		pUserData->Reset();

		pUserData->m_Draw = !(viewPort->Flags & ImGuiViewportFlags_IsMinimized)
			&& viewPort->Size.x > 0.0f && viewPort->Size.y > 0.0f
			&& imDrawData != nullptr;
		if (!pUserData->m_Draw)
		{
			return;
		}
		glm::vec4 meshScale_Pos = glm::vec4(2.0f / viewPort->Size.x, 2.0f / viewPort->Size.y, viewPort->Pos.x, viewPort->Pos.y);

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
		auto shaderArgs = GetRenderBackend()->CreateShaderStruct(m_UiParams);
		pUserData->m_ShaderStruct = shaderArgs;
		shaderArgs->SetValue(CANAME("IMGUIScale_Pos"), meshScale_Pos);
		shaderArgs->SetSampler(CANAME("IMGUITextureSampler"), TextureSamplerDescriptor::LinearClamp());

		auto defaultImageArgs = GetRenderBackend()->CreateShaderStruct(m_TextureParams);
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
						auto externalImageArgs = GetRenderBackend()->CreateShaderStruct(m_TextureParams);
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

						auto customImageArgs = GetRenderBackend()->CreateShaderStruct(m_TextureParams);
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
				.SetShaderInfo(m_UiShader);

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



	bool IMGUIContext::OwnsComposition(IWindow* source) const
	{
		return source == m_WebWindow && m_WebRoute.focused() && m_WebInput;
	}

	bool IMGUIContext::WantsTextInput(IWindow* source) const
	{
		if (OwnsComposition(source)) return true;
		if (!m_OwnedContext) return false;
		ImGuiContext* prev = ImGui::GetCurrentContext();
		ImGui::SetCurrentContext(m_OwnedContext);
		bool const want = ImGui::GetIO().WantTextInput;
		ImGui::SetCurrentContext(prev);
		return want;
	}

	void IMGUIContext::CancelWebInput(bool forgetWindow)
	{
		m_ImGuiBinding.CancelPress();
		if (m_WebRoute.Cancel() && m_WebInput)
		{
			if (auto* endpoint = dynamic_cast<WindowInputEndpoint*>(m_WebWindow)) ++endpoint->textEpoch;
			m_WebInput->SetInputFocus(nullptr);
		}
		if (m_WebHovered && m_WebInput) m_WebInput->SendWindowInput({InputKind::Enter});
		m_WebHovered = false;
		if (forgetWindow) m_WebWindow = nullptr;
	}

	void IMGUIContext::OnWindowInput(IWindow* source, WindowEvent const& event)
	{
		auto kind = event.kind;
		if (kind == InputKind::Focus)
		{
			if (!event.action) m_ImGuiBinding.CancelInteraction();
			if (!event.action && source == m_WebWindow) CancelWebInput(false);
			if (!event.action)
			{
				auto* scene = ImGui::FindWindowByName(kSceneViewWindow);
				auto* viewport = scene && scene->Viewport ? static_cast<IMGUIViewportContext*>(scene->Viewport->PlatformUserData) : nullptr;
				if (viewport && viewport->pWindowHandle.get() == source)
				{
					scene->StateStorage.SetBool(scene->GetID("orbit gesture"), false);
					scene->StateStorage.SetBool(scene->GetID("pan gesture"), false);
				}
			}
			ImGui_ImplGlfw_WindowFocusCallback(source, event.action != 0);
			return;
		}
		bool panel = source == m_WebWindow && m_WebInput;
		bool pointer = kind == InputKind::Button || kind == InputKind::Move || kind == InputKind::Wheel;
		bool hit = panel && pointer && event.x >= m_WebMin.x && event.x < m_WebMin.x + m_WebSize.x &&
			event.y >= m_WebMin.y && event.y < m_WebMin.y + m_WebSize.y;
		if (hit)
		{
			auto* window = ImGui::FindWindowByID(m_WebWindowId);
			auto& g = *ImGui::GetCurrentContext();
			int x, y; source->GetWindowPos(x, y);
			ImGuiWindow* top = nullptr;
			if (window && !g.MovingWindow && g.OpenPopupStack.empty())
			{
				auto* prior = g.MouseViewport;
				g.MouseViewport = window->Viewport;
				ImGui::FindHoveredWindowEx({x + event.x, y + event.y}, true, &top, nullptr);
				g.MouseViewport = prior;
			}
			hit = top == window && top != nullptr;
		}

		bool forward = panel && (pointer ? hit || m_WebRoute.captured() : m_WebRoute.focused());
		if (panel && (kind == InputKind::Move || (kind == InputKind::Enter && !event.action)))
		{
			if (!hit && m_WebHovered && !m_WebRoute.captured()) m_WebInput->SendWindowInput({InputKind::Enter});
			m_WebHovered = hit;
		}
		if (kind == InputKind::Key && event.action && event.key == CA_KEY_ESCAPE)
			m_ImGuiBinding.CancelInteraction();
		if ((kind == InputKind::Key && event.action && event.key == CA_KEY_ESCAPE) ||
			kind == InputKind::Cancel || (kind == InputKind::Button && event.action))
			m_ImGuiBinding.CancelPress();
		if (kind == InputKind::Button && !panel && event.action) CancelWebInput(false);
		if (kind == InputKind::Button && panel)
		{
			bool focused = m_WebRoute.focused();
			forward = m_WebRoute.Button(event.key, event.action != 0, hit);
			if (event.key == 0 && forward)
			{
				if (hit && event.action) m_ImGuiBinding.StartPress();
				else if (!event.action)
				{
					int ox = 0, oy = 0;
					if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) source->GetWindowPos(ox, oy);
					m_ImGuiBinding.ReleasePress({float(event.x + ox), float(event.y + oy)});
				}
			}
			if (focused != m_WebRoute.focused() && m_WebInput)
			{
				if (auto* endpoint = dynamic_cast<WindowInputEndpoint*>(m_WebWindow)) ++endpoint->textEpoch;
				m_WebInput->SetInputFocus(m_WebRoute.focused() ? *static_cast<void**>(source->GetNativeWindowHandle()) : nullptr);
			}
		}
		if (forward && m_WebInput)
		{
			m_WebInput->SendWindowInput(event);
			if (pointer) ++m_WebEventCount;
			if (kind == InputKind::Wheel) ++m_WebWheelCount;
		}
		switch (kind)
		{
		case InputKind::Key:
			if (!forward || event.action == CA_RELEASE)
				ImGui_ImplGlfw_KeyCallback(source, event.key, event.scan, event.action, event.mods);
			break;
		case InputKind::Character: if (!forward) ImGui_ImplGlfw_CharCallback(source, event.key); break;
		case InputKind::Enter: ImGui_ImplGlfw_CursorEnterCallback(source, event.action); break;
		case InputKind::Move: ImGui_ImplGlfw_CursorPosCallback(source, event.x, event.y); break;
		case InputKind::Button:
			ImGui_ImplGlfw_CursorPosCallback(source, event.x, event.y);
			ImGui_ImplGlfw_MouseButtonCallback(source, event.key, event.action, event.mods);
			break;
		case InputKind::Wheel: if (!forward) ImGui_ImplGlfw_ScrollCallback(source, event.dx, event.dy); break;
		default: break;
		}
	}

	void IMGUIContext::PrepareInitViewportContext(ImGuiViewport* viewport, castl::shared_ptr<IWindow> const& pWindow, bool mainWindow)
	{
		auto surface = p_RenderBackend->GetWindowHandle(pWindow);
		auto viewportContext = m_ViewportContextPool.Alloc();
		viewportContext->pWindowHandle = pWindow;
		if (auto* endpoint = dynamic_cast<WindowInputEndpoint*>(pWindow.get())) endpoint->inputSink = this;
		viewportContext->pWindowSurface = surface;
		viewportContext->pContext = this;
		viewport->PlatformUserData = viewportContext;
		viewport->PlatformHandle = pWindow.get();

		if (!mainWindow)
		{
			ImGui_Impl_SetWindowPos(viewport, viewport->Pos);
			ImGui_Impl_SetWindowSize(viewport, viewport->Size);
		}
	}

	void IMGUIContext::ReleaseViewportContext(ImGuiViewport* viewport)
	{
		if (!viewport) return;
		IMGUIViewportContext* viewportContext = static_cast<IMGUIViewportContext*>(viewport->PlatformUserData);
		if (!viewportContext)
		{
			viewport->PlatformHandle = nullptr;
			return;
		}
		if (viewportContext->pWindowHandle)
		{
			if (m_WebWindow == viewportContext->pWindowHandle.get()) CancelWebInput();
			if (auto* endpoint = dynamic_cast<WindowInputEndpoint*>(viewportContext->pWindowHandle.get())) endpoint->inputSink = nullptr;
			viewportContext->pWindowHandle->CloseWindow();
		}
		m_ViewportContextPool.Release(viewportContext);
		viewport->PlatformUserData = nullptr;
		viewport->PlatformHandle = nullptr;
	}

	// ========================================================================================
	// agent 三命令的 C++ 侧（editor-agent-control 1.2 / 2.1 / 2.2；PROTOCOL.md 2.8，design D2 / D3 / D4）
	// ========================================================================================

	namespace
	{
		// 与宿主读数同名的窗口键（`shell_winrect_<键>`；Test/GPUBackendTester 的 WriteHostReadings 同一份名单）。
		struct AgentNamedWindow
		{
			char const* key;
			char const* title;
		};
		AgentNamedWindow const kAgentNamedWindows[] = {
			{ "sceneview", "SceneView" },
			{ "game", "Game" },
			{ "asset", "资产浏览器" },
			{ "hierarchy", "Hierarchy" },
			{ "console", "Console" },
			{ "inspector", "Inspector" },
		};

		/// 当前时间戳（本地时区，毫秒级）：截图文件名用 `YYYYMMDD-HHMMSS-mmm`。
		std::string TimestampText()
		{
			auto const now = std::chrono::system_clock::now();
			auto const milliseconds =
				std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
			std::time_t const seconds = std::chrono::system_clock::to_time_t(now);
			std::tm local{};
			localtime_s(&local, &seconds);
			char text[64] = {};
			std::snprintf(text, sizeof(text), "%04d%02d%02d-%02d%02d%02d-%03d", local.tm_year + 1900,
				local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec,
				static_cast<int>(milliseconds));
			return std::string(text);
		}
	}

	void IMGUIContext::PollAgentChannel()
	{
		// ① 上一帧的截图收尾（读回 + 编码 + 落盘 + 应答）：此时那张图的 ExecuteGraph 已经跑完。
		if (m_AgentCaptureAwaiting)
		{
			CompleteAgentScreenshot();
		}
		// ② 页签注入的四拍推进（design D3 的注入点就在本函数里、NewFrame 之前）：
		//    1 = 已送位置 → 本帧送按下（这一帧才算 clicked）；
		//    2 = 已送按下 → 本帧送松开（ImGui 的输入节流会把「同帧的移动+按下」拆帧，按下与松开同帧就
		//        看不成一次点击，所以必须分三拍）；
		//    3 = 已送松开 → 本帧读真实页签并应答（TabBarLayout 在按下之后那一帧才应用 NextSelectedTabId）。
		if (m_AgentSelectTabRequestId != 0 && m_AgentInjectStage != 0)
		{
			ImGuiIO& injectIo = ImGui::GetIO();
			if (m_AgentInjectStage == 1)
			{
				injectIo.AddMouseButtonEvent(0, true);
				m_AgentInjectStage = 2;
				m_AgentInjectProbe = true;
			}
			else if (m_AgentInjectStage == 2)
			{
				injectIo.AddMouseButtonEvent(0, false);
				m_AgentInjectStage = 3;
			}
			else
			{
				std::vector<EditorAgentField> fields;
				fields.emplace_back("id", std::to_string(m_AgentSelectTabRequestId));
				fields.emplace_back("ok", "1");
				fields.emplace_back("selected", SelectedTabName(m_AgentSelectTabTarget.c_str()));
				// 诊断（证据用）：注入矩形 / 注入点 / 当前 ImGui 鼠标位置 / 悬停窗 / 是否捕获鼠标。
				fields.emplace_back("tab_rect", FormatFloat(m_AgentInjectRect[0]) + "," +
					FormatFloat(m_AgentInjectRect[1]) + "," + FormatFloat(m_AgentInjectRect[2]) + "," +
					FormatFloat(m_AgentInjectRect[3]));
				fields.emplace_back("injected", FormatFloat(m_AgentInjectPos[0]) + "," +
					FormatFloat(m_AgentInjectPos[1]));
				fields.emplace_back("io_mouse", FormatFloat(injectIo.MousePos.x) + "," +
					FormatFloat(injectIo.MousePos.y));
				ImGuiContext* diagnoseContext = ImGui::GetCurrentContext();
				fields.emplace_back("hovered", diagnoseContext != nullptr && diagnoseContext->HoveredWindow != nullptr
					? std::string(diagnoseContext->HoveredWindow->Name)
					: std::string("-"));
				// 诊断进读数文件（不进协议）：注入矩形 / 注入点 / 当前 io 鼠标位置 / 悬停窗。
				AppendEditorAgentReadingsLines(fields);
				std::string writeError;
				if (!WriteEditorAgentResponse(fields, &writeError))
				{
					CA_LOG_ERR("IMGUIContext：agent 应答写不进去（ui-action）：{}", writeError);
				}
				m_AgentSelectTabRequestId = 0;
				m_AgentSelectTabTarget.clear();
				m_AgentInjectStage = 0;
			}
		}
		// ③ 取一条新请求。
		EditorAgentRequest request;
		std::string error;
		if (!TryTakeEditorAgentRequest(&request, &error))
		{
			if (!error.empty())
			{
				CA_LOG_ERR("IMGUIContext：agent 请求读取失败（{}）", error);
			}
			return;
		}
		if (request.command == "ui-screenshot")
		{
			BeginAgentScreenshot(request.id, request.target, request.selftest);
			return;
		}
		if (request.command == "ui-action")
		{
			if (request.selftest != "no-inject" && request.target.empty())
			{
				std::vector<EditorAgentField> fields{ { "id", std::to_string(request.id) }, { "ok", "0" },
					{ "code", "E_INVALID_ARG" }, { "message", "ui-action 没有可注入的目标窗口名（page-eval 不经 C++）" } };
				std::string writeError;
				WriteEditorAgentResponse(fields, &writeError);
				++m_AgentErrorCount;
				return;
			}
			std::string selectError;
			bool const noInject = request.selftest == "no-inject";
			if (!InjectAgentSelectTab(request.target, noInject, &selectError))
			{
				std::vector<EditorAgentField> fields{ { "id", std::to_string(request.id) }, { "ok", "0" },
					{ "code", "E_INVALID_ARG" }, { "message", selectError } };
				std::string writeError;
				WriteEditorAgentResponse(fields, &writeError);
				++m_AgentErrorCount;
				return;
			}
			// 应答推迟到注入四拍的最后一拍（读真实页签）；红态 no-inject 也走这条 —— 回的是"没切过去"的真读数。
			m_AgentSelectTabRequestId = request.id;
			m_AgentSelectTabTarget = request.target;
			++m_AgentActionCount;
			return;
		}
		if (request.command == "ui-query")
		{
			AnswerAgentQuery(request.id, request.tick);
			return;
		}
		{
			std::vector<EditorAgentField> fields{ { "id", std::to_string(request.id) }, { "ok", "0" },
				{ "code", "E_BAD_MESSAGE" }, { "message", "未知的 agent 命令：" + request.command } };
			std::string writeError;
			WriteEditorAgentResponse(fields, &writeError);
			++m_AgentErrorCount;
		}
	}

	bool IMGUIContext::IsMainWindowMinimized() const
	{
		ImGuiViewport* mainViewport = ImGui::GetMainViewport();
		if (mainViewport == nullptr)
		{
			return true;
		}
		IMGUIViewportContext* userData = (IMGUIViewportContext*)mainViewport->PlatformUserData;
		if (userData == nullptr || !userData->pWindowHandle)
		{
			return true;
		}
		return userData->pWindowHandle->GetWindowMinimized();
	}

	bool IMGUIContext::EnsureAgentCaptureTexture()
	{
		ImGuiViewport* mainViewport = ImGui::GetMainViewport();
		if (mainViewport == nullptr)
		{
			return false;
		}
		IMGUIViewportContext* userData = (IMGUIViewportContext*)mainViewport->PlatformUserData;
		if (userData == nullptr || !userData->pWindowSurface)
		{
			return false;
		}
		auto const& descriptor = userData->pWindowSurface->GetBackbufferDescriptor();
		if (descriptor.width == 0u || descriptor.height == 0u)
		{
			return false;
		}
		if (m_AgentCaptureTexture != nullptr &&
			m_AgentCaptureWidth == static_cast<int>(descriptor.width) &&
			m_AgentCaptureHeight == static_cast<int>(descriptor.height))
		{
			return true;
		}
		// 捕获 RT：外部离屏纹理（唯一合法的 Readback 源；交换链 backbuffer 没有 eTransferSrc，design D2）。
		m_AgentCaptureTexture = p_RenderBackend->CreateGPUTexture(
			GPUTextureDescriptor::Create(descriptor.width, descriptor.height, ETextureFormat::E_R8G8B8A8_UNORM),
			ETextureAccessType::eTransferSrc | ETextureAccessType::eTransferDst | ETextureAccessType::eRT);
		if (m_AgentCaptureTexture == nullptr)
		{
			return false;
		}
		m_AgentCaptureTexture->SetName("AgentCaptureRT");
		m_AgentCaptureWidth = static_cast<int>(descriptor.width);
		m_AgentCaptureHeight = static_cast<int>(descriptor.height);
		return true;
	}

	void IMGUIContext::RecordAgentCaptureRect(bool mirrored)
	{
		m_AgentCaptureCropValid = false;
		m_AgentCaptureCrop = cacore::Rect<float>{};
		if (!mirrored)
		{
			return;
		}
		std::string const prefix = "panel:";
		if (m_AgentCaptureTarget.rfind(prefix, 0) != 0)
		{
			// `window`：整帧（裁剪矩形就是整张 RT）。
			m_AgentCaptureCrop.x = 0.0f;
			m_AgentCaptureCrop.y = 0.0f;
			m_AgentCaptureCrop.width = static_cast<float>(m_AgentCaptureWidth);
			m_AgentCaptureCrop.height = static_cast<float>(m_AgentCaptureHeight);
			m_AgentCaptureCropValid = true;
			return;
		}
		std::string const title = m_AgentCaptureTarget.substr(prefix.size());
		cacore::Rect<float> rect{};
		if (title.empty() || !GetWindowRect(title.c_str(), &rect) || rect.width <= 0.0f || rect.height <= 0.0f)
		{
			return;
		}
		m_AgentCaptureCrop = rect;
		m_AgentCaptureCropValid = true;
	}

	void IMGUIContext::BeginAgentScreenshot(int requestId, std::string const& target, std::string const& selftest)
	{
		std::vector<EditorAgentField> fields{ { "id", std::to_string(requestId) } };
		auto const fail = [this, &fields](char const* code, std::string const& message) {
			fields.emplace_back("ok", "0");
			fields.emplace_back("code", code);
			fields.emplace_back("message", message);
			std::string writeError;
			if (!WriteEditorAgentResponse(fields, &writeError))
			{
				CA_LOG_ERR("IMGUIContext：agent 应答写不进去（ui-screenshot）：{}", writeError);
			}
			++m_AgentErrorCount;
		};
		// design D2 的最小化行为：帧循环照跑，但 ImGui 视口 IsMinimized 让绘制跳过 ⇒ 捕获 pass 没有内容。
		// MUST 显式回错误码，MUST NOT 回空图或旧图。
		if (IsMainWindowMinimized())
		{
			fail("E_AGENT_MINIMIZED",
				"目标窗口已最小化（ImGui 视口 IsMinimized 使绘制跳过、捕获 pass 无内容）：不是空图也不是旧图");
			return;
		}
		bool const isWindow = target == "window";
		bool const isPanel = target.rfind("panel:", 0) == 0;
		if (!isWindow && !isPanel)
		{
			fail("E_INVALID_ARG", "ui-screenshot 的 target 只认 window / panel:<窗口名>，实际 " + target);
			return;
		}
		if (isPanel && target.size() == std::string("panel:").size())
		{
			fail("E_INVALID_ARG", "ui-screenshot 的 target = panel: 后面必须跟窗口名");
			return;
		}
		if (!EnsureAgentCaptureTexture())
		{
			fail("E_AGENT_DISABLED",
				"取不到主窗口 backbuffer 尺寸（没有可镜像的 ImGui 视口）；捕获 RT 建不出来");
			return;
		}
		m_AgentCaptureRequestId = requestId;
		m_AgentCaptureTarget = target;
		m_AgentCaptureWrongSource = selftest == "wrong-src";
		m_AgentCaptureArmed = true;
		++m_AgentScreenshotCount;
	}

	void IMGUIContext::CompleteAgentScreenshot()
	{
		m_AgentCaptureAwaiting = false;
		int const requestId = m_AgentCaptureRequestId;
		int const width = m_AgentCaptureWidth;
		int const height = m_AgentCaptureHeight;
		bool const mirrored = m_AgentCaptureMirrored;
		m_AgentCaptureMirrored = false;
		std::vector<EditorAgentField> fields{ { "id", std::to_string(requestId) } };
		auto const fail = [this, &fields](char const* code, std::string const& message) {
			fields.emplace_back("ok", "0");
			fields.emplace_back("code", code);
			fields.emplace_back("message", message);
			std::string writeError;
			if (!WriteEditorAgentResponse(fields, &writeError))
			{
				CA_LOG_ERR("IMGUIContext：agent 应答写不进去（ui-screenshot）：{}", writeError);
			}
			++m_AgentErrorCount;
		};
		if (m_AgentCaptureTexture == nullptr || width <= 0 || height <= 0)
		{
			fail("E_AGENT_DISABLED", "捕获 RT 不可用（没有主视口 backbuffer 尺寸或纹理建失败）");
			return;
		}
		uint64_t const bytes = GetImageByteSize(static_cast<uint32_t>(width), static_cast<uint32_t>(height),
			ETextureFormat::E_R8G8B8A8_UNORM);
		std::vector<uint8_t> pixels(static_cast<size_t>(bytes), 0u);
		auto token = p_RenderBackend->Readback(ImageHandle(m_AgentCaptureTexture), pixels);
		if (!token)
		{
			fail("E_AGENT_DISABLED", "C++ Readback 拒绝了捕获 RT（格式/用途不支持）");
			return;
		}
		// present 证明同款同步：注册读回后等 token 就绪（design D2 / D6 的 fence 等待模式）。
		token->Wait();
		if (m_AgentCaptureWrongSource)
		{
			// 红态（selftest=wrong-src，落点=捕获 pass 的源选择分支）：本帧**没有**把绘制镜像进捕获 RT，
			// 读回的缓冲区按零源处理 —— 不拿上一帧留在 RT 里的旧内容冒充这一帧（否则红态会随实现状态
			// 飘移，判据就不是恒定的红）。内容因此是纯色，特征采样必然判红。
			std::fill(pixels.begin(), pixels.end(), static_cast<uint8_t>(0u));
		}
		// 裁剪：`panel:<窗口名>` 按该窗矩形（窗口坐标按 backbuffer / DisplaySize 的比例换算，±1px 取整）；
		// `window` 的裁剪矩形就是整张 RT。
		int cropX = 0;
		int cropY = 0;
		int cropWidth = width;
		int cropHeight = height;
		if (m_AgentCaptureCropValid && m_AgentCaptureTarget != "window")
		{
			ImGuiIO& io = ImGui::GetIO();
			// ImGui 的窗口矩形是**屏幕坐标**（主视口 Pos = 主窗客户区原点），捕获 RT 是客户区尺寸：
			// 先减主视口原点把它换成客户端坐标，再按 backbuffer / DisplaySize 的比例（DPI）换算成像素。
			float originX = 0.0f;
			float originY = 0.0f;
			if (ImGuiViewport* mainViewport = ImGui::GetMainViewport())
			{
				originX = mainViewport->Pos.x;
				originY = mainViewport->Pos.y;
			}
			float const displayWidth = io.DisplaySize.x > 0.0f ? io.DisplaySize.x : static_cast<float>(width);
			float const displayHeight = io.DisplaySize.y > 0.0f ? io.DisplaySize.y : static_cast<float>(height);
			float const scaleX = static_cast<float>(width) / displayWidth;
			float const scaleY = static_cast<float>(height) / displayHeight;
			fields.emplace_back("rect", FormatRect(m_AgentCaptureCrop));
			fields.emplace_back("origin", FormatFloat(originX) + "," + FormatFloat(originY));
			cropX = static_cast<int>(std::lround((m_AgentCaptureCrop.x - originX) * scaleX));
			cropY = static_cast<int>(std::lround((m_AgentCaptureCrop.y - originY) * scaleY));
			cropWidth = static_cast<int>(std::lround(m_AgentCaptureCrop.width * scaleX));
			cropHeight = static_cast<int>(std::lround(m_AgentCaptureCrop.height * scaleY));
			cropX = std::clamp(cropX, 0, width - 1);
			cropY = std::clamp(cropY, 0, height - 1);
			cropWidth = std::clamp(cropWidth, 1, width - cropX);
			cropHeight = std::clamp(cropHeight, 1, height - cropY);
		}
		std::vector<uint8_t> cropped(static_cast<size_t>(cropWidth) * cropHeight * 4u, 0u);
		for (int row = 0; row < cropHeight; ++row)
		{
			size_t const source = (static_cast<size_t>(cropY + row) * static_cast<size_t>(width) +
				static_cast<size_t>(cropX)) * 4u;
			size_t const destination = static_cast<size_t>(row) * static_cast<size_t>(cropWidth) * 4u;
			std::memcpy(cropped.data() + destination, pixels.data() + source,
				static_cast<size_t>(cropWidth) * 4u);
		}
		// WIC 编码 PNG（往返自校验）→ 落盘 `<统一临时根>\agent-shots\`。
		std::string const channelDir = EditorAgentChannelDir();
		if (channelDir.empty())
		{
			fail("E_AGENT_DISABLED", "统一临时根解析失败（找不到仓库根，请设 CASCADED_TMP_DIR）");
			return;
		}
		std::filesystem::path const path = std::filesystem::path(channelDir) /
			(std::string("shot-") + TimestampText() + "-" + std::to_string(requestId) + ".png");
		std::string encodeError;
		if (!EncodePngWithVerification(path.wstring(), static_cast<uint32_t>(cropWidth),
			static_cast<uint32_t>(cropHeight), cropped.data(), &encodeError))
		{
			fail("E_AGENT_DISABLED", "PNG 编码失败：" + encodeError);
			return;
		}
		std::u8string const utf8 = path.u8string();
		std::string const pathText(reinterpret_cast<char const*>(utf8.c_str()), utf8.size());
		fields.emplace_back("ok", "1");
		fields.emplace_back("path", pathText);
		fields.emplace_back("width", std::to_string(cropWidth));
		fields.emplace_back("height", std::to_string(cropHeight));
		fields.emplace_back("roundtrip", "1");
		// 诊断：本帧画面对不对得上镜像源（正文仍是 PNG；红态 wrong-src 时这里是 0，内容自证判红）。
		fields.emplace_back("mirrored", mirrored ? "1" : "0");
		std::string writeError;
		if (!WriteEditorAgentResponse(fields, &writeError))
		{
			CA_LOG_ERR("IMGUIContext：agent 应答写不进去（ui-screenshot 成功）：{}", writeError);
			++m_AgentErrorCount;
			return;
		}
		CA_LOG("IMGUIContext：agent ui-screenshot 完成 —— {}（{}x{}，target={}，selftest={}）", pathText, cropWidth,
			cropHeight, m_AgentCaptureTarget, m_AgentCaptureWrongSource ? "wrong-src" : "none");
	}

	std::string IMGUIContext::SelectedTabName(char const* window) const
	{
		if (window == nullptr || window[0] == '\0')
		{
			return "-";
		}
		ImGuiWindow* imguiWindow = ImGui::FindWindowByName(window);
		if (imguiWindow == nullptr || imguiWindow->DockNode == nullptr || imguiWindow->DockNode->TabBar == nullptr)
		{
			return "-";
		}
		ImGuiTabBar* tabBar = imguiWindow->DockNode->TabBar;
		ImGuiTabItem* tab = ImGui::TabBarFindTabByID(tabBar, tabBar->SelectedTabId);
		if (tab == nullptr)
		{
			return "-";
		}
		return ImGui::TabBarGetTabName(tabBar, tab);
	}

	bool IMGUIContext::InjectAgentSelectTab(std::string const& window, bool noInject, std::string* error)
	{
		// **注入点**（design D3）：UpdateDockingFrame 的 NewFrame 之前，这里。红态 `selftest=no-inject`
		// 在入口整段跳过 —— 不注入、但仍应答（驱动序列因此无效，测试的页签断言判红）。
		if (noInject)
		{
			// 直接进第四拍（不送任何鼠标事件）：应答里的 `selected` 是没被切过的真实页签。
			m_AgentInjectStage = 3;
			return true;
		}
		if (IsMainWindowMinimized())
		{
			*error = "目标窗口已最小化，注入的鼠标事件不会命中页签";
			return false;
		}
		ImGuiWindow* imguiWindow = ImGui::FindWindowByName(window.c_str());
		if (imguiWindow == nullptr)
		{
			*error = "按名字找不到 ImGui 窗口：" + window;
			return false;
		}
		ImGuiDockNode* node = imguiWindow->DockNode;
		if (node == nullptr || node->TabBar == nullptr)
		{
			*error = "窗口 " + window + " 没有 dock 页签栏（未并入任何节点）";
			return false;
		}
		ImGuiTabBar* tabBar = node->TabBar;
		ImGuiTabItem* tab = ImGui::TabBarFindTabByID(tabBar, imguiWindow->TabId);
		if (tab == nullptr)
		{
			*error = "窗口 " + window + " 在该节点的页签栏里找不到自己的页签";
			return false;
		}
		// 页签矩形与 ImGui 自己的布局公式一致（imgui_widgets.cpp 的 TabItemEx：中心区 x = BarRect.Min.x +
		// (tab->Offset − tab_bar->ScrollingAnim)，宽 = tab->Width，高 = BarRect 的高）。
		float const tabX = tabBar->BarRect.Min.x + IM_TRUNC(tab->Offset - tabBar->ScrollingAnim);
		float const tabY = tabBar->BarRect.Min.y;
		float const tabWidth = tab->Width;
		float const tabHeight = tabBar->BarRect.GetHeight();
		if (tabWidth <= 0.0f || tabHeight <= 0.0f)
		{
			*error = "页签矩形为空（宽/高 ≤ 0），无法注入点击";
			return false;
		}
		ImGuiIO& io = ImGui::GetIO();
		// 注入 = 进程内 io 事件（AddMousePosEvent / AddMouseButtonEvent），**不碰 OS 输入**：
		// 不改 OS 键态、不需要焦点、DPI 与遮挡都不影响（design D3 的串扰边界）。
		m_AgentInjectRect[0] = tabX;
		m_AgentInjectRect[1] = tabY;
		m_AgentInjectRect[2] = tabWidth;
		m_AgentInjectRect[3] = tabHeight;
		m_AgentInjectPos[0] = tabX + tabWidth * 0.5f;
		m_AgentInjectPos[1] = tabY + tabHeight * 0.5f;
		io.AddMousePosEvent(m_AgentInjectPos[0], m_AgentInjectPos[1]);
		// 本拍只送位置；按下/松开在接下来两拍的 PollAgentChannel 里送（同帧移动+按下会被 ImGui 的输入
		// 节流拆到下一帧，按下与松开挤进同帧就看不成一次点击）。
		m_AgentInjectStage = 1;
		return true;
	}

	void IMGUIContext::AnswerAgentQuery(int requestId, int tick)
	{
		std::vector<EditorAgentField> cpp;
		cpp.emplace_back("shell_frame", std::to_string(m_DockingFrameCalls));
		ImGuiViewport* mainViewport = ImGui::GetMainViewport();
		int clientWidth = 0;
		int clientHeight = 0;
		float dpiScale = 0.0f;
		if (mainViewport != nullptr)
		{
			IMGUIViewportContext* userData = (IMGUIViewportContext*)mainViewport->PlatformUserData;
			if (userData != nullptr && userData->pWindowHandle)
			{
				userData->pWindowHandle->GetWindowSize(clientWidth, clientHeight);
				dpiScale = userData->pWindowHandle->GetDpiScale();
			}
		}
		cpp.emplace_back("shell_client", std::to_string(clientWidth) + "x" + std::to_string(clientHeight));
		cpp.emplace_back("shell_dpi_scale", FormatFloat(dpiScale));
		cacore::Rect<float> svContentRect{};
		cpp.emplace_back("shell_rect_sceneview",
			GetSceneViewContentRect(0, &svContentRect) ? FormatRect(svContentRect) : std::string("-"));
		cacore::Rect<float> gameContentRect{};
		cpp.emplace_back("shell_rect_game_image",
			GetSceneViewContentRect(2, &gameContentRect) ? FormatRect(gameContentRect) : std::string("-"));
		for (AgentNamedWindow const& named : kAgentNamedWindows)
		{
			cacore::Rect<float> rect{};
			cpp.emplace_back(std::string("shell_winrect_") + named.key,
				GetWindowRect(named.title, &rect) ? FormatRect(rect) : std::string("-"));
			cpp.emplace_back(std::string("shell_windocked_") + named.key,
				IsWindowDocked(named.title) ? std::string("1") : std::string("0"));
		}
		uint32_t nodeId = 0;
		cpp.emplace_back("shell_dock_node_sceneview",
			GetWindowDockNodeId(kSceneViewWindow, &nodeId) ? std::to_string(nodeId) : std::string("-"));
		cpp.emplace_back("shell_dock_node_game",
			GetWindowDockNodeId(kGameViewWindow, &nodeId) ? std::to_string(nodeId) : std::string("-"));
		cpp.emplace_back("shell_dock_tab_sceneview", SelectedTabName(kSceneViewWindow));
		cpp.emplace_back("shell_dock_node_asset",
			GetWindowDockNodeId(kAssetBrowserWindow, &nodeId) ? std::to_string(nodeId) : std::string("-"));
		cpp.emplace_back("shell_dock_node_console",
			GetWindowDockNodeId(kConsoleWindow, &nodeId) ? std::to_string(nodeId) : std::string("-"));
		cpp.emplace_back("shell_dock_tab_asset", SelectedTabName(kAssetBrowserWindow));
		cpp.emplace_back("shell_dock_tab_console", SelectedTabName(kConsoleWindow));
		std::vector<EditorAgentField> fields{ { "id", std::to_string(requestId) }, { "ok", "1" },
			{ "agent_tick", std::to_string(tick) } };
		for (EditorAgentField const& field : cpp)
		{
			fields.push_back(field);
		}
		std::string writeError;
		if (!WriteEditorAgentResponse(fields, &writeError))
		{
			CA_LOG_ERR("IMGUIContext：agent 应答写不进去（ui-query）：{}", writeError);
			++m_AgentErrorCount;
			return;
		}
		// 同 tick 对账的锚：同一块读数同时进读数文件（`agent_tick` 起、`agent_block_end` 止）。
		AppendEditorAgentReadingsBlock(tick, cpp);
		++m_AgentQueryCount;
	}

}

CA_MODULE_INSTANCE(imgui_display::IMGUIContext, imgui_display::IMGUIContext, IMGUIContext);
