#pragma once
#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <string_view>
#include <CRenderBackend.h>
#include <ShaderProvider.h>
#include <GPUTexture.h>
#include <CAResource/ResourceManagingSystem.h>
#include <ThreadSafePool.h>
#include <glm/glm.hpp>
#include <CAUtils.h>
#include <CAWindow/WindowSystem.h>
#include <CAWindow/WindowInput.h>
namespace cawindow { class IEmbeddedViewInput; }
#include <CACore/CAModuleManager.h>
#include <IMGUIContext/ImGuiBinding.h>
// 反向帧回调接口（imgui-docking-sceneview 2.1 / design D1）：C# 实现、门控新帧路径每帧调一次。
#include <IMGUIContext/IImGuiUI.h>

namespace imgui_display
{
	using namespace graphics_backend;
	using namespace cawindow;
	class IMGUIContext;
	class IMGUIViewportContext
	{
	public:
		void Initialize() {
			Reset();
		};
		void Release() {
			Reset();
			pContext = nullptr;
			pWindowHandle = nullptr;
			pWindowSurface = nullptr;
			IgnoreWindowPosEventFrame = -1;
			IgnoreWindowSizeEventFrame = -1;
		};

		void Reset()
		{
			m_ViewportTextureHandles.clear();
			m_TextureBindings.clear();
			m_IndexDataOffsets.clear();
			m_Sissors.clear();
			m_VertexBuffer = {};
			m_IndexBuffer = {};
			m_ShaderStruct = nullptr;
		}
	public:
		int IgnoreWindowPosEventFrame = -1;
		int IgnoreWindowSizeEventFrame = -1;
	public:
		friend class IMGUIContext;
		castl::vector<ImageHandle> m_ViewportTextureHandles;
		IMGUIContext* pContext;
		castl::shared_ptr<IWindow> pWindowHandle;
		castl::shared_ptr<WindowHandle> pWindowSurface;

		BufferHandle m_VertexBuffer = {};
		BufferHandle m_IndexBuffer = {};
		castl::shared_ptr<ShaderStruct> m_ShaderStruct = nullptr;
		castl::vector<castl::tuple<uint32_t, uint32_t, uint32_t>> m_IndexDataOffsets;
		castl::vector<glm::uvec4> m_Sissors;
		castl::vector<castl::shared_ptr<ShaderStruct>> m_TextureBindings;
		bool m_Draw = false;
	};

	struct IMGUITextureViewContext
	{
		castl::shared_ptr<IWindow> m_WindowHandle;
		ImageHandle m_RenderTarget;
		cacore::Rect<float> m_ViewportRect;
		GPUTextureDescriptor m_TextureDescriptor;
		int m_SceneViewIndex;
		// imgui-docking-sceneview 3.1 / 4.1：外部 GPUTexture（C# 用 CreateGPUTexture 建、跨图共享）。
		// 非空时显示侧直接把它绑成采样纹理（走 GPUTextureView::CreateDefaultForSampling），
		// **不**在图内 AllocImage；空时保持既有内部图像分配路径。
		castl::shared_ptr<GPUTexture> m_ExternalTexture;
		// 零尺寸显式态（design D5）：内容区宽或高 <= 0 时置真，`SceneView` 不画、只留日志标记。
		bool m_ZeroSized = false;
	};


	class IMGUIContext : public WindowInputSink
	{
	public:
		IMGUIContext();
	private:
		ImGuiContext* m_OwnedContext = nullptr;
		bool m_LegacyInputCallbacks = false;
		ShaderInfo m_UiShader;
		cacore::NameHash m_UiParams, m_TextureParams;
	public:
		void Init(cacore::IModuleManager* pModuleManager);
		void Initialize(castl::string const& editorConfigPath
			, castl::shared_ptr<IWindow> const& mainWindowHandle
			, GPUGraph* initializeGraph, ShaderInfo const& uiShader
		);
		void Release();
		void UpdateIMGUI();
		// ---- imgui-docking-sceneview：反向帧回调 + 门控新帧路径（2.1 / design D1）----
		// 注入点：C# 侧经反向接口 `CreateImpl` 造代理、C++ 侧用 `ResolveImpl(句柄)` 取到指针后交给这里。
		// 空指针 = 空态（门控开时只打一行日志、不崩）。生产 `UpdateIMGUI` 默认不走新路径。
		void SetFrameCallback(IImGuiUI* callback) { m_FrameCallback = callback; }
		// 门控开关（每帧读环境变量 `CASCADED_IMGUI_DOCKING_FRAME`，非空且不是 "0" = 开）：
		// 开 → `UpdateIMGUI` 走 C++ 驱动新帧路径（NewFrame → dockspace → OnFrame → Render）；
		// 关 → 原来的 demo 路径（TestIMGUI 不回归）。只给测试与后续生产切换用。
		static bool IsDockingFrameGateEnabled();

		// SceneView 的 C++ 显示侧（4.1 / design D3）：开窗、绑外部纹理、画图、返回内容区矩形。
		// `IImGui::SceneView`（ImGuiBinding）转发到这里。
		SceneViewRect DrawSceneView(castl::string const& title, int32_t id,
			castl::shared_ptr<GPUTexture> const& texture);
		bool BeginTopBar(castl::string const& id, float height);
		void EndTopBar();
		void RequestResetDockLayout();

		// ---- 结构化读数（3.1 / 5.1 用例用，生产不调）----
		// 最近一次门控帧提交的**中央节点**矩形（SceneView 的节点，屏幕坐标）；节点不存在返回 false。
		bool GetDockNodeRect(cacore::Rect<float>* outRect) const;
		// dockspace **根节点**矩形（整个布局区域）：3.1 判"窗矩形落在 dockspace 内"用它做外框。
		bool GetDockSpaceRootRect(cacore::Rect<float>* outRect) const;
		// 按 ImGui 窗口名读活窗矩形（屏幕坐标）；窗口本帧没提交过返回 false。
		bool GetWindowRect(char const* title, cacore::Rect<float>* outRect) const;
		// 按 ImGui 窗口名读"是否真的 dock 在节点里"（内部 `DockIsActive`）；窗口不存在返回 false。
		bool IsWindowDocked(char const* title) const;
		// dock-drop-retarget 1.2 / design D5：按 ImGui 窗口名读它**当前**所在的 dock 节点 ID
		//（窗口不存在 / 没有 dock 节点返回 false）。读数侧事后从这里读回，不取动作分支自报 —— 防恒真。
		bool GetWindowDockNodeId(char const* title, uint32_t* outNodeId) const;
		// 最近一次 SceneView 由 C++ 侧算出的内容区矩形（主视口坐标；独立 oracle，不取 C# 自报）。
		bool GetLastSceneViewContentRect(cacore::Rect<float>* outRect) const;
		// 5.2 多 SceneView：按 scene id 读 C++ 侧算出的内容区矩形（每个 id 各存最近一次，
		// 独立 oracle，不取 C# 自报）；该 id 还没调过 SceneView 时返回 false。
		bool GetSceneViewContentRect(int32_t sceneId, cacore::Rect<float>* outRect) const;
		// 累计的 SceneView 零尺寸跳过次数（design D5 的读数）。
		int GetZeroSizeSceneViewSkips() const { return m_ZeroSizeSceneViewSkips; }
		// ED-11：按需动态 CJK 字形图集登记与诊断（仅内部 C++/ImGuiBinding 使用，不暴露至 IImGui C# 绑定面）。
		void EnsureUtf8Glyphs(std::string_view utf8);
		uint32_t GetFontAtlasRebuildCount() const { return m_FontAtlasRebuildCount; }
		uint32_t GetDynamicGlyphCount() const { return static_cast<uint32_t>(m_ExtraDynamicCodepoints.size()); }
		int GetFontAtlasWidth() const { return m_FontAtlasWidth; }
		int GetFontAtlasHeight() const { return m_FontAtlasHeight; }

		// ---- 1.1 spike 的临时显示钩子（只用现有绑定、不新增 IImGui 方法）----
		// 把一张外部 GPUTexture 铺满主视口画出来（固定窗口名 `title`），返回 Image 的内容区矩形
		// （主视口坐标）。仅给 `TestImGuiSceneViewSpike` 用，不参与生产路径。
		cacore::Rect<float> DrawExternalTextureForSpike(castl::shared_ptr<GPUTexture> const& texture,
			int32_t sceneId, castl::string const& title);
		// 测试帧驱动（imgui-editor-framework 2.1 / design D4）：把一个 ImGui 帧拆成"开帧 / 收帧"两半，
		// 让宿主 Tick 里的 C# 探针在 `ImGui::NewFrame` 与 `ImGui::Render` 之间画自己的窗口（Begin/Button/
		// Checkbox/End）。生产路径仍走 `UpdateIMGUI`（它自己包完整帧并画编辑器 UI）；这两个方法只给
		// GPUBackendTester 的 TestImGuiBinding 用，不要在引擎代码里调。
		void BeginFrameForTest(int width, int height);
		void EndFrameForTest();
		void PrepareDrawData(GPUGraph* pRenderGraph);
		// captureTarget: when valid, the same IMGUI pass is also rendered into this external offscreen RT
		// so a test harness can Readback it (the presented backbuffer has no eTransferSrc usage). Default
		// (invalid) keeps the original single-target behavior. The RT MUST be sized to the MAIN window
		// backbuffer; only the main viewport (CanHostOtherWindows) draws into it.
		void Draw(GPUGraph* pRenderGraph, ImageHandle captureTarget = ImageHandle());
		// Per-viewport capture: captureTargets[k] is the readable RT the K-TH DRAWN viewport is mirrored
		// into, in the same order as GetWindowHandles(). Each RT must be sized to its own viewport's windows
		// backbuffer so the NDC->framebuffer mapping matches the real (presented) surface — the offset is a
		// vertex-positioning artifact, so a same-size mirror reproduces it faithfully. Every drawn viewport
		// consumes exactly one target; minimized/empty viewports consume none.
		void Draw(GPUGraph* pRenderGraph, castl::vector<ImageHandle> const& captureTargets);
		// Diagnostics: print one line per ImGui platform viewport (index/flags/pos/size/backbuffer) so a
		// headless capture run yields a text record of how many windows existed and each window's geometry.
		void LogViewports() const;
		void CustomTexture(ImVec2 const& offset, ImVec2 const& size, int id = 0);
		void DrawView(int id = 0);
		CRenderBackend* GetRenderBackend() const { return p_RenderBackend; }
		IWindowSystem* GetWindowSystem() const { return p_WindowSystem; }
		bool IsViewportPoolEmpty() const { return m_ViewportContextPool.IsEmpty(); }
		castl::vector<castl::shared_ptr<graphics_backend::WindowHandle>> const& GetWindowHandles() const {
			return m_WindowHandles;
		}
		castl::deque<IMGUITextureViewContext> const& GetTextureViewContexts() const {
			return m_TextureViewContexts;
		}
	public:
		void PrepareSingleViewGUIResources(ImGuiViewport* viewPort, GPUGraph* renderGraph);
		void DrawSingleView(ImGuiViewport* viewPort, GPUGraph* renderGraph, ImageHandle captureTarget);
		void PrepareInitViewportContext(ImGuiViewport* viewPort, castl::shared_ptr<IWindow> const& pWindow, bool mainWindow = false);
		void ReleaseViewportContext(ImGuiViewport* viewPort);

		IWindow* m_MouseWindow = nullptr;
		ImVec2 m_LastValidMousePos = ImVec2(-FLT_MAX, -FLT_MAX);
	private:
		void NewFrame();
		// 门控新帧路径（2.1）：NewFrame → C++ dockspace/默认布局 → OnFrame → Render（→ 平台窗口更新）。
		void UpdateDockingFrame();
		// ---- agent 三命令（editor-agent-control 1.2 / 2.1 / 2.2；PROTOCOL.md 2.8）----
		// 每帧在 `UpdateDockingFrame` 的 `NewFrame` **之前**轮询 C# 侧的请求：读一条请求 → 收上一帧截图的
		// 读回与编码 / 注入页签点击 / 应答 ui-query。门控关（`CASCADED_EDITOR_AGENT` 空或 "0"）时整段
		// 不执行；门控开但没有请求的帧只多读一个环境变量，**不跑捕获 pass**（零常态开销）。
		void PollAgentChannel();
		// 截图受理（design D2）：主窗口最小化 ⇒ 立刻回 `E_AGENT_MINIMIZED`；否则举旗标让本帧 Draw 多喂一张
		// 捕获 RT（`selftest=wrong-src` 时不喂 —— 源选择分支取空句柄，红态由此判红）。
		void BeginAgentScreenshot(int requestId, std::string const& target, std::string const& selftest);
		// 截图收尾：读回捕获 RT → 按 target 裁剪（`panel:<窗口名>`）→ WIC 编码 PNG（往返自校验）→ 落盘
		// `<统一临时根>\agent-shots\` → 写应答 `{path,width,height}`。
		void CompleteAgentScreenshot();
		// ui-query：把 cpp 组的读数写进应答，并把同一块追加进读数文件（`agent_tick` 起、`agent_block_end` 止）。
		void AnswerAgentQuery(int requestId, int tick);
		// 页签注入（design D3）：按 dock 节点页签矩形注入鼠标按下事件；`noInject` 为真时整段跳过（红态）。
		bool InjectAgentSelectTab(std::string const& window, bool noInject, std::string* error);
		// 按 ImGui 窗口名读它所在 dock 节点**当前**选中的页签名（没有 dock 节点 / 没有页签栏时回 "-"）。
		std::string SelectedTabName(char const* window) const;
		// 主窗口是否最小化（`IWindow::GetWindowMinimized`；主视口不存在按最小化处理，避免空图）。
		bool IsMainWindowMinimized() const;
		// 记录捕获帧的裁剪矩形（`panel:<窗口名>` 取该窗矩形；`window` 取整帧）。
		void RecordAgentCaptureRect(bool mirrored);
		// 捕获 RT：按主窗口 backbuffer 尺寸建/复用（Readback 的唯一合法源，design D2）。
		bool EnsureAgentCaptureTexture();
		// C++ 侧的 dockspace 提交 + DockBuilder 默认布局（3.1 / design D2）：首帧建一次节点，
		// 之后每帧只提交 DockSpace。`CASCADED_IMGUI_DOCKING_NODOCKSPACE=1`（红态构造）时整段跳过。
		void SubmitDockingFrame(int callIndex);
		// 相位标记（2.1）：门控帧的独立读数，写进 `CASCADED_IMGUI_DOCKING_TRACE` 指向的文件。
		// `callIndex` = 本帧是第几次 OnFrame 调用（与 C# 侧的 tick 计数合成同一个共享帧号）。
		void TraceFramePhase(char const* phase, int callIndex);
		// 显示一张外部纹理到当前窗口内容区（`SceneView` / spike 钩子共用）：记录纹理视图上下文、
		// 画 `ImGui::Image`、按 design D5 处理零尺寸。返回内容区矩形（相对主视口左上）。
		SceneViewRect DrawExternalTextureInCurrentWindow(castl::shared_ptr<GPUTexture> const& texture,
			int32_t sceneId, bool fitInside = false);
		// 绑定面实例（imgui-editor-framework 1.2）：Init 里登记给 CSharpHost，C# 经 get_interface_api 取。
		ImGuiBinding m_ImGuiBinding;
		// 反向帧回调（可为空）；门控新帧路径才调它。
		IImGuiUI* m_FrameCallback = nullptr;
		bool m_DockLayoutBuilt = false;
		int m_DockingFrameCalls = 0;
		bool m_NoFrameCallbackLogged = false;
		int m_ZeroSizeSceneViewSkips = 0;
		// 最近一帧 dockspace 节点矩形（屏幕坐标）与节点是否存在（3.1 结构化读数）。
		cacore::Rect<float> m_DockNodeRect{};
		bool m_HasDockNode = false;
		// dockspace 节点 id（首帧建布局时记下）：红态构造要在跳过提交时把旧节点拆掉，否则被 dock 的
		// 窗口会留在不可见的节点里而不是变回浮动窗。
		ImGuiID m_DockSpaceId = 0;
		bool m_EditorShell = false;
		cacore::IModuleManager* m_Modules{};
		cawindow::IEmbeddedViewInput* m_WebInput{};
		ImGuiID m_WebWindowId{};
		IWindow* m_WebWindow{};
		ImVec2 m_WebMin{}, m_WebSize{};
		PanelInputRoute m_WebRoute;
		int m_WebFrame{-1};
		int m_WebEventCount{}, m_WebWheelCount{};
		bool m_WebHovered{};
		void CancelWebInput(bool forgetWindow = true);
		void OnWindowInput(IWindow* source, WindowEvent const& event) override;
		bool OwnsComposition(IWindow* source) const override;
		bool WantsTextInput(IWindow* source) const override;
		// 中央节点 id（SceneView 的节点）：3.1 的"窗矩形落在节点内"读数用它，而不是 dockspace 根节点
		// （根节点覆盖整个 dockspace，拿它做包含判据等于恒真）。
		ImGuiID m_DockCenterNodeId = 0;
		// 第二个 SceneView 的节点 id（5.2：中央节点右侧拆出来的子节点；双 SceneView 布局日志用）。
		ImGuiID m_DockSceneView2NodeId = 0;
		// 双 SceneView 布局结果日志是否已打过（只打一次，避免每帧刷屏）。
		bool m_TwoSceneLayoutLogged = false;
		// 最近一次 SceneView 内容区矩形（C++ 侧算出的独立 oracle）。
		cacore::Rect<float> m_LastSceneViewContentRect{};
		bool m_HasLastSceneViewContentRect = false;
		// ---- agent 三命令的 C++ 侧状态（editor-agent-control 1.2）----
		// 捕获 RT 与"本帧要镜像 / 已镜像待读回"两个旗标：请求帧镜像、下一帧开头读回，抓帧与读回跨一帧。
		castl::shared_ptr<GPUTexture> m_AgentCaptureTexture;
		bool m_AgentCaptureArmed = false;
		bool m_AgentCaptureAwaiting = false;
		bool m_AgentCaptureWrongSource = false;
		bool m_AgentCaptureMirrored = false;
		bool m_AgentCaptureCropValid = false;
		int m_AgentCaptureRequestId = 0;
		int m_AgentCaptureWidth = 0;
		int m_AgentCaptureHeight = 0;
		std::string m_AgentCaptureTarget;
		cacore::Rect<float> m_AgentCaptureCrop{};
		// 页签注入：按下与松开分两帧（ImGui 的点击在 NewFrame 处理；同帧松开会被吞掉），
		// 应答也推到下一帧 —— 回的 `selected` 是**事后从 ImGui 状态读回的真实页签**，不是请求回声。
		bool m_AgentPendingMouseRelease = false;
		bool m_AgentInjectArmed = false;
		int m_AgentSelectTabRequestId = 0;
		std::string m_AgentSelectTabTarget;
		// 页签注入的**四拍**（同一帧里「移动 + 按下」会被 ImGui 的输入节流拆到下一帧，按下与松开挤进同帧
		// 就看不成一次点击）：第 1 拍只送位置 → 第 2 拍送按下（这一帧才算 clicked）→ 第 3 拍送松开 →
		// 第 4 拍读真实页签并应答。`m_AgentInjectStage` 0=空闲 / 1=已送位置 / 2=已送按下 / 3=已送松开。
		int m_AgentInjectStage = 0;
		// 注入诊断（证据用）：最近一次注入的页签矩形与坐标（ImGui 屏幕坐标）。
		float m_AgentInjectRect[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		float m_AgentInjectPos[2] = { 0.0f, 0.0f };
		// 注入后下一帧 NewFrame 处的探针：把 io.MouseClicked / MouseDown / HoveredWindow / HoveredId /
		// ActiveId 记进读数文件（判「事件到没到 ImGui、命中谁」只看真读数，不猜）。
		bool m_AgentInjectProbe = false;
		// agent 三命令的累计成功/失败计数（读数与证据用；无请求不增）。
		int m_AgentScreenshotCount = 0;
		int m_AgentActionCount = 0;
		int m_AgentQueryCount = 0;
		int m_AgentErrorCount = 0;
		// 5.2：每个 scene id 最近一次的内容区矩形（主视口坐标），双 SceneView 各自核对用。
		std::unordered_map<int32_t, cacore::Rect<float>> m_SceneViewContentRects;
		void BuildFontAtlasData(ImGuiIO& io, unsigned char** outPixels, int* outWidth, int* outHeight);
		void RebuildFontAtlasIfDirty();
		void UploadPendingFontAtlas(GPUGraph* pRenderGraph);
		castl::shared_ptr<GPUTexture> m_Fontimage;
		std::string m_CjkFontPath;
		float m_FontSize = 13.0f;
		bool m_UseSegoeBaseFont = false;
		static constexpr size_t kMaxDynamicGlyphs = 2048;
		std::unordered_set<uint32_t> m_ExtraDynamicCodepoints;
		ImVector<ImWchar> m_CjkGlyphRanges;
		bool m_FontAtlasDirty = false;
		bool m_FontUploadPending = false;
		bool m_DynamicGlyphCapLogged = false;
		std::vector<uint8_t> m_PendingFontPixels;
		int m_PendingFontWidth = 0;
		int m_PendingFontHeight = 0;
		int m_FontAtlasWidth = 0;
		int m_FontAtlasHeight = 0;
		uint32_t m_FontAtlasRebuildCount = 0;
		ShaderConstantsBuilder m_ImguiShaderConstantsBuilder;
		ShaderBindingBuilder m_ImguiShaderBindingBuilder;
		castl::vector<castl::shared_ptr<graphics_backend::WindowHandle>> m_WindowHandles;
		mutable threadsafe_utils::TThreadSafePointerPool<IMGUIViewportContext> m_ViewportContextPool;
		castl::deque<IMGUITextureViewContext> m_TextureViewContexts;
		IWindowSystem* p_WindowSystem = nullptr;
		CRenderBackend* p_RenderBackend = nullptr;
	};
}
