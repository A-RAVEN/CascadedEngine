#pragma once
#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include <memory>
#include <CRenderBackend.h>
#include <ShaderProvider.h>
#include <GPUTexture.h>
#include <CAResource/ResourceManagingSystem.h>
#include <ThreadSafePool.h>
#include <glm/glm.hpp>
#include <CAUtils.h>
#include <CAWindow/WindowSystem.h>
#include <CACore/CAModuleManager.h>
#include <IMGUIContext/ImGuiBinding.h>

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
	};


	class IMGUIContext
	{
	public:
		IMGUIContext();
		void Init(cacore::IModuleManager* pModuleManager);
		void Initialize(castl::string const& editorConfigPath
			, castl::shared_ptr<IWindow> const& mainWindowHandle
			, GPUGraph* initializeGraph
		);
		void Release();
		void UpdateIMGUI();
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
		// 绑定面实例（imgui-editor-framework 1.2）：Init 里登记给 CSharpHost，C# 经 get_interface_api 取。
		ImGuiBinding m_ImGuiBinding;
		castl::shared_ptr<GPUTexture> m_Fontimage;
		ShaderConstantsBuilder m_ImguiShaderConstantsBuilder;
		ShaderBindingBuilder m_ImguiShaderBindingBuilder;
		castl::vector<castl::shared_ptr<graphics_backend::WindowHandle>> m_WindowHandles;
		threadsafe_utils::TThreadSafePointerPool<IMGUIViewportContext> m_ViewportContextPool;
		castl::deque<IMGUITextureViewContext> m_TextureViewContexts;
		IWindowSystem* p_WindowSystem;
		CRenderBackend* p_RenderBackend;
	};
}