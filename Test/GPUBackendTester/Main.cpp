#include <process.h>
#include <ShaderLibraryMount.h>
// editor-window-panel 3.1：进程内最小 WebSocket 客户端（Winsock 手写 RFC6455 客户端握手 + 掩码文本帧，
// 零新依赖）。`winsock2.h` 必须先于 `windows.h`，否则 windows.h 会先拉进 winsock1 的声明、两边冲突；
// 链接用 `#pragma comment` 补齐（0.1⑤ 实测 CMakeLists/build.ninja 里没有 ws2_32）。
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
// editor-window-panel 3.2 ⑩：桌面验证的第二条捕获通道 —— DXGI Desktop Duplication 能抓到
// independent-flip 交换链真实上屏内容（屏幕 DC 的 BitBlt 在 flip 呈现下可能只抓到窗口背景）。
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwmapi.h>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dwmapi.lib")
// editor-window-panel 3.2 ⑩ 主通道：Windows.Graphics.Capture（按窗口抓内容，不依赖桌面变化，
// 也不依赖 BitBlt 能否看到 flip 呈现）。C++/WinRT 头随 Windows SDK 提供（INCLUDE 已含 cppwinrt）。
#include <mutex>
#include <atomic>
#include <memory>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#pragma comment(lib, "windowsapp.lib")
#include<mimalloc.h>
#include <ScriptHost/IScriptHost.h>
#include <CACore/CAKeyCodes.h>
#include <CAWindow/WindowInput.h>
// csharp-resource-asset-foundation 4.2：门面接口的虚调用与错误通道直检。
#include <ScriptHost/IResourceRegistry.h>
#include <cstdlib>
#include <cerrno>
#include <climits>
#include <cstring>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <chrono>
#include <windows.h>
#include <ThreadManager.h>
#include <Compiler.h>
#include <iostream>
#include <library_loader.h>
#include <CRenderBackend.h>
// editor-web-render-spike 2.1：非绑定面 D3D12 共享纹理助手（不进 CodeGen、不改绑定面）。
#include <WebRenderSpike/IWebRenderSpike.h>
// cef-realtime-web-panel 4.1：CEF 面板的门面（用例经模块实例 "CefPanel" 直接读帧/回调读数）。
#include <CefWebView/ICefPanel.h>
#include <RenderInterfaceManager.h>
#include <CNativeRenderPassInfo.h>
#include <CCommandList.h>
#include <ShaderBindingBuilder.h>
#include <FileLoader.h>
// temp-dirs-to-workspace 1.2：统一临时根解析器（CACore）。本文件的测试夹具 / 读数 / 探针路径都改走它。
#include <CascadedTemp.h>
#include <glm/mat4x4.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <stb_image.h>
#include <stb_image_write.h>
#include <thread>
#include <CASTL/CAString.h>
#include <CASTL/CAChrono.h>
#include <CAResource/ResourceSystemFactory.h>
#include <GPUGraph.h>
// vulkan-gpu-queries：一次图执行的逐 pass GPU 计时（`gpu-graph-timing` 能力）。
#include <GPUTiming.h>
#include <TextureSampler.h>
#include <CAWindow/WindowSystem.h>
#include <CATimer/Timer.h>
#include <TimerSystemEditor/TimerSystem_Impl.h>
#include <IOManager/IOManager.h>
#include <filesystem>
#include <system_error>
#include <magic_enum/magic_enum.hpp>
#include <CAResource/ResourceSystemFactory.h>
#include <stb_image.h>
#include <CACore/CAModuleManager.h>
#include <CACore/CAHash.h>
#include <IMGUIContext/IMGUIContext.h>
#include <imgui.h>
// 4.1 拖回诊断要读 ImGui 内部状态（g.MovingWindow / g.DragDropPayload / g.ActiveIdClickOffset /
// g.HoveredWindow）：跨视口停靠卡在哪一步（载荷没产生 / 目标没接受）只能从这里分辨。
#include <imgui_internal.h>
#include <crtdbg.h>
#include <windows.h>
#include "private/MiniDump.h"
#include "private/RegressionLog.h"
// 生成的 C ABI 入口已经从这个文件里退场（`csharp-window-creation` 任务 5.5）：端到端那一圈
// 由托管侧走**生成的表面**（`IWindow` / `IWindowSystem`）完成，C ABI 入口只在
// `Test/CoreTests` 的绑定用例里直接对着产物验。
#include "FakeWindowSystem.h"
// csharp-reverse-interface-binding 8.1：反向接口的**函数表**（跨模块唯一正确入口：表里的函数指针
// 指向创建句柄的那个模块）。产物里的 C++ 类型只用来解释表结构 —— 绝不调用 tester 自己那份
// `<线形>__*` 函数（句柄表是 inline+函数级 static，EXE 与 DLL 各一份，查错表就等于查不到）。
#include "resource_management__IResourceFactory.Bindings.cpp"
#include "resource_management__IResource.Bindings.cpp"
// resource-importer-refactor 4.2：导入器双反向接口的函数表类型（同样只用它解释表结构）。
#include "resource_management__ResourceImporter.Bindings.cpp"
#include "resource_management__ResourceImporterProductions.Bindings.cpp"
// csharp-resource-asset-foundation 4.2：门面接口的函数表类型（同样只用它解释表结构；错误通道
// 的两个槽与九方法的槽位由生成物与 tester 两侧同源）。
#include "cs_script__IResourceRegistry.Bindings.cpp"
// imgui-docking-sceneview 2.1：反向帧回调的函数表类型（CSharpHost 那一份；句柄表是 EXE/DLL 各一份）。
#include "imgui_display__IImGuiUI.Bindings.cpp"
// imgui-docking-sceneview 1.1：C# 建的外部 GPUTexture 是 `CRenderBackend::CreateGPUTexture` 的返回值，
// 句柄登记在**后端接口自己的句柄表**里（targetType 记 "graphics_backend::GPUTexture"），所以解析走
// 后端的表结构（同样只用来解释表，不调 EXE 自己那份的句柄表）。
#include "graphics_backend__CRenderBackend.Bindings.cpp"
// 后端产物里的 `ExecuteGraph` thunk 引用了宿主的调度器注入钩子；本用例只用 `ResolveHandle`，
// 不调 ExecuteGraph。这里给一个测试替身把链接补上（与 CoreTests 的 BindingsNativeSurfaceTest 同一做法）。
extern "C" void* CAInject__graphics_backend__CRenderBackend__ExecuteGraph__scheduler()
{
	return nullptr;
}
// 编号常量来自登记表头（唯一来源仍是 interface-ids.lock）。
#include "BindingRegistry.Bindings.h"
// 脚本渲染用例的原生核对通道（csharp-native-direct-binding 4.1）：桥退役后不再 include 适配层私有头，
// 改为读托管侧读数行（`[托管 读数]`：原生对象地址 + 计数）+ 图附件的资源引用（helper 在
// TestCSharpTriangle 之前）。

// 实例名（`csharp-window-creation` 任务 5.4）：登记与查找都带这一维 —— 同一个接口可以并存
// 多份实现。真实的窗口系统实例名必须与 `CA_MODULE_INSTANCE(cawindow::IWindowSystem,
// cawindow::WindowSystem, WindowSystem_GLFW)` 的第三个参数逐字一致。
namespace
{
	constexpr char const* kWindowInstanceName = "Window";
	constexpr char const* kRealWindowSystemInstanceName = "WindowSystem_GLFW";
	constexpr char const* kFakeWindowSystemInstanceName = "FakeWindowSystem";
}

using namespace thread_management;
using namespace resource_management;
using namespace library_loader;
using namespace graphics_backend;
using namespace cawindow;
using namespace catimer;
using namespace ca_io;

// ---- CRT assert / error auto-dismiss hook ----
// MessageBoxTimeout is exported by user32.dll (widely available on Windows); it
// shows a message box that closes itself after `dwMilliseconds`, so a debug
// assert/error is visible but never needs a human click to dismiss.
extern "C" WINUSERAPI int WINAPI MessageBoxTimeoutA(HWND hWnd, LPCSTR lpText, LPCSTR lpCaption, UINT uType, WORD wLanguageId, DWORD dwMilliseconds);

static int __cdecl AutoDismissAssertHook(int reportType, char* message, int* /*returnValue*/)
{
	if (reportType == _CRT_ASSERT || reportType == _CRT_ERROR)
	{
		const char* title = (reportType == _CRT_ASSERT)
			? "Assertion Failed (auto-dismiss)"
			: "Runtime Error (auto-dismiss)";
		if (!GetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", nullptr, 0))
			MessageBoxTimeoutA(nullptr,
			message ? message : "(no message)",
			title,
			MB_OK | MB_ICONERROR | MB_SYSTEMMODAL,
			0 /* languageId */,
			4000 /* ms -> auto-close */);
		// Mirror to stderr so headless runs keep a log record.
		fprintf(stderr, "[CRT %s] %s\n", title, message ? message : "");
	}
	// Return TRUE = handled; suppress the default modal-and-wait dialog. The CRT
	// still aborts afterwards (MiniDump::EnableAutoDump captures the crash).
	return TRUE;
}

// ---- TestContext ----

struct TestContext
{
	cacore::CAModuleManager moduleManager;
	cacore::IModuleManager* pModuleManager = nullptr;
	CThreadManager* pThreadManager = nullptr;
	CRenderBackend* pGPUBackend = nullptr;
	IWindowSystem* pWindowSystem = nullptr;
	imgui_display::IMGUIContext* pIMGUIContext = nullptr;
	ResourceManagingSystem* pResourceManagingSystem = nullptr;
	ResourceImportingSystem* pImportingSystem = nullptr;
	castl::string editorConfigPath;
	std::string uiLibrary;
	ShaderInfo uiShader;
	ShaderInfo const& PrepareUiShader()
	{
		if (uiShader.isValid()) return uiShader;
		wchar_t executable[MAX_PATH]{};
		GetModuleFileNameW(nullptr, executable, MAX_PATH);
		auto file = std::filesystem::path(executable).parent_path() / "EditorShaders" /
			(backendName == "vulkan" ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
		auto mounted = dynamic_cast<IShaderLibraryMounts&>(*pGPUBackend).MountShaderLibrary(uiLibrary, file, ShaderManifestPath(file));
		if (!mounted) throw std::runtime_error(mounted.error);
		uiShader.path = uiLibrary + "::Shaders/Imgui";
		return uiShader;
	}
	castl::string assetPath;
	castl::string resourcePath;
	int headlessFrames = 0;
	bool quiet = false;
	int captureFrame = -1; // add-render-readback: read back this frame (index into headless loop) to PNG
	int captureWrites = 0; // 本测试成功写出的 capture PNG 数（任务 2.3：0 = 没写成，帧循环结束后警告）
	castl::string backendName = "vulkan"; // which backend is running; tags capture PNG filenames
};

// ---- Capture helper (add-render-readback extension) ----
// Create a caller-owned (External) offscreen RT sized to a render target; it is the only legal
// readback source for the visual-assertion path (a presented swapchain backbuffer has no eTransferSrc
// usage and its content is undefined post-present — see design D2/D5).
static ImageHandle CreateCaptureRT(TestContext& ctx, uint32_t w, uint32_t h)
{
	auto tex = ctx.pGPUBackend->CreateGPUTexture(
		GPUTextureDescriptor::Create(w, h, ETextureFormat::E_R8G8B8A8_UNORM),
		ETextureAccessType::eTransferSrc | ETextureAccessType::eTransferDst | ETextureAccessType::eRT);
	return ImageHandle(tex);
}

// Read back an external offscreen RT and export it to a backend-tagged PNG so vulkan/d3d12 outputs
// coexist: <baseName>_<backend>.png. Returns false if the backend rejected the readback.
static bool WriteReadbackPNG(TestContext& ctx, ImageHandle const& rt, int w, int h, char const* baseName)
{
	// Carrier size = the SOLE public source GetImageByteSize (do NOT derive W*H*4 by hand).
	std::vector<uint8_t> px(static_cast<size_t>(GetImageByteSize(w, h, ETextureFormat::E_R8G8B8A8_UNORM)));
	auto token = ctx.pGPUBackend->Readback(rt, px);
	if (!token)
	{
		std::cerr << "[capture] " << baseName << ": Readback returned null token" << std::endl;
		return false;
	}
	token->Wait();
	bool nonEmpty = false;
	for (auto b : px) { if (b != 0) { nonEmpty = true; break; } }
	castl::string pngPath = castl::string("test_output/") + baseName + "_" + ctx.backendName + ".png";
	stbi_write_png(pngPath.c_str(), w, h, 4, px.data(), w * 4);
	std::cout << baseName << ": wrote " << pngPath.c_str()
		<< " pixelBytes=" << px.size()
		<< " nonEmpty=" << (nonEmpty ? "true" : "false") << std::endl;
	if (!nonEmpty)
	{
		std::cerr << "[capture] " << baseName << ": capture is BLANK (nonEmpty=false) - render likely broken" << std::endl;
		return false;
	}
	++ctx.captureWrites;
	return true;
}

// ---- Test Functions ----

struct TestDrawTarget
{
	castl::shared_ptr<IWindow> window;
	ImageHandle image;
	GPUTextureDescriptor descriptor;

	TestDrawTarget(TestContext& ctx, int width, int height, char const* title)
	{
		if (ctx.quiet)
		{
			image = CreateCaptureRT(ctx, width, height);
			descriptor = image.GetExternalManagedTexture()->GetDescriptor();
		}
		else
		{
			window = ctx.pWindowSystem->NewWindow(width, height, title).lock();
			auto handle = ctx.pGPUBackend->GetWindowHandle(window);
			descriptor = handle->GetBackbufferDescriptor();
			image = ImageHandle(handle);
		}
	}

	void VerifyOffscreen(TestContext& ctx) const
	{
		if (!ctx.quiet) return;
		std::vector<uint8_t> bytes(GetImageByteSize(descriptor.width, descriptor.height, descriptor.format));
		auto token = ctx.pGPUBackend->Readback(image, bytes);
		if (!token) throw std::runtime_error("Offscreen readback failed");
		token->Wait();
		for (size_t i = 4; i < bytes.size(); i += 4)
			if (!std::equal(bytes.begin(), bytes.begin() + 4, bytes.begin() + i)) return;
		throw std::runtime_error("Offscreen draw produced a uniform image");
	}
};

void TestSimpleTriangle(TestContext& ctx)
{
	TestDrawTarget output(ctx, 1024, 512, "Hello Triangle");

	// 端到端（csharp-bindings-generator 任务 3.2）：把窗口登记给 CSharpHost，并打出 C++ 侧的
	// GetWindowSize 读数 —— 托管侧在第一次 Tick 时会取同一张表、调同一个方法，两处尺寸必须逐字一致。
	if (auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>(); output.window && pScriptHost)
	{
		pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, output.window.get());
		// 编号 2 也必须登记（`csharp-window-creation` 任务 3.3 实测发现）：登记表是进程级 static，
		// 跑全量时这个测试先登记了编号 1，之后 TestScriptHost 的 Tick 就会一路走到托管侧的编号 2
		// 探针上；那里取不到实例就会写 `s_lastError`，把 TestScriptHost 判红。
		pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
		int cppWidth = 0;
		int cppHeight = 0;
		output.window->GetWindowSize(cppWidth, cppHeight);
		CA_LOG("C++ 侧窗口尺寸 = {} x {}（托管侧稍后会用同一张表读一次）", cppWidth, cppHeight);
	}
	struct VertexStruct
	{
		std::array<float, 3> pos;
		std::array<float, 3> color;
	};
	cacore::HashObj<VertexInputsDescriptor> descs = VertexInputsDescriptor::Create(sizeof(VertexStruct),
		{
			VertexAttribute::Create(offsetof(VertexStruct, pos), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(VertexStruct, color), VertexInputFormat::eR32G32B32_SFloat, CANAME("COLOR")),
		}, false);

	std::vector<VertexStruct> testBuffer = {
		{{-0.25f, -0.25f, 0.25f }, {1.0f, 0.0f, 0.0f}},
		{{0.25f, -0.25f, 0.25f }, {0.0f, 1.0f, 0.0f}},
		{{0.0f, 0.5f, 0.5f }, {0.0f, 0.0f, 1.0f}},
	};

	auto const& windowBackBuffer = output.image;
	BufferHandle vbuffer(CANAME("TestVertBuffer"));
	// add-render-readback: render the same content to an external offscreen RT so we can screenshot it.
	ImageHandle captureRT;
	int capW = 0, capH = 0;
	if (ctx.captureFrame >= 0)
	{
		auto backDesc = output.descriptor;
		capW = backDesc.width; capH = backDesc.height;
		captureRT = CreateCaptureRT(ctx, capW, capH);
	}
	auto renderContent = [&](ImageHandle target) {
		return RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0.5f, 0, 1)))
			.SetShaderInfo({ CAPATH("Shaders/Test/TestSimpleTriangle") })
			.Batch
			(
				DrawCallBatch::New()
				.VertexStream(CANAME("TestVerticesInput"), descs)
				.DrawCall(
					DrawCall::New()
					.SetVertexBuffer(CANAME("TestVerticesInput"), vbuffer)
					.Draw(testBuffer.size())
				)
			);
	};
	castl::shared_ptr<GPUGraph> newGraph = castl::make_shared<GPUGraph>();
	if (output.window) newGraph->Present(windowBackBuffer);
	newGraph->AllocBuffer(vbuffer, GPUBufferDescriptor::Create(testBuffer.size(), sizeof(testBuffer[0])))
		.ScheduleData(vbuffer, testBuffer.data(), testBuffer.size() * sizeof(testBuffer[0]))
		.Rast(renderContent(windowBackBuffer));
	if (ctx.captureFrame >= 0)
		newGraph->Rast(renderContent(captureRT));
	GPUFrame newFrame;
	newFrame.pGraph = newGraph;

	if (ctx.headlessFrames > 0)
	{
		for (int i = 0; i < ctx.headlessFrames; ++i)
		{
ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);
			if (ctx.captureFrame >= 0 && i == ctx.captureFrame && captureRT.IsValid())
				WriteReadbackPNG(ctx, captureRT, capW, capH, "TestSimpleTriangle");
		}
		ctx.pGPUBackend->WaitIdle();
		output.VerifyOffscreen(ctx);
	}
	else
	{
		while (!output.window->WindowShouldClose())
		{
			ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);
		}
		ctx.pGPUBackend->WaitIdle();
	}
}

// add-render-readback: closed-loop validation — render a triangle to a SELF-BUILT offscreen RT
// (External/caller-owned, design D2/D5: readback source must be an offscreen RT, not the
// presented backbuffer) then Readback it, wait, export PNG + assert non-empty.
void TestReadback(TestContext& ctx)
{
	TestDrawTarget output(ctx, 1024, 512, "TestReadback");
	struct VertexStruct
	{
		std::array<float, 3> pos;
		std::array<float, 3> color;
	};
	cacore::HashObj<VertexInputsDescriptor> descs = VertexInputsDescriptor::Create(sizeof(VertexStruct),
		{
			VertexAttribute::Create(offsetof(VertexStruct, pos), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(VertexStruct, color), VertexInputFormat::eR32G32B32_SFloat, CANAME("COLOR")),
		}, false);

	std::vector<VertexStruct> testBuffer = {
		{{-0.9f, -0.9f, 0.25f }, {1.0f, 0.0f, 0.0f}},
		{{0.9f, -0.9f, 0.25f }, {0.0f, 1.0f, 0.0f}},
		{{0.0f, 0.9f, 0.25f }, {0.0f, 0.0f, 1.0f}},
	};

	// Self-built offscreen RT: caller-owned (External) + eTransferSrc so it's readable via readback.
	uint32_t const RT_W = 256, RT_H = 256;
	auto offscreenRT = ctx.pGPUBackend->CreateGPUTexture(
		GPUTextureDescriptor::Create(RT_W, RT_H, ETextureFormat::E_R8G8B8A8_UNORM),
		ETextureAccessType::eTransferSrc | ETextureAccessType::eTransferDst | ETextureAccessType::eRT);
	ImageHandle rtImage(offscreenRT);

	auto const& windowBackBuffer = output.image;
	BufferHandle vbuffer(CANAME("ReadbackVertBuffer"));
	// Render the triangle to BOTH the backbuffer (so the present semaphore signals normally —
	// VUID-vkQueuePresentKHR-pWaitSemaphores-03268 requires signaled present semaphores) and the
	// offscreen RT (the readback source). The offscreen pass is what we read back.
	auto makeTrianglePass = [&](ImageHandle target) {
		return RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0.2f, 0.0f, 0.2f, 1.0f)))
			.SetShaderInfo({ CAPATH("Shaders/Test/TestSimpleTriangle") })
			.Batch
			(
				DrawCallBatch::New()
				.VertexStream(CANAME("TestVerticesInput"), descs)
				.DrawCall(
					DrawCall::New()
					.SetVertexBuffer(CANAME("TestVerticesInput"), vbuffer)
					.Draw(testBuffer.size())
				)
			);
	};
	castl::shared_ptr<GPUGraph> newGraph = castl::make_shared<GPUGraph>();
	if (output.window) newGraph->Present(windowBackBuffer);
	newGraph->AllocBuffer(vbuffer, GPUBufferDescriptor::Create(testBuffer.size(), sizeof(testBuffer[0])))
		.ScheduleData(vbuffer, testBuffer.data(), testBuffer.size() * sizeof(testBuffer[0]))
		.Rast(makeTrianglePass(windowBackBuffer))
		.Rast(makeTrianglePass(rtImage));
	GPUFrame newFrame;
	newFrame.pGraph = newGraph;

	bool captured = false;
	int frames = ctx.headlessFrames > 0 ? ctx.headlessFrames : 1;
	for (int i = 0; i < frames; ++i)
	{
		ctx.pWindowSystem->UpdateSystem();
		auto scheduler = ctx.pThreadManager->NewScheduler();
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);
		if (i == ctx.captureFrame)
		{
			captured = WriteReadbackPNG(ctx, rtImage, RT_W, RT_H, "readback");
		}
	}
	ctx.pGPUBackend->WaitIdle();
	output.VerifyOffscreen(ctx);
	if (ctx.captureFrame >= 0 && !captured)
	{
		// closed-loop validation: a requested readback that produced a null/blank frame is a real failure.
		throw std::runtime_error("TestReadback: requested capture frame " + std::to_string(ctx.captureFrame) + " but readback was null/blank");
	}

	// add-render-readback hardening: Readback(image) must REJECT an unsupported subresource (return a
	// null token) instead of silently truncating to mip0/layer0 — the headline behavioral change. A
	// multi-mip image was previously copy-truncated to mip0; now it is explicitly rejected. (Other
	// reject categories — multi-layer / MSAA / non-2D / depth-stencil multi-aspect — are gated by the
	// same descriptor checks and verified statically; constructing those RTs risks backend creation
	// pitfalls orthogonal to the readback logic.) Run unconditionally so it is covered in non-capture runs.
	{
		auto mmRT = ctx.pGPUBackend->CreateGPUTexture(
			GPUTextureDescriptor::Create(64, 64, ETextureFormat::E_R8G8B8A8_UNORM, ETextureType::e2D, 1, 2),
			ETextureAccessType::eTransferSrc | ETextureAccessType::eTransferDst | ETextureAccessType::eRT);
		// Carrier size = GetImageByteSize (sole public source), even for a reject case.
		std::vector<uint8_t> mmPx(static_cast<size_t>(GetImageByteSize(64, 64, ETextureFormat::E_R8G8B8A8_UNORM)));
		auto mmTok = ctx.pGPUBackend->Readback(ImageHandle(mmRT), mmPx);
		if (mmTok)
		{
			// closed-loop validation: a multi-mip image MUST be rejected (null token), never silently
			// truncated to mip0. If the subresource gate regresses, this is a real failure (hard-fail,
			// mirroring the capture throw at the top of this function) — a soft stderr print would let
			// the gate regress unnoticed because runTestWithDiagnostics still returns pass.
			throw std::runtime_error("TestReadback: multi-mip readback should return null token but got a valid token (subresource gate regressed)");
		}
		std::cout << "[reject] multi-mip readback -> null token OK" << std::endl;
	}
}

void TestTriangleWithConstantColor(TestContext& ctx)
{
	TestDrawTarget output(ctx, 1024, 512, "Hello Triangle With Constant Color");
	struct VertexStruct
	{
		std::array<float, 3> pos;
	};
	cacore::HashObj<VertexInputsDescriptor> descs = VertexInputsDescriptor::Create(sizeof(VertexStruct),
		{
			VertexAttribute::Create(offsetof(VertexStruct, pos), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
		}, false);

	std::vector<VertexStruct> testBuffer = {
		{{-0.25f, -0.25f, 0.25f }},
		{{0.25f, -0.25f, 0.25f }},
		{{0.0f, 0.5f, 0.5f }},
	};

	castl::shared_ptr<ShaderStruct> pConstantColor = ctx.pGPUBackend->CreateShaderStruct(CANAME("ConstantColor"));

	castl::array<castl::shared_ptr<ShaderStruct>, 3> colorStructs;
	for (int i = 0; i < colorStructs.size(); ++i)
	{
		colorStructs[i] = ctx.pGPUBackend->CreateShaderStruct(CANAME("ColorSubStruct"));
		pConstantColor->SetStruct(CANAME("colorStruct"), colorStructs[i], i);
	}

	auto const& windowBackBuffer = output.image;
	BufferHandle vbuffer(CANAME("TestVertBuffer"));
	ImageHandle depthBuffer(CANAME("WindowDepth"));
	GPUTextureDescriptor depthTextureDesc = output.descriptor;
	depthTextureDesc.format = ETextureFormat::E_D32_SFLOAT;
	ImageHandle captureRT;
	int capW = 0, capH = 0;
	if (ctx.captureFrame >= 0)
	{
		auto backDesc = output.descriptor;
		capW = backDesc.width; capH = backDesc.height;
		captureRT = CreateCaptureRT(ctx, capW, capH);
	}
	auto renderContent = [&](ImageHandle target) {
		return RenderPass::New(target, depthBuffer, AttachmentConfig::Clear(), AttachmentConfig::ClearDepthStencil())
			.SetAttachmentConfig(0, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 1, 1)))
			.SetDepthAttachmentConfig(AttachmentConfig::ClearDepthStencil())
			.SetParam(CANAME("constantColorBlock"), pConstantColor)
			.SetShaderInfo({ CAPATH("Shaders/Test/TestTriangleWithConstantColor") })
			.Batch
			(
				DrawCallBatch::New()
				.VertexStream(CANAME("TestVerticesInput"), descs)
				.DrawCall(
					DrawCall::New()
					.SetVertexBuffer(CANAME("TestVerticesInput"), vbuffer)
					.Draw(testBuffer.size())
				)
			);
	};
	castl::shared_ptr<GPUGraph> newGraph = castl::make_shared<GPUGraph>();
	if (output.window) newGraph->Present(windowBackBuffer);
	newGraph->AllocImage(depthBuffer, depthTextureDesc)
		.AllocBuffer(vbuffer, GPUBufferDescriptor::Create(testBuffer.size(), sizeof(testBuffer[0])))
		.ScheduleData(vbuffer, testBuffer.data(), testBuffer.size() * sizeof(testBuffer[0]))
		.Rast(renderContent(windowBackBuffer));
	if (ctx.captureFrame >= 0)
		newGraph->Rast(renderContent(captureRT));
	GPUFrame newFrame;
	newFrame.pGraph = newGraph;
	castl::chrono::high_resolution_clock timer;
	auto beginTime = timer.now();

	if (ctx.headlessFrames > 0)
	{
		for (int i = 0; i < ctx.headlessFrames; ++i)
		{
ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);

			auto currentTime = timer.now();
			auto duration = castl::chrono::duration_cast<castl::chrono::milliseconds>(currentTime - beginTime).count();
			float elapsedTime = duration / 1000.0f;

			for (int j = 0; j < colorStructs.size(); ++j)
			{
				colorStructs[j]->SetValue(CANAME("color"), glm::vec3(1.0f, j * 0.5f, 0.0f) * (castl::cos(elapsedTime) * 0.5f + 0.5f));
			}
			if (ctx.captureFrame >= 0 && i == ctx.captureFrame && captureRT.IsValid())
				WriteReadbackPNG(ctx, captureRT, capW, capH, "TestTriangleWithConstantColor");
		}
		ctx.pGPUBackend->WaitIdle();
		output.VerifyOffscreen(ctx);
	}
	else
	{
		while (!output.window->WindowShouldClose())
		{
			ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);

			auto currentTime = timer.now();
			auto duration = castl::chrono::duration_cast<castl::chrono::milliseconds>(currentTime - beginTime).count();
			float elapsedTime = duration / 1000.0f;

			for (int j = 0; j < colorStructs.size(); ++j)
			{
				colorStructs[j]->SetValue(CANAME("color"), glm::vec3(1.0f, j * 0.5f, 0.0f) * (castl::cos(elapsedTime) * 0.5f + 0.5f));
			}
		}
		ctx.pGPUBackend->WaitIdle();
	}
}

void TestTriangleWithStructuredBufferColor(TestContext& ctx)
{
	TestDrawTarget output(ctx, 1024, 512, "Hello Triangle With Structured Color");
	struct VertexStruct
	{
		std::array<float, 3> pos;
	};
	cacore::HashObj<VertexInputsDescriptor> descs = VertexInputsDescriptor::Create(sizeof(VertexStruct),
		{
			VertexAttribute::Create(offsetof(VertexStruct, pos), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
		}, false);

	std::vector<VertexStruct> testBuffer = {
		{{-0.25f, -0.25f, 0.25f }},
		{{0.25f, -0.25f, 0.25f }},
		{{0.0f, 0.5f, 0.5f }},
	};

	BufferHandle structuredColorBuffer(CANAME("StructuredColorBuffer"));
	castl::shared_ptr<ShaderStruct> pStructuredColor = ctx.pGPUBackend->CreateShaderStruct(CANAME("StructuredColor"));
	pStructuredColor->SetBuffer(CANAME("colorStructuredBuffer"), structuredColorBuffer);

	glm::vec3 testColor = glm::vec3(1.0f, 0.0f, 1.0f);

	auto const& windowBackBuffer = output.image;
	BufferHandle vbuffer(CANAME("TestVertBuffer"));
	ImageHandle captureRT;
	int capW = 0, capH = 0;
	if (ctx.captureFrame >= 0)
	{
		auto backDesc = output.descriptor;
		capW = backDesc.width; capH = backDesc.height;
		captureRT = CreateCaptureRT(ctx, capW, capH);
	}
	auto renderContent = [&](ImageHandle target) {
		return RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 1, 0, 1)))
			.SetParam(CANAME("structuredColorBlock"), pStructuredColor)
			.SetShaderInfo({ CAPATH("Shaders/Test/TestTriangleWithStructuredBufferColor") })
			.Batch
			(
				DrawCallBatch::New()
				.VertexStream(CANAME("TestVerticesInput"), descs)
				.DrawCall(
					DrawCall::New()
					.SetVertexBuffer(CANAME("TestVerticesInput"), vbuffer)
					.Draw(testBuffer.size())
				)
			);
	};
	castl::shared_ptr<GPUGraph> newGraph = castl::make_shared<GPUGraph>();
	if (output.window) newGraph->Present(windowBackBuffer);
	newGraph->AllocBuffer(vbuffer, GPUBufferDescriptor::Create(testBuffer.size(), sizeof(testBuffer[0])))
		.ScheduleData(vbuffer, testBuffer.data(), testBuffer.size() * sizeof(testBuffer[0]))
		.AllocBuffer(structuredColorBuffer, GPUBufferDescriptor::Create(1, sizeof(glm::vec3)))
		.ScheduleData(structuredColorBuffer, &testColor, sizeof(testColor))
		.Rast(renderContent(windowBackBuffer));
	if (ctx.captureFrame >= 0)
		newGraph->Rast(renderContent(captureRT));
	GPUFrame newFrame;
	newFrame.pGraph = newGraph;

	if (ctx.headlessFrames > 0)
	{
		for (int i = 0; i < ctx.headlessFrames; ++i)
		{
ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);
			if (ctx.captureFrame >= 0 && i == ctx.captureFrame && captureRT.IsValid())
				WriteReadbackPNG(ctx, captureRT, capW, capH, "TestTriangleWithStructuredBufferColor");
		}
		ctx.pGPUBackend->WaitIdle();
		output.VerifyOffscreen(ctx);
	}
	else
	{
		while (!output.window->WindowShouldClose())
		{
			ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);
		}
		ctx.pGPUBackend->WaitIdle();
	}
}


void TestTriangleWithImageBuffer(TestContext& ctx)
{
	TestDrawTarget output(ctx, 1024, 512, "Texture Sampling");
	struct VertexStruct
	{
		std::array<float, 3> pos;
		std::array<float, 2> texcoord;
	};
	cacore::HashObj<VertexInputsDescriptor> descs = VertexInputsDescriptor::Create(sizeof(VertexStruct),
		{
			VertexAttribute::Create(offsetof(VertexStruct, pos), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(VertexStruct, texcoord), VertexInputFormat::eR32G32B32_SFloat, CANAME("TEXCOORD")),
		}, false);
	//We Choose Vulkan & DX12 Convention, in which texcoord starts at top-left of texture
	std::vector<VertexStruct> testBuffer = {
	{{-0.5f, -0.5f, 0.25f }, {0.0f, 1.0f}},
	{{0.5f, -0.5f, 0.25f }, {1.0f, 1.0f}},
	{{0.5f, 0.5f, 0.25f }, {1.0f, 0.0f}},
	{{-0.5f, 0.5f, 0.25f }, {0.0f, 0.0f}},
	};

	std::vector<uint32_t> indicesBuffer = {
		0, 1, 2,
		2, 3, 0
	};

	auto const& windowBackBuffer = output.image;

	castl::shared_ptr<GPUTexture> testTexture;
	castl::shared_ptr<GPUBuffer> testVertexBuffer;
	castl::shared_ptr<GPUBuffer> testIndexBuffer;

	//Submit
	{
		castl::string texturFile = (std::filesystem::path(ctx.resourcePath.c_str()) / "Images" / "test.png").string();
		int width, height, channels;
		auto data = stbi_load(texturFile.c_str(), &width, &height, &channels, 4);
		testTexture = ctx.pGPUBackend->CreateGPUTexture(GPUTextureDescriptor::Create(width, height
			, ETextureFormat::E_R8G8B8A8_UNORM)
			, ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);

		uint32_t textureSize = width * height * 4;

		uint32_t color = (0 << 16) | (0 << 8) | (255);
		castl::vector<uint32_t> colorData(256 * 256, color);

		testVertexBuffer = ctx.pGPUBackend->CreateGPUBuffer(
			EBufferUsage::eDataDst | EBufferUsage::eVertexBuffer
			, testBuffer.size()
			, sizeof(testBuffer[0])
		);

		testIndexBuffer = ctx.pGPUBackend->CreateGPUBuffer(
			EBufferUsage::eDataDst | EBufferUsage::eIndexBuffer
			, indicesBuffer.size()
			, sizeof(indicesBuffer[0])
		);

		castl::shared_ptr<GPUGraph> submitGraph = castl::make_shared<GPUGraph>();
		submitGraph->ScheduleData(testTexture, data, textureSize);
		submitGraph->ScheduleData(testVertexBuffer, testBuffer);
		submitGraph->ScheduleData(testIndexBuffer, indicesBuffer);
		submitGraph->Finalize(testTexture, ETextureAccessType::eSampled);
		auto scheduler = ctx.pThreadManager->NewScheduler();
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), submitGraph);
		stbi_image_free(data);
	}

	auto imageStruct = ctx.pGPUBackend->CreateShaderStruct(CANAME("SamplingTextureData"));
	imageStruct->SetImage(CANAME("testTexture"), testTexture);
	imageStruct->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());

	BufferHandle vbuffer(CANAME("TestVertBuffer"));
	BufferHandle ibuffer(CANAME("TestIndicesBuffer"));
	ImageHandle captureRT;
	int capW = 0, capH = 0;
	if (ctx.captureFrame >= 0)
	{
		auto backDesc = output.descriptor;
		capW = backDesc.width; capH = backDesc.height;
		captureRT = CreateCaptureRT(ctx, capW, capH);
	}
	auto renderContent = [&](ImageHandle target) {
		return RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 1, 0, 1)))
			.SetShaderInfo({ CAPATH("Shaders/Test/TestTriangleWithTextureSampling") })
			.SetParam(CANAME("textureData"), imageStruct)
			.Batch
			(
				DrawCallBatch::New()
				.VertexStream(CANAME("TestVerticesInput"), descs)
				.DrawCall(
					DrawCall::New()
					.SetVertexBuffer(CANAME("TestVerticesInput"), testVertexBuffer)
					.SetIndexBuffer(EIndexBufferType::e32, testIndexBuffer)
					.DrawIndexed(indicesBuffer.size())
				)
			);
	};
	castl::shared_ptr<GPUGraph> newGraph = castl::make_shared<GPUGraph>();
	if (output.window) newGraph->Present(windowBackBuffer);
	newGraph->AllocAndUploadBuffer(vbuffer, testBuffer)
		.AllocAndUploadBuffer(ibuffer, indicesBuffer)
		.Rast(renderContent(windowBackBuffer));
	if (ctx.captureFrame >= 0)
		newGraph->Rast(renderContent(captureRT));

	if (ctx.headlessFrames > 0)
	{
		for (int i = 0; i < ctx.headlessFrames; ++i)
		{
ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);
			if (ctx.captureFrame >= 0 && i == ctx.captureFrame && captureRT.IsValid())
				WriteReadbackPNG(ctx, captureRT, capW, capH, "TestTriangleWithImageBuffer");
		}
		ctx.pGPUBackend->WaitIdle();
		output.VerifyOffscreen(ctx);
	}
	else
	{
		while (!output.window->WindowShouldClose())
		{
			ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);
		}
		ctx.pGPUBackend->WaitIdle();
	}
}



void TestDoublePass(TestContext& ctx)
{
	int windowWidth = 1024;
	int windowHeight = 512;
	TestDrawTarget output(ctx, windowWidth, windowHeight, "Hello Double Pass");
	struct VertexStruct
	{
		std::array<float, 3> pos;
		std::array<float, 2> texcoord;
	};
	cacore::HashObj<VertexInputsDescriptor> blitpassDescs = VertexInputsDescriptor::Create(sizeof(VertexStruct),
		{
			VertexAttribute::Create(offsetof(VertexStruct, pos), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(VertexStruct, texcoord), VertexInputFormat::eR32G32B32_SFloat, CANAME("TEXCOORD")),
		}, false);
	//We Choose Vulkan & DX12 Convention, in which texcoord starts at top-left of texture
	std::vector<VertexStruct> testBuffer = {
	{{-0.5f, -0.5f, 0.25f }, {0.0f, 1.0f}},
	{{0.5f, -0.5f, 0.25f }, {1.0f, 1.0f}},
	{{0.5f, 0.5f, 0.25f }, {1.0f, 0.0f}},
	{{-0.5f, 0.5f, 0.25f }, {0.0f, 0.0f}},
	};

	std::vector<VertexStruct> testBuffer1 = {
	{{-1.0f, -1.0f, 0.25f }, {0.0f, 1.0f}},
	{{1.0f, -1.0f, 0.25f }, {1.0f, 1.0f}},
	{{1.0f, 1.0f, 0.25f }, {1.0f, 0.0f}},
	{{-1.0f, 1.0f, 0.25f }, {0.0f, 0.0f}},
	};

	std::vector<uint32_t> indicesBuffer = {
		0, 1, 2,
		2, 3, 0
	};

	auto const& windowBackBuffer = output.image;

	castl::shared_ptr<GPUTexture> testTexture;
	castl::shared_ptr<GPUBuffer> testVertexBuffer;
	castl::shared_ptr<GPUBuffer> testVertexBuffer1;
	castl::shared_ptr<GPUBuffer> testIndexBuffer;

	//Submit
	{
		castl::string texturFile = (std::filesystem::path(ctx.resourcePath.c_str()) / "Images" / "vulkanlogo.png").string();
		int width, height, channels;
		auto data = stbi_load(texturFile.c_str(), &width, &height, &channels, 4);
		testTexture = ctx.pGPUBackend->CreateGPUTexture(GPUTextureDescriptor::Create(width, height
			, ETextureFormat::E_R8G8B8A8_UNORM)
			, ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);

		uint32_t textureSize = width * height * 4;

		uint32_t color = (0 << 16) | (0 << 8) | (255);
		castl::vector<uint32_t> colorData(256 * 256, color);

		testVertexBuffer = ctx.pGPUBackend->CreateGPUBuffer(
			EBufferUsage::eDataDst | EBufferUsage::eVertexBuffer
			, testBuffer.size()
			, sizeof(testBuffer[0])
		);

		testVertexBuffer1 = ctx.pGPUBackend->CreateGPUBuffer(
			EBufferUsage::eDataDst | EBufferUsage::eVertexBuffer
			, testBuffer1.size()
			, sizeof(testBuffer1[0])
		);

		testIndexBuffer = ctx.pGPUBackend->CreateGPUBuffer(
			EBufferUsage::eDataDst | EBufferUsage::eIndexBuffer
			, indicesBuffer.size()
			, sizeof(indicesBuffer[0])
		);

		castl::shared_ptr<GPUGraph> submitGraph = castl::make_shared<GPUGraph>();
		submitGraph->ScheduleData(testTexture, data, textureSize);
		stbi_image_free(data);
		submitGraph->ScheduleData(testVertexBuffer, testBuffer);
		submitGraph->ScheduleData(testVertexBuffer1, testBuffer1);
		submitGraph->ScheduleData(testIndexBuffer, indicesBuffer);
		auto scheduler = ctx.pThreadManager->NewScheduler();
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), submitGraph);
	}

	auto imageStruct = ctx.pGPUBackend->CreateShaderStruct(CANAME("SamplingTextureData"));
	imageStruct->SetImage(CANAME("testTexture"), testTexture);
	imageStruct->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());



	//BufferHandle vbuffer(CANAME("TestVertBuffer"));
	//BufferHandle ibuffer(CANAME("TestIndicesBuffer"));
	ImageHandle pass0RT(CANAME("Pass0"));

	auto blitStruct = ctx.pGPUBackend->CreateShaderStruct(CANAME("SamplingTextureData"));
	blitStruct->SetImage(CANAME("testTexture"), pass0RT, GPUTextureView::CreateDefaultForRenderTarget());
	blitStruct->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());

	ImageHandle captureRT;
	int capW = 0, capH = 0;
	if (ctx.captureFrame >= 0)
	{
		auto backDesc = output.descriptor;
		capW = backDesc.width; capH = backDesc.height;
		captureRT = CreateCaptureRT(ctx, capW, capH);
	}
	// Bug-fix regression (pipeline-cache surface): two passes share the SAME shader
	// ("TestNaiveTriangle") but use DIFFERENT rasterization (CullFront vs CullBack). The cache-key fix
	// must give each pass its OWN VkPipeline so culling is honored independently. A single triangle is
	// rendered twice; CullFront and CullBack are complementary (one keeps the face, the other culls it),
	// so the two captures DIFFER when the fix works. Without the fix both passes would bind the
	// first-built pipeline (same cache key → CullFront) and the captures would MATCH.
	struct CullVertex { std::array<float, 3> pos; };
	cacore::HashObj<VertexInputsDescriptor> cullDescs = VertexInputsDescriptor::Create(sizeof(CullVertex),
		{ VertexAttribute::Create(offsetof(CullVertex, pos), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")) }, false);
	std::vector<CullVertex> cullTri = {
		{{-0.5f, -0.5f, 0.0f}},
		{{ 0.5f, -0.5f, 0.0f}},
		{{ 0.0f,  0.5f, 0.0f}},
	};
	BufferHandle cullBuffer(CANAME("CullTestBuffer"));

	ImageHandle cullFrontRT, cullBackRT;
	if (ctx.captureFrame >= 0)
	{
		cullFrontRT = CreateCaptureRT(ctx, capW, capH);
		cullBackRT = CreateCaptureRT(ctx, capW, capH);
	}
	auto cullTriangle = [&](ImageHandle target, RasterizerStates const& rast) {
		CPipelineStateObject pso;
		pso.rasterizationStates = rast;
		return RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 1, 1)))
			.SetShaderInfo({ CAPATH("Shaders/Test/TestNaiveTriangle") })
			.SetPipelineState(pso)
			.Batch
			(
				DrawCallBatch::New()
				.VertexStream(CANAME("TestVerticesInput"), cullDescs)
				.DrawCall(
					DrawCall::New()
					.SetVertexBuffer(CANAME("TestVerticesInput"), cullBuffer)
					.Draw(cullTri.size())
				)
			);
	};
	// The visible content is the final blit of pass0RT to the target; blitPass(target) can be
	// emitted to both the backbuffer (present) and the captureRT (readback), sampling the same pass0RT.
	auto blitPass = [&](ImageHandle target) {
		return RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 1, 0, 1)))
			.SetShaderInfo({ CAPATH("Shaders/Test/TestBlitToScreenPass") })
			.SetParam(CANAME("textureData"), blitStruct)
			.Batch
			(
				DrawCallBatch::New()
				.VertexStream(CANAME("TestVerticesInput"), blitpassDescs)
				.DrawCall(
					DrawCall::New()
					.SetVertexBuffer(CANAME("TestVerticesInput"), testVertexBuffer1)
					.SetIndexBuffer(EIndexBufferType::e32, testIndexBuffer)
					.DrawIndexed(indicesBuffer.size())
				)
			);
	};
	castl::shared_ptr<GPUGraph> newGraph = castl::make_shared<GPUGraph>();
	newGraph->Present(windowBackBuffer)
		//.AllocAndUploadBuffer(vbuffer, testBuffer)
		//.AllocAndUploadBuffer(ibuffer, indicesBuffer)
		.AllocBuffer(cullBuffer, GPUBufferDescriptor::Create(cullTri.size(), sizeof(cullTri[0])))
		.ScheduleData(cullBuffer, cullTri.data(), cullTri.size() * sizeof(cullTri[0]))
		.AllocImage(pass0RT, GPUTextureDescriptor::Create(windowWidth, windowHeight, ETextureFormat::E_R8G8B8A8_UNORM))
		.Rast(
			RenderPass::New(pass0RT, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 1, 0, 1)))
			.SetShaderInfo({ CAPATH("Shaders/Test/TestTriangleWithTextureSampling") })
			.SetParam(CANAME("textureData"), imageStruct)
			.Batch
			(
				DrawCallBatch::New()
				.VertexStream(CANAME("TestVerticesInput"), blitpassDescs)
				.DrawCall(
					DrawCall::New()
					.SetVertexBuffer(CANAME("TestVerticesInput"), testVertexBuffer)
					.SetIndexBuffer(EIndexBufferType::e32, testIndexBuffer)
					.DrawIndexed(indicesBuffer.size())
				)
			)
		)
		.Rast(blitPass(windowBackBuffer));
	if (ctx.captureFrame >= 0)
	{
		newGraph->Rast(blitPass(captureRT));
		newGraph->Rast(cullTriangle(cullFrontRT, RasterizerStates::CullFront()));
		newGraph->Rast(cullTriangle(cullBackRT, RasterizerStates::CullBack()));
	}

	if (ctx.headlessFrames > 0)
	{
		for (int i = 0; i < ctx.headlessFrames; ++i)
		{
ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);
			if (ctx.captureFrame >= 0 && i == ctx.captureFrame && captureRT.IsValid())
				WriteReadbackPNG(ctx, captureRT, capW, capH, "TestDoublePass");
			if (ctx.captureFrame >= 0 && i == ctx.captureFrame && cullFrontRT.IsValid())
				WriteReadbackPNG(ctx, cullFrontRT, capW, capH, "TestDoublePass_cullFront");
			if (ctx.captureFrame >= 0 && i == ctx.captureFrame && cullBackRT.IsValid())
				WriteReadbackPNG(ctx, cullBackRT, capW, capH, "TestDoublePass_cullBack");
		}
		ctx.pGPUBackend->WaitIdle();
		output.VerifyOffscreen(ctx);
	}
	else
	{
		while (!output.window->WindowShouldClose())
		{
			ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);
		}
		ctx.pGPUBackend->WaitIdle();
	}
}


void TestComputeBuffer(TestContext& ctx)
{
	TestDrawTarget output(ctx, 1024, 512, "Compute Modify Vertex Position");

	cacore::HashObj<VertexInputsDescriptor> descs = VertexInputsDescriptor::Create(
		sizeof(float) * 3,
		{
			VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
		}, false);

	std::vector<uint32_t> indicesBuffer = {
		0, 1, 2,
		2, 3, 0
	};


	struct VertexStruct
	{
		std::array<float, 3> pos;
		std::array<float, 3> color;
	};
	cacore::HashObj<VertexInputsDescriptor> descs1 = VertexInputsDescriptor::Create(sizeof(VertexStruct),
		{
			VertexAttribute::Create(offsetof(VertexStruct, pos), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(VertexStruct, color), VertexInputFormat::eR32G32B32_SFloat, CANAME("COLOR")),
		}, false);

	std::vector<VertexStruct> triangleBuffer1 = {
		{{-0.25f, -0.25f, -0.25f }, {1.0f, 0.0f, 0.0f}},
		{{0.25f, -0.25f, -0.25f }, {0.0f, 1.0f, 0.0f}},
		{{0.0f, 0.5f, 0.0f }, {0.0f, 0.0f, 1.0f}},
	};


	auto const& windowBackBuffer = output.image;

	castl::shared_ptr<GPUBuffer> testIndexBuffer;

	//Submit Index Buffer
	{
		testIndexBuffer = ctx.pGPUBackend->CreateGPUBuffer(
			EBufferUsage::eDataDst | EBufferUsage::eIndexBuffer
			, indicesBuffer.size()
			, sizeof(indicesBuffer[0])
		);

		castl::shared_ptr<GPUGraph> submitGraph = castl::make_shared<GPUGraph>();
		submitGraph->ScheduleData(testIndexBuffer, indicesBuffer);
		auto scheduler = ctx.pThreadManager->NewScheduler();
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), submitGraph);
	}

	//Set Vertex Buffer As Compute Buffer
	BufferHandle vbuffer(CANAME("ComputeVertexBuffer"));
	BufferHandle vbuffer1(CANAME("ParallelGeometryBuffer"));
	auto computeParams = ctx.pGPUBackend->CreateShaderStruct(CANAME("TestComputeBufferParams"));
	computeParams->SetBuffer(CANAME("RWVertexBuffer"), vbuffer);
	// Bug-fix regression (compute surface): the SAME shader path ("TestComputeVertexBuffer") is used by
	// TWO dispatches, each carrying a DIFFERENT per-dispatch shader struct (computeParams vs
	// computeParams2) that binds a DIFFERENT RW buffer and a DIFFERENT `time` constant. The dedup-key
	// fix must give each dispatch its own binding instance so dispatch1's constant (and buffer) does
	// NOT leak into dispatch2. Without the fix, the second dispatch collapses onto the first instance
	// and writes vbuffer (dispatch1's buffer) instead of vbuffer1, leaving vbuffer1 undefined.
	auto computeParams2 = ctx.pGPUBackend->CreateShaderStruct(CANAME("TestComputeBufferParams"));
	computeParams2->SetBuffer(CANAME("RWVertexBuffer"), vbuffer1);

	ImageHandle captureRT;
	ImageHandle captureRT2;
	int capW = 0, capH = 0;
	if (ctx.captureFrame >= 0)
	{
		auto backDesc = output.descriptor;
		capW = backDesc.width; capH = backDesc.height;
		captureRT = CreateCaptureRT(ctx, capW, capH);
		// captureRT2 mirrors dispatch2's output (vbuffer1) so we can verify it was written independently
		// with its own `time` constant.
		captureRT2 = CreateCaptureRT(ctx, capW, capH);
	}
	// The compute passes run once and fill vbuffer (dispatch1) + vbuffer1 (dispatch2); the backbuffer
	// and each capture RT raster their respective buffer.
	auto renderContent = [&](ImageHandle target, BufferHandle const& vb) {
		return RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 1, 1)))
			.SetShaderInfo({ CAPATH("Shaders/Test/TestNaiveTriangle") })
			.Batch
			(
				DrawCallBatch::New()
				.VertexStream(CANAME("TestVerticesInput"), descs)
				.DrawCall(
					DrawCall::New()
					.SetVertexBuffer(CANAME("TestVerticesInput"), vb)
					.SetIndexBuffer(EIndexBufferType::e32, testIndexBuffer)
					.DrawIndexed(indicesBuffer.size())
				)
			);
	};
	castl::shared_ptr<GPUGraph> newGraph = castl::make_shared<GPUGraph>();
	if (output.window) newGraph->Present(windowBackBuffer);
	newGraph->AllocBuffer(vbuffer, GPUBufferDescriptor::Create(4, sizeof(float) * 3))
		.AllocBuffer(vbuffer1, GPUBufferDescriptor::Create(4, sizeof(float) * 3))
		.Comp(ComputeBatch::New(true)
			.Dispatch(ComputeDispatch::Create({ CAPATH("Shaders/Test/TestComputeVertexBuffer") }, 1, 1, 1)
				.SetParam(CANAME("computeParams"), computeParams))
			.Dispatch(ComputeDispatch::Create({ CAPATH("Shaders/Test/TestComputeVertexBuffer") }, 1, 1, 1)
				.SetParam(CANAME("computeParams"), computeParams2))
		)
		.Rast(renderContent(windowBackBuffer, vbuffer));
	if (ctx.captureFrame >= 0)
	{
		newGraph->Rast(renderContent(captureRT, vbuffer));
		newGraph->Rast(renderContent(captureRT2, vbuffer1));
	}

	castl::chrono::high_resolution_clock timer;
	auto startTime = timer.now();

	if (ctx.headlessFrames > 0)
	{
		for (int i = 0; i < ctx.headlessFrames; ++i)
		{
auto elapsedTime = timer.now() - startTime;
			auto duration = castl::chrono::duration_cast<castl::chrono::duration<float>>(elapsedTime).count();
			computeParams->SetValue(CANAME("time"), duration);
			computeParams2->SetValue(CANAME("time"), duration + 1.0f);
			ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);
			if (ctx.captureFrame >= 0 && i == ctx.captureFrame && captureRT.IsValid())
				WriteReadbackPNG(ctx, captureRT, capW, capH, "TestComputeBuffer");
			if (ctx.captureFrame >= 0 && i == ctx.captureFrame && captureRT2.IsValid())
				WriteReadbackPNG(ctx, captureRT2, capW, capH, "TestComputeBuffer_d1");
		}
		ctx.pGPUBackend->WaitIdle();
		output.VerifyOffscreen(ctx);
	}
	else
	{
		while (!output.window->WindowShouldClose())
		{
			auto elapsedTime = timer.now() - startTime;
			auto duration = castl::chrono::duration_cast<castl::chrono::duration<float>>(elapsedTime).count();
			computeParams->SetValue(CANAME("time"), duration);
			computeParams2->SetValue(CANAME("time"), duration + 1.0f);
			ctx.pWindowSystem->UpdateSystem();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), newGraph);
		}
		ctx.pGPUBackend->WaitIdle();
	}
}


void TestIMGUI(TestContext& ctx)
{
	auto newWindow = ctx.pWindowSystem->NewWindow(1024, 512, "IMGUI Test Window");

	{
		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> initializeGraph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->Initialize(ctx.editorConfigPath, newWindow.lock(), initializeGraph.get(), ctx.PrepareUiShader());
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), initializeGraph);
	}



	// Per-window capture: at the capture frame we mirror EVERY drawn window's IMGUI content into a
	// same-size readable RT (the real windows are still opened + presented), then Readback each so the
	// secondary-viewport offset becomes measurable pixel data. The RT is sized to ITS OWN window so the
	// NDC->framebuffer mapping matches the presented surface — the observed offset is a vertex-positioning
	// artifact, and a same-size mirror reproduces it (the engine can't Readback a swapchain backbuffer:
	// D2/D5 — no eTransferSrc).

	if (ctx.headlessFrames > 0)
	{
		// capture-frame bookkeeping: captureRTs[k] <-> drawn viewport #k, in the same order
		// GetWindowHandles() built them (which is the order Draw() mirrors per-viewport).
		castl::vector<ImageHandle> captureRTs;
		std::vector<std::pair<int, int>> captureDims;

		for (int i = 0; i < ctx.headlessFrames; ++i)
		{
ctx.pWindowSystem->UpdateSystem();

			ctx.pIMGUIContext->UpdateIMGUI();

			auto scheduler = ctx.pThreadManager->NewScheduler();
			castl::shared_ptr<GPUGraph> frameGraph = castl::make_shared<GPUGraph>();
			ctx.pIMGUIContext->PrepareDrawData(frameGraph.get());

			auto& contexts = ctx.pIMGUIContext->GetTextureViewContexts();

			if (ctx.captureFrame >= 0 && i == ctx.captureFrame)
			{
				// All platform viewports now exist (UpdateIMGUI/UpdatePlatformWindows ran); dump their geometry.
				std::cerr << "[imgui-diag] === viewport layout at capture frame ===" << std::endl;
				ctx.pIMGUIContext->LogViewports();

				captureRTs.clear(); captureDims.clear();
				auto& surfaces = ctx.pIMGUIContext->GetWindowHandles();
				for (auto& surface : surfaces)
				{
					auto const& d = surface->GetBackbufferDescriptor();
					captureRTs.push_back(CreateCaptureRT(ctx, d.width, d.height));
					captureDims.push_back(std::make_pair((int)d.width, (int)d.height));
				}
				std::cerr << "[imgui-diag] capture frame: " << captureRTs.size() << " window(s)" << std::endl;
			}

			ctx.pIMGUIContext->Draw(frameGraph.get(), captureRTs);

			auto& presentSurfaces = ctx.pIMGUIContext->GetWindowHandles();
			for (auto& surface : presentSurfaces)
			{
				frameGraph->Present(ImageHandle(surface));
			}
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), frameGraph);
			if (ctx.captureFrame >= 0 && i == ctx.captureFrame)
			{
				// One PNG per window: TestIMGUI_viewport<N>_<backend>.png (N=0 is the main window);
				// WriteReadbackPNG appends "_<backend>", so the base name carries the viewport index.
				for (size_t v = 0; v < captureRTs.size(); ++v)
				{
					char base[64];
					snprintf(base, sizeof(base), "TestIMGUI_viewport%zu", v);
					WriteReadbackPNG(ctx, captureRTs[v], captureDims[v].first, captureDims[v].second, base);
				}
			}
		}
		// Exercise the external-texture binding with the same host-selected library as the font and pass.
		auto sample = ctx.pGPUBackend->CreateGPUTexture(GPUTextureDescriptor::Create(16, 16,
			ETextureFormat::E_R8G8B8A8_UNORM), ETextureAccessType::eRT | ETextureAccessType::eSampled);
		auto externalCapture = CreateCaptureRT(ctx, 1024, 512);
		auto scheduler = ctx.pThreadManager->NewScheduler();
		for (int n = 0; n < 2; ++n)
		{
			auto graph = castl::make_shared<GPUGraph>();
			graph->Rast(RenderPass::New(ImageHandle(sample),
				AttachmentConfig::Clear(GraphicsClearValue::ClearColor(1, 0, 1, 1))));
			ctx.pIMGUIContext->BeginFrameForTest(1024, 512);
			auto main = ImGui::GetMainViewport();
			ImGui::SetNextWindowViewport(main->ID);
			ImGui::SetNextWindowPos({main->Pos.x + 32, main->Pos.y + 32}, ImGuiCond_Always);
			auto rect = ctx.pIMGUIContext->DrawSceneView("External texture", 1, sample);
			ctx.pIMGUIContext->EndFrameForTest();
			ctx.pIMGUIContext->PrepareDrawData(graph.get());
			ctx.pIMGUIContext->Draw(graph.get(), externalCapture);
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);
			ctx.pGPUBackend->WaitIdle();
			if (n == 1)
			{
				std::vector<uint8_t> pixels(1024 * 512 * 4);
				auto read = ctx.pGPUBackend->Readback(externalCapture, pixels);
				int x = int(rect.x + rect.width / 2), y = int(rect.y + rect.height / 2);
				if (!read || x < 0 || x >= 1024 || y < 0 || y >= 512) throw std::runtime_error("UI capture");
				read->Wait();
				auto i = (y * 1024 + x) * 4;
				if (pixels[i] != 255 || pixels[i+1] != 0 || pixels[i+2] != 255)
					throw std::runtime_error("UI texture");
			}
		}
		ctx.pGPUBackend->WaitIdle();
	}
	else
	{
		while (!newWindow.lock()->WindowShouldClose())
		{
			ctx.pWindowSystem->UpdateSystem();

			ctx.pIMGUIContext->UpdateIMGUI();

			auto scheduler = ctx.pThreadManager->NewScheduler();
			castl::shared_ptr<GPUGraph> frameGraph = castl::make_shared<GPUGraph>();
			ctx.pIMGUIContext->PrepareDrawData(frameGraph.get());

			auto& contexts = ctx.pIMGUIContext->GetTextureViewContexts();

			ctx.pIMGUIContext->Draw(frameGraph.get());

			auto& presentSurfaces = ctx.pIMGUIContext->GetWindowHandles();
			for (auto& surface : presentSurfaces)
			{
				frameGraph->Present(ImageHandle(surface));
			}
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), frameGraph);
		}
		ctx.pGPUBackend->WaitIdle();
	}
}


// 失败详情放在**静态缓冲**里（任务 4.4）：这个可执行文件里长 std::string 的堆缓冲在
// 异常抛出与捕获之间会被释放掉（实测 e.what() 拿到 32 个 0xDD = MSVC debug 堆的"已释放"填充，
// 而短于 SSO 阈值的消息完全正常），根因是 mimalloc 与 ucrtbase 两个堆同时存在：
//   mimalloc-redirect: error: mimalloc-redirect.dll seems to be initialized after ucrtbase.dll
// 所以跨 catch 边界只传一句短码，详细文字走这块静态内存，appendJsonResult 直接按 char* 写出。
// （声明放在 `TestIOErrorChannel` 之前：那段用例的失败细节也走这条通道，见下面的判据汇总。）
static char g_errorDetail[512] = {};

// ---- TestImGuiBinding（imgui-editor-framework 2.1 / design D4）----
// C# 探针（Scripting/Managed/ImGuiBindingProbe.cs，Host.Tick 驱动）经生成的 IImGui 表面画窗口并写读数；
// C++ 侧包帧（BeginFrameForTest → host.Tick → EndFrameForTest → PrepareDrawData/Draw → renderBackend
// ExecuteGraph），用 ImGui::GetItemRectMin/Max 取控件矩形（独立 oracle，不经绑定）定位注入坐标。
// 判据：无点击 Button=false、按下+释放两帧后 Button=true、之后回 false；Checkbox 注入后值翻转；
// 矩形位置与写死期望差 ≤2px。独立进程用例（IMGUIContext 上下文只初始化一次），不排进全量顺序跑。
namespace
{
	// C# 探针每帧整份重写的读数行（`key=value` 空格分隔）。
	struct ImGuiBindingReading
	{
		int tick = -1;
		int bound = 0;
		int begin = 0;
		int button = 0;
		int checkbox = 0;
		int checkboxValue = 0;
		std::string item;
		std::string instance;
		std::string error;
	};

	bool ReadImGuiBindingReading(std::string const& path, ImGuiBindingReading* out)
	{
		std::ifstream in(path, std::ios::in | std::ios::binary);
		if (!in.is_open())
		{
			return false;
		}
		std::string line;
		std::getline(in, line);
		if (line.empty())
		{
			return false;
		}
		std::istringstream tokens(line);
		std::string token;
		while (tokens >> token)
		{
			const std::size_t equals = token.find('=');
			if (equals == std::string::npos)
			{
				continue;
			}
			const std::string key = token.substr(0, equals);
			const std::string value = token.substr(equals + 1);
			if (key == "tick") out->tick = std::atoi(value.c_str());
			else if (key == "bound") out->bound = std::atoi(value.c_str());
			else if (key == "begin") out->begin = std::atoi(value.c_str());
			else if (key == "button") out->button = std::atoi(value.c_str());
			else if (key == "checkbox") out->checkbox = std::atoi(value.c_str());
			else if (key == "checkboxValue") out->checkboxValue = std::atoi(value.c_str());
			else if (key == "item") out->item = value;
			else if (key == "instance") out->instance = value;
			else if (key == "error") out->error = value;
		}
		return out->tick >= 0;
	}

	// 中文字体：默认 ImGui 字体只有 ASCII，窗口标题「绑定测试窗」/按钮「点击我」会退化成 '?'，
	// 2.2 的截图判据就不成立。优先黑体（普通 TTF，stb_truetype 直接吃得下），退回雅黑/宋体（TTC）。
	std::string FindCjkFontPath()
	{
		for (char const* candidate : { "C:/Windows/Fonts/simhei.ttf", "C:/Windows/Fonts/msyh.ttc",
		                              "C:/Windows/Fonts/simsun.ttc" })
		{
			std::error_code ignored;
			if (std::filesystem::is_regular_file(std::filesystem::path(candidate), ignored))
			{
				return candidate;
			}
		}
		return {};
	}

	// 三个环境变量门控的 RAII 清理：测试结束（含异常路径）恢复"未设置"，同进程后续用例不会误触发。
	struct ImGuiBindingEnvGuard
	{
		~ImGuiBindingEnvGuard()
		{
			::SetEnvironmentVariableA("CASCADED_IMGUI_CJK_FONT", nullptr);
			::SetEnvironmentVariableA("CASCADED_IMGUI_BINDING_READINGS", nullptr);
			::SetEnvironmentVariableA("CASCADED_IMGUI_BINDING_ITEM", nullptr);
			::SetEnvironmentVariableA("CASCADED_IMGUI_BINDING_PHASE", nullptr);
		}
	};
}

void TestImGuiBinding(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_IMGUI_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_IMGUI_HOST", std::string("托管侧不可用：") + pScriptHost->LastError());
	}
	if (ctx.pIMGUIContext == nullptr)
	{
		fail("E_IMGUI_CONTEXT", "IMGUIContext 模块实例取不到");
	}

	// 1.2 的登记读数：实例由 IMGUIContext::Init 经 SetInterfaceInstance 登记（不在这个测试里登记）。
	void* const registered = pScriptHost->GetInterfaceInstance(kBindingInterfaceIdimgui_display__IImGui, nullptr);
	if (registered == nullptr)
	{
		fail("E_IMGUI_REGISTER", "IImGui 默认实例没有登记（IMGUIContext::Init 的 SetInterfaceInstance 没生效）");
	}
	CA_LOG("TestImGuiBinding：IImGui 登记读数 = {:X}（编号 {}）", reinterpret_cast<uintptr_t>(registered),
	       kBindingInterfaceIdimgui_display__IImGui);

	ImGuiBindingEnvGuard envGuard;

	// 字体门控必须在 Initialize 构建字形图集**之前**设好（它只在 Init 那一次读）。
	// 值的语义是"开关"：设成非空（这里用 "1"）即可，IMGUIContext 自己去系统字体目录解析
	// simhei.ttf / msyh.ttc / simsun.ttc；也接受直接给字体文件路径。这里先自查字体存在，
	// 是为了在缺字体时给出 E_IMGUI_FONT 的明确错误，而不是让生成的字形图集悄悄退化。
	std::string const fontPath = FindCjkFontPath();
	if (fontPath.empty())
	{
		fail("E_IMGUI_FONT", "找不到中文字体（msyh.ttc / simhei.ttf / simsun.ttc 都不存在）—— 截图判据需要中文标签字形");
	}
	::SetEnvironmentVariableA("CASCADED_IMGUI_CJK_FONT", "1");

	auto newWindow = ctx.pWindowSystem->NewWindow(720, 480, "ImGui Binding Test");
	auto window = newWindow.lock();
	if (!window)
	{
		fail("E_IMGUI_WINDOW", "IWindowSystem::NewWindow 返回了空弱引用");
	}

	// 宿主 EnsureBound 的首帧会调 OnEngineReady 建窗：它需要编号 1 / 2 的实例（照 TestCSharpTriangle
	// 的登记方式）。这两行必须在本测试第一次 Tick 之前。
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, window.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);

	{
		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> initializeGraph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->Initialize(ctx.editorConfigPath, window, initializeGraph.get(), ctx.PrepareUiShader());
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), initializeGraph);
	}

	int width = 0;
	int height = 0;
	window->GetWindowSize(width, height);
	CA_LOG("TestImGuiBinding：窗口 {}x{}，中文字体 {}", width, height, fontPath);

	// 读数文件：跨边界只有 Tick 的 int 回值，Button/Checkbox 的返回值只能走文件（项目既有探针方向）。
	std::string const readingsPath = std::filesystem::absolute(
		std::filesystem::path("test_output") / ("TestImGuiBinding_readings_" + ctx.backendName + ".txt")).string();
	{
		std::error_code ignored;
		std::filesystem::remove(readingsPath, ignored);
	}
	::SetEnvironmentVariableA("CASCADED_IMGUI_BINDING_READINGS", readingsPath.c_str());
	::SetEnvironmentVariableA("CASCADED_IMGUI_BINDING_ITEM", "button");
	CA_LOG("TestImGuiBinding：读数文件 {}", readingsPath);

	struct FrameResult
	{
		ImGuiBindingReading reading;
		ImVec2 itemMin = ImVec2(0.0f, 0.0f);
		ImVec2 itemMax = ImVec2(0.0f, 0.0f);
		ImVec2 viewportPos = ImVec2(0.0f, 0.0f);
	};

	// 引擎 Tick 计数必须连续：测量帧会调两次 Tick（前半画、后半收），其余帧一次。
	int32_t expectedEngineTick = 1;
	auto tickOnce = [&]() -> int32_t {
		int32_t const value = pScriptHost->Tick(0.016);
		if (value != expectedEngineTick)
		{
			fail("E_IMGUI_TICK", "引擎 Tick 回值 " + std::to_string(value) + "，期望 " +
			                         std::to_string(expectedEngineTick) + "（Tick 计数不连续）");
		}
		++expectedEngineTick;
		return value;
	};

	// 最近一次测量帧的控件矩形（绝对坐标），只给输入诊断用：`IsMouseHoveringRect` 判断注入点
	// 是否真的落在量到的控件上。诊断不参与判据。
	ImVec2 probeRectMin(0.0f, 0.0f);
	ImVec2 probeRectMax(0.0f, 0.0f);
	bool probeRectValid = false;

	auto stepFrame = [&](int frameIndex, char const* item, bool moveMouse, ImVec2 mousePos, int buttonEvent,
	                     bool layoutPhase) -> FrameResult {
		::SetEnvironmentVariableA("CASCADED_IMGUI_BINDING_ITEM", item);
		::SetEnvironmentVariableA("CASCADED_IMGUI_BINDING_PHASE", layoutPhase ? "layout" : "full");
		// 先泵窗口事件、再排 ImGui 输入事件：泵事件可能触发光标/焦点回调覆盖 io.MousePos，
		// 放在后面会把注入坐标冲掉（首帧的 cursor-enter 就会）。
		ctx.pWindowSystem->UpdateSystem();
		ImGuiIO& io = ImGui::GetIO();
		// 测试进程里的窗口可能没有真实前台焦点；ImGui 在"失去焦点"的帧会清掉鼠标状态，
		// 注入的按下会被清空。每帧先补一个"获得焦点"事件，保证注入的事件算数。
		io.AddFocusEvent(true);
		if (moveMouse)
		{
			io.AddMousePosEvent(mousePos.x, mousePos.y);
		}
		if (buttonEvent >= 0)
		{
			io.AddMouseButtonEvent(0, buttonEvent != 0);
		}
		ctx.pIMGUIContext->BeginFrameForTest(width, height);
		// 固定探针窗口尺寸（见下面"固定尺寸"注释）：避免新窗口首帧 Hidden、也避免红态里空内容收缩。
		ImGui::SetNextWindowSize(ImVec2(300.0f, 120.0f), ImGuiCond_Always);
		int32_t const engineTick = tickOnce();
		FrameResult result;
		// 独立 oracle：测量帧（layout 相）里 C# 探针**故意不 End 窗口**，本帧最后画的 item 就是被测
		// 控件 —— 这里直接读 ImGui 的 GetItemRectMin/Max（不经 IImGui 绑定，也不让 C# 自报坐标）。
		// 非测量帧里窗口已经 End（ImGui 的 End 会把 g.LastItemData 还原成父级），矩形不用。
		result.itemMin = ImGui::GetItemRectMin();
		result.itemMax = ImGui::GetItemRectMax();
		result.viewportPos = ImGui::GetMainViewport()->Pos;
		if (!ReadImGuiBindingReading(readingsPath, &result.reading))
		{
			fail("E_IMGUI_READINGS", "读不到 C# 探针写的读数文件：" + readingsPath);
		}
		if (layoutPhase)
		{
			CA_LOG("TestImGuiBinding 帧 {}（item={} phase=layout 引擎 Tick={} 探针 tick={}）：bound={} begin={} "
			       "button={} checkbox={} value={} rect=({:.1f},{:.1f})-({:.1f},{:.1f})",
			       frameIndex, item, engineTick, result.reading.tick, result.reading.bound,
			       result.reading.begin, result.reading.button, result.reading.checkbox,
			       result.reading.checkboxValue, result.itemMin.x, result.itemMin.y, result.itemMax.x,
			       result.itemMax.y);
		}
		else
		{
			// 非测量帧不打印矩形：End() 会把 g.LastItemData 还原成父级，读到的是标题条残值，不是控件矩形。
			CA_LOG("TestImGuiBinding 帧 {}（item={} phase=full 引擎 Tick={} 探针 tick={}）：bound={} begin={} "
			       "button={} checkbox={} value={}（非测量帧不读控件矩形）",
			       frameIndex, item, engineTick, result.reading.tick, result.reading.bound,
			       result.reading.begin, result.reading.button, result.reading.checkbox,
			       result.reading.checkboxValue);
		}
		if (result.reading.tick != engineTick)
		{
			fail("E_IMGUI_TICK", "帧 " + std::to_string(frameIndex) + " 的探针 tick=" +
			                         std::to_string(result.reading.tick) + "，与引擎 Tick=" +
			                         std::to_string(engineTick) + " 不一致");
		}
		// 输入诊断（不参与判据）：注入点是否落在最近测量到的控件矩形里、以及这一帧 ImGui 的
		// 命中/激活状态。A'' 的 Button 点击没生效时靠这几项区分"坐标没打中"与"按下了但没激活"。
		CA_LOG("  输入读数：mouse=({:.1f},{:.1f}) down={} clicked={} released={} anyHovered={} anyActive={} "
		       "命中probeRect={}",
		       io.MousePos.x, io.MousePos.y, io.MouseDown[0] ? 1 : 0, io.MouseClicked[0] ? 1 : 0,
		       io.MouseReleased[0] ? 1 : 0, ImGui::IsAnyItemHovered() ? 1 : 0,
		       ImGui::IsAnyItemActive() ? 1 : 0,
		       (probeRectValid && ImGui::IsMouseHoveringRect(probeRectMin, probeRectMax, false)) ? 1 : 0);
		if (layoutPhase)
		{
			// 分相的后半：C# 探针只调 IImGui.End 收窗，把这一帧补平（矩形已经在上面读到）。
			::SetEnvironmentVariableA("CASCADED_IMGUI_BINDING_PHASE", "end");
			tickOnce();
		}
		ctx.pIMGUIContext->EndFrameForTest();

		// 渲染读数（只走公开 API）：headless 日志默认全缓冲，每行显式 flush，失败时最后一行才是真实现场。
		ImGuiViewport* mainViewport = ImGui::GetMainViewport();
		ImDrawData* viewportDrawData = mainViewport->DrawData;
		int const drawVtx = viewportDrawData != nullptr ? viewportDrawData->TotalVtxCount : -1;
		int const drawIdx = viewportDrawData != nullptr ? viewportDrawData->TotalIdxCount : -1;
		int const drawCmdLists = viewportDrawData != nullptr ? viewportDrawData->CmdListsCount : -1;
		CA_LOG("TestImGuiBinding 帧 {} Render 后：display=({:.0f},{:.0f}) 主视口 pos=({:.0f},{:.0f}) "
		       "size=({:.0f},{:.0f}) flags=0x{:X} vtx={} idx={} cmdLists={} metricsWindows={}",
		       frameIndex, io.DisplaySize.x, io.DisplaySize.y, mainViewport->Pos.x, mainViewport->Pos.y,
		       mainViewport->Size.x, mainViewport->Size.y, static_cast<unsigned>(mainViewport->Flags),
		       drawVtx, drawIdx, drawCmdLists, ImGui::GetIO().MetricsRenderWindows);
		std::fflush(stdout);

		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> frameGraph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->PrepareDrawData(frameGraph.get());
		ctx.pIMGUIContext->Draw(frameGraph.get());
		std::size_t const stageCount = frameGraph->GetGraphStages().size();
		std::size_t const surfaceCount = ctx.pIMGUIContext->GetWindowHandles().size();
		for (auto& surface : ctx.pIMGUIContext->GetWindowHandles())
		{
			frameGraph->Present(ImageHandle(surface));
		}
		// presents 在 Present 之后取：它要反映本帧真正提交的呈现项（Present 之前恒为 0，会误导）。
		std::size_t const presentCount = frameGraph->GetFinalizePass().m_PresentBackBuffers.size();
		CA_LOG("TestImGuiBinding 帧 {} 图：stages={} renderPasses={} presents={} surfaces={}（drawVtx={}）",
		       frameIndex, stageCount, frameGraph->GetRenderPasses().size(), presentCount, surfaceCount, drawVtx);
		std::fflush(stdout);
		if (stageCount == 0 && presentCount == 0)
		{
			if (result.reading.bound != 1)
			{
				// 探针还没绑定（1.2 红态）时本帧必然空图：不喂空图（后端会死循环），
				// 直接返回让调用方按 E_IMGUI_BIND 判红 —— 失败原因归到"取不到表"，不是"空帧"。
				CA_LOG("TestImGuiBinding 帧 {}：探针 bound=0，本帧空图不执行 ExecuteGraph", frameIndex);
				std::fflush(stdout);
				return result;
			}
			// 绑定正常却出现空图 = 真异常，必须判红（后端 BuildDependencyFreeBatches 对空 passDeps
			// 会 `passDeps.size() - 1` 下溢成无限循环 —— 本批调试期实测，判据要停在测试侧）。
			fail("E_IMGUI_EMPTY_FRAME",
			     "本帧没有任何 ImGui 内容可渲染（stages=0、presents=0、surfaces=" +
			         std::to_string(surfaceCount) + "、viewportDrawData=" +
			         std::to_string(viewportDrawData != nullptr ? 1 : 0) + "、drawVtx=" +
			         std::to_string(drawVtx) + "、主视口 flags=0x" +
			         std::to_string(static_cast<unsigned>(mainViewport->Flags)) + "）");
		}
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), frameGraph);
		return result;
	};

	// C# 探针的窗口用**固定尺寸**（`SetNextWindowSize` 作用于紧接着的那次 Begin = 探针的 Begin），
	// 它解决两件事：
	//   ① 新窗口"没有显式尺寸就 Hidden 一帧"的分支因此不触发（imgui.cpp 7646 "Hide new windows for
	//      one frame until they calculate their size"），首帧就有绘制数据；
	//   ② 红态里控件不画（Button 不转发）时窗口不会因空内容收缩，点击帧的 Begin 仍返回 true，
	//      读数才能归因到"转发被去掉"而不是"窗口收没了"。
	// 控件位置不受影响（内容原点仍是窗口左上 + 标题栏 + padding），写死期望保持 (68,87) 起。

	// 交互模式（不带 --headless）：只画"两项都有"的稳定画面并保持窗口可见，供 2.2 截图；
	// 关窗即退出。判据全部在 --headless 的确定性帧序里。
	if (ctx.headlessFrames == 0)
	{
		::SetEnvironmentVariableA("CASCADED_IMGUI_BINDING_ITEM", "both");
		::SetEnvironmentVariableA("CASCADED_IMGUI_BINDING_PHASE", "full");
		CA_LOG("TestImGuiBinding：交互模式（未带 --headless）—— 保持窗口可见供截图，关窗即退出");
		while (!window->WindowShouldClose())
		{
			ctx.pWindowSystem->UpdateSystem();
			ImGui::GetIO().AddFocusEvent(true);
			ctx.pIMGUIContext->BeginFrameForTest(width, height);
			ImGui::SetNextWindowSize(ImVec2(300.0f, 120.0f), ImGuiCond_Always);
			pScriptHost->Tick(0.016);
			ctx.pIMGUIContext->EndFrameForTest();
			auto scheduler = ctx.pThreadManager->NewScheduler();
			castl::shared_ptr<GPUGraph> frameGraph = castl::make_shared<GPUGraph>();
			ctx.pIMGUIContext->PrepareDrawData(frameGraph.get());
			ctx.pIMGUIContext->Draw(frameGraph.get());
			for (auto& surface : ctx.pIMGUIContext->GetWindowHandles())
			{
				frameGraph->Present(ImageHandle(surface));
			}
			// 空图保护：后端 BuildDependencyFreeBatches 对空 passDeps 会无限循环，交互模式不能喂空图。
			if (frameGraph->GetGraphStages().empty() && frameGraph->GetFinalizePass().m_PresentBackBuffers.empty())
			{
				CA_LOG("TestImGuiBinding：交互模式本帧没有可渲染内容（C# 探针未绑定？），跳过 ExecuteGraph");
				std::fflush(stdout);
				std::this_thread::sleep_for(std::chrono::milliseconds(16));
				continue;
			}
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), frameGraph);
		}
		ctx.pGPUBackend->WaitIdle();
		return;
	}

	if (ctx.headlessFrames < 8)
	{
		fail("E_IMGUI_FRAMES", "--headless 至少 8 帧（按钮四帧 + 复选框四帧），实际 " +
		                          std::to_string(ctx.headlessFrames) + " 帧");
	}

	// 帧序：0 无点击取矩形（测量帧）/ 1 按下 / 2 释放（点击）/ 3 无点击；4-7 复选框同构。
	FrameResult const frame0 = stepFrame(0, "button", false, ImVec2(0.0f, 0.0f), -1, true);
	// 先判绑定/开窗，再判矩形：绑定失败（1.2 红态）时矩形是上一帧的残值，先报 bind 才能一眼看出
	// 是"取不到 IImGui 表"而不是"oracle 取错了 item"。
	if (frame0.reading.bound != 1)
	{
		fail("E_IMGUI_BIND", "C# 探针经 get_interface_api 取不到 IImGui（bound=0，error=" +
		                         frame0.reading.error + "）");
	}
	if (frame0.reading.begin != 1)
	{
		fail("E_IMGUI_BEGIN", "IImGui.Begin 返回 false（窗口没展开，标签「绑定测试窗」写死值不符？）");
	}
	auto centerOf = [](FrameResult const& frame) {
		return ImVec2((frame.itemMin.x + frame.itemMax.x) * 0.5f, (frame.itemMin.y + frame.itemMax.y) * 0.5f);
	};
	if (!(frame0.itemMax.x > frame0.itemMin.x && frame0.itemMax.y > frame0.itemMin.y))
	{
		fail("E_IMGUI_ORACLE", "首帧的独立 oracle 矩形无效（Button 没有被画出来？）：(" +
		                           std::to_string(frame0.itemMin.x) + "," + std::to_string(frame0.itemMin.y) +
		                           ")-(" + std::to_string(frame0.itemMax.x) + "," +
		                           std::to_string(frame0.itemMax.y) + ")");
	}
	ImVec2 const buttonCenter = centerOf(frame0);
	probeRectMin = frame0.itemMin;
	probeRectMax = frame0.itemMax;
	probeRectValid = true;
	// 稳定帧（imgui-editor-framework 2.1）：A'' 实测在"窗口创建后的下一帧"注入按下时，Button 没进入
	// active（Begin=1、矩形正确、Checkbox 后点正常）—— 首帧的 Appearing/焦点/布局状态还没落定。
	// 测量帧之后先跑一帧**无输入**，让按下发生在窗口的第 3 帧（A' 里就是这个节奏且点击成功）。
	stepFrame(90, "button", false, ImVec2(0.0f, 0.0f), -1, false);
	FrameResult const frame1 = stepFrame(1, "button", true, buttonCenter, 1, false);
	FrameResult const frame2 = stepFrame(2, "button", true, buttonCenter, 0, false);
	FrameResult const frame3 = stepFrame(3, "button", true, buttonCenter, -1, false);

	FrameResult const frame4 = stepFrame(4, "checkbox", true, ImVec2(5.0f, 5.0f), -1, true);
	ImVec2 const checkboxCenter = centerOf(frame4);
	if (!(frame4.itemMax.x > frame4.itemMin.x && frame4.itemMax.y > frame4.itemMin.y))
	{
		fail("E_IMGUI_ORACLE", "复选框测量帧的独立 oracle 矩形无效（Checkbox 没有被画出来？）");
	}
	probeRectMin = frame4.itemMin;
	probeRectMax = frame4.itemMax;
	probeRectValid = true;
	FrameResult const frame5 = stepFrame(5, "checkbox", true, checkboxCenter, 1, false);
	FrameResult const frame6 = stepFrame(6, "checkbox", true, checkboxCenter, 0, false);
	FrameResult const frame7 = stepFrame(7, "checkbox", true, checkboxCenter, -1, false);

	for (int extra = 8; extra < ctx.headlessFrames; ++extra)
	{
		stepFrame(extra, "both", false, ImVec2(0.0f, 0.0f), -1, false);
	}

	std::array<FrameResult const*, 8> const frames{ &frame0, &frame1, &frame2, &frame3,
	                                                &frame4, &frame5, &frame6, &frame7 };
	for (std::size_t index = 0; index < frames.size(); ++index)
	{
		FrameResult const* frame = frames[index];
		if (frame->reading.bound != 1)
		{
			fail("E_IMGUI_BIND", "C# 探针经 get_interface_api 取不到 IImGui（bound=0，error=" +
			                         frame->reading.error + "）");
		}
		// Begin 只在测量帧（0/4）判：它保证 rect 来自一个真正展开的窗口；交互帧的成败由
		// Button/Checkbox 读数直接判，红态里不转发控件导致窗口收缩时，先报控件专属错误更能定位。
		if ((index == 0u || index == 4u) && frame->reading.begin != 1)
		{
			fail("E_IMGUI_BEGIN", "IImGui.Begin 返回 false（窗口没展开，标签「绑定测试窗」写死值不符？）");
		}
	}

	// ---- 按钮：无点击 false → 按下 → 释放 true → 之后回 false ----
	if (frame0.reading.button != 0)
	{
		fail("E_IMGUI_BUTTON_NONE", "无点击帧 Button 返回 true（没有输入却报点击）");
	}
	if (frame1.reading.button != 0)
	{
		fail("E_IMGUI_BUTTON_NONE", "按下帧 Button 返回 true（ImGui 的点击发生在释放帧）");
	}
	if (frame2.reading.button != 1)
	{
		fail("E_IMGUI_BUTTON", "矩形中心按下+释放之后 Button 仍返回 false（ImGuiBinding::Button 没有转发？）");
	}
	if (frame3.reading.button != 0)
	{
		fail("E_IMGUI_BUTTON_NONE", "点击之后的无点击帧 Button 仍返回 true（点击状态没有回落）");
	}

	// ---- 复选框：无点击 0 → 按下 0 → 释放 1（翻转）→ 之后保持 1 ----
	if (frame4.reading.checkboxValue != 0)
	{
		fail("E_IMGUI_CHECKBOX", "无点击帧 Checkbox 初值不是 false");
	}
	if (frame5.reading.checkboxValue != 0)
	{
		fail("E_IMGUI_CHECKBOX", "按下帧 Checkbox 已经翻转（ImGui 的翻转发生在释放帧）");
	}
	if (frame6.reading.checkboxValue != 1 || frame6.reading.checkbox != 1)
	{
		fail("E_IMGUI_CHECKBOX", "矩形中心按下+释放之后 Checkbox 没有翻转（ImGuiBinding::Checkbox 没有转发？）");
	}
	if (frame7.reading.checkboxValue != 1 || frame7.reading.checkbox != 1)
	{
		fail("E_IMGUI_CHECKBOX", "点击之后 Checkbox 的值没有保持（又翻回去了？）");
	}

	// ---- 独立 oracle 位置：与写死期望差 ≤2px（spec「位置 MUST 写死期望±2px」）----
	// 期望值由**首次运行的独立 oracle 读数**确定（相对主视口左上 = 窗口客户区左上，避开 OS 窗口
	// 摆放位置的影响）；不是从绑定或 C# 自报里拿的。读数与截图证据见 evidence/2.1-*、2.2-*。
	// 实测（imgui-editor-framework 2.1 字体门控生效后的运行，窗口 720x480、默认字体 + 中文字体合并）：
	//   按钮 (68,87)-(115,106)、复选框 (68,87)-(130,106)。中文真字形比 '?' 宽：按钮右沿 97→115，
	//   复选框右沿 112→130；左沿与上下沿不变（控件仍从内容原点 (68,87) 开始）。
	constexpr float kExpectedButtonMinX = 68.0f;
	constexpr float kExpectedButtonMinY = 87.0f;
	constexpr float kExpectedButtonMaxX = 115.0f;
	constexpr float kExpectedButtonMaxY = 106.0f;
	constexpr float kExpectedCheckboxMinX = 68.0f;
	constexpr float kExpectedCheckboxMinY = 87.0f;
	constexpr float kExpectedCheckboxMaxX = 130.0f;
	constexpr float kExpectedCheckboxMaxY = 106.0f;

	ImVec2 const viewportPos = frame0.viewportPos;
	auto relative = [viewportPos](ImVec2 point) {
		return ImVec2(point.x - viewportPos.x, point.y - viewportPos.y);
	};
	ImVec2 const buttonMin = relative(frame0.itemMin);
	ImVec2 const buttonMax = relative(frame0.itemMax);
	ImVec2 const checkboxMin = relative(frame4.itemMin);
	ImVec2 const checkboxMax = relative(frame4.itemMax);
	CA_LOG("TestImGuiBinding 独立 oracle（相对主视口）：按钮 ({:.1f},{:.1f})-({:.1f},{:.1f})、"
	       "复选框 ({:.1f},{:.1f})-({:.1f},{:.1f})；绝对坐标按钮 ({:.1f},{:.1f})-({:.1f},{:.1f})",
	       buttonMin.x, buttonMin.y, buttonMax.x, buttonMax.y, checkboxMin.x, checkboxMin.y, checkboxMax.x,
	       checkboxMax.y, frame0.itemMin.x, frame0.itemMin.y, frame0.itemMax.x, frame0.itemMax.y);
	auto outsideTolerance = [](float actual, float expected) {
		const float difference = actual - expected;
		return difference > 2.0f || difference < -2.0f;
	};
	auto insideWindow = [width, height](ImVec2 min, ImVec2 max) {
		return min.x >= 0.0f && min.y >= 0.0f && max.x <= static_cast<float>(width) &&
		       max.y <= static_cast<float>(height);
	};
	if (!insideWindow(buttonMin, buttonMax) || !insideWindow(checkboxMin, checkboxMax))
	{
		fail("E_IMGUI_ORACLE_BOUNDS", "控件矩形不在窗口客户区内（按钮/复选框的 oracle 取错了 item？）");
	}
	if (outsideTolerance(buttonMin.x, kExpectedButtonMinX) ||
	    outsideTolerance(buttonMin.y, kExpectedButtonMinY) ||
	    outsideTolerance(buttonMax.x, kExpectedButtonMaxX) ||
	    outsideTolerance(buttonMax.y, kExpectedButtonMaxY))
	{
		fail("E_IMGUI_ORACLE_POS", "Button 矩形与写死期望差超过 2px：实际 (" +
		                               std::to_string(buttonMin.x) + "," + std::to_string(buttonMin.y) +
		                               ")-(" + std::to_string(buttonMax.x) + "," +
		                               std::to_string(buttonMax.y) + ")");
	}
	if (outsideTolerance(checkboxMin.x, kExpectedCheckboxMinX) ||
	    outsideTolerance(checkboxMin.y, kExpectedCheckboxMinY) ||
	    outsideTolerance(checkboxMax.x, kExpectedCheckboxMaxX) ||
	    outsideTolerance(checkboxMax.y, kExpectedCheckboxMaxY))
	{
		fail("E_IMGUI_ORACLE_POS", "Checkbox 矩形与写死期望差超过 2px：实际 (" +
		                               std::to_string(checkboxMin.x) + "," +
		                               std::to_string(checkboxMin.y) + ")-(" +
		                               std::to_string(checkboxMax.x) + "," +
		                               std::to_string(checkboxMax.y) + ")");
	}

	ctx.pGPUBackend->WaitIdle();
	CA_LOG("TestImGuiBinding 通过：Button 无点击=false / 按下+释放=true / 回 false；Checkbox 注入后翻转并保持；"
	       "独立 oracle 位置与写死期望吻合（±2px）；窗口标题「绑定测试窗」、按钮「点击我」");
}

// ---- TestIOErrorChannel（io-error-channel 任务 1.2 / 1.3 / 1.4 / 1.5 / 5.1）----
// 批式读写的失败通道，以及资源加载失败的透出。每条判据各自打印一行读数、各自记判定，最后统一判红绿 ——
// 这样改动前的一次运行里 1.2 / 1.3 / 1.4① / 1.4② / 1.5 / 5.1 的**真实读数逐条可辨**，不会被前一条
// 失败挡住。临时文件全部落在统一临时根（`<仓库根>\tmp`，见 `cacore::CascadedTemp`）的 `io_error_channel_probe\` 下，用完删除（异常路径也删，见 TempDirGuard）；
// 5.1 用一个资源字典里没有、磁盘上也不存在的名字，不碰 `CAAssets` 里的真实资产。
namespace
{
	// 5.1 的探针资源类型：`GetOrLoadResource` 的模板便利入口要求一个可默认构造的 `IResource` 派生类型。
	// 路径不存在时 `Batch()` 在反序列化之前就抛 `io_error`，所以下面两个成员不该被调到；
	// 一旦被调到（说明批创建期的探测没拦住），这里抛的异常会把 5.1 判红。
	class MissingAssetResourceProbe : public IResource
	{
	public:
		void Serialize(ca_io::WBatch* /*inWriter*/) override { throw std::runtime_error("E_IO_PROBE_SERIALIZE"); }
		void Deserialize(ca_io::IOBatch* /*inReader*/) override { throw std::runtime_error("E_IO_PROBE_DESERIALIZE"); }
	};

	// 一条「必须抛 ca_io::io_error 且消息点名路径」的判据读数。
	struct IoThrowReading
	{
		bool threw = false;     // 抛的是不是 ca_io::io_error
		bool namedPath = false; // 消息里有没有那个路径
		char actual[320] = {};  // 实际发生的事（失败时直接看这一行）

		bool Passed() const { return threw && namedPath; }
	};

	// 跑一个应当失败的调用，把「有没有抛、抛的是什么、消息点没点名路径」都变成读数，不向外抛异常 ——
	// 好让同一轮里其余判据照常跑。
	template <typename Fn>
	IoThrowReading ProbeThrow(char const* expectedPath, Fn&& action)
	{
		IoThrowReading reading;
		try
		{
			action();
			std::snprintf(reading.actual, sizeof(reading.actual), "没有抛异常（静默成功）");
		}
		catch (ca_io::io_error const& e)
		{
			reading.threw = true;
			// 直接对 `what()` 的字符缓冲做子串查找：本进程里 std::string 的堆缓冲在跨 catch 边界
			// 有已知问题（见 `g_errorDetail` 的注释），这里不再多复制一份 std::string。
			reading.namedPath = std::strstr(e.what(), expectedPath) != nullptr;
			std::snprintf(reading.actual, sizeof(reading.actual), "ca_io::io_error：%s", e.what());
		}
		catch (std::exception const& e)
		{
			std::snprintf(reading.actual, sizeof(reading.actual), "非 ca_io::io_error 的异常：%s", e.what());
		}
		catch (...)
		{
			// 这个分支也会接住**模块 DLL 抛来的 std 异常**：本可执行文件的目标带
			// `-D_HAS_EXCEPTIONS=0`（从 Jolt 的接口定义继承），那个模式下 `std::exception` 是
			// `<exception>` 里的 `stdext::exception`（名字不同、布局也不同），所以
			// `catch (std::exception const&)` 匹配不上 DLL 抛的 `std::filesystem::filesystem_error`。
			// `ca_io::io_error` 不受影响：它自己的类型名两边一致，上面的第一个 catch 按名字就能接住。
			std::snprintf(reading.actual, sizeof(reading.actual), "未知类型的异常（不是 ca_io::io_error）");
		}
		return reading;
	}

	// 写一个指定字节数的文件：内容按序号填（第 i 个字节 = i），便于核对读到的位置对不对。
	bool WriteProbeFile(std::filesystem::path const& path, std::size_t size)
	{
		std::ofstream out(path, std::ios::out | std::ios::binary | std::ios::trunc);
		if (!out.is_open())
			return false;
		for (std::size_t i = 0; i < size; ++i)
		{
			const char byte = static_cast<char>(i);
			out.write(&byte, 1);
		}
		out.close();
		return true;
	}

	// 判据失败时也要把临时文件删掉：抛异常退出时由析构负责。
	struct TempDirGuard
	{
		std::filesystem::path root;
		~TempDirGuard()
		{
			std::error_code ignored;
			std::filesystem::remove_all(root, ignored);
		}
	};
} // namespace

void TestIOErrorChannel(TestContext& ctx)
{
	auto* pIOManager = ctx.pModuleManager->GetInstance<ca_io::IOManager>();
	if (pIOManager == nullptr)
	{
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "取不到 ca_io::IOManager（IOManager_FS 模块没加载成功）");
		throw std::runtime_error("E_IO_NO_MODULE");
	}
	if (ctx.pResourceManagingSystem == nullptr)
	{
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "取不到 ResourceManagingSystem（资源模块没加载成功）");
		throw std::runtime_error("E_IO_NO_RESOURCE_SYSTEM");
	}

	struct SubCheck
	{
		char const* id = "";
		char const* subject = "";
		bool passed = false;
		char reading[384] = {};
	};
	std::vector<SubCheck> checks;
	auto addCheck = [&checks](char const* id, char const* subject, bool passed, char const* reading) {
		SubCheck check;
		check.id = id;
		check.subject = subject;
		check.passed = passed;
		std::snprintf(check.reading, sizeof(check.reading), "%s", reading);
		checks.push_back(check);
	};

	TempDirGuard tempGuard;
	// temp-dirs-to-workspace 1.2 读数键：统一临时根（首次调用解析并缓存；仓库外运行时这里抛
	// `找不到仓库根，请设 CASCADED_TMP_DIR`，本用例随即失败且不写任何系统临时目录）。
	std::filesystem::path const tmpRoot = cacore::CascadedTemp::Root();
	std::cout << "tmp_root=" << tmpRoot.string() << std::endl;
	tempGuard.root = tmpRoot / "io_error_channel_probe";
	std::error_code ignored;
	std::filesystem::remove_all(tempGuard.root, ignored);
	std::filesystem::create_directories(tempGuard.root, ignored);

	// ---- 1.2 创建期探测：不存在的路径必须在 `Batch()` 就抛 `io_error` 并点名路径 ----
	{
		std::string const missingText = (tempGuard.root / "missing_input.bin").string();
		const IoThrowReading reading = ProbeThrow(missingText.c_str(), [&]() {
			auto batch = pIOManager->Batch(missingText);
		});
		addCheck("1.2", "不存在的路径在 IOManager::Batch 抛 ca_io::io_error 且点名路径", reading.Passed(),
		         reading.actual);
	}

	// ---- 1.3 越界读：拒绝并报告 false，且批内位置不推进（用「拒绝之后再读一段必须仍被接受」核位置）----
	{
		std::filesystem::path const filePath = tempGuard.root / "sixteen_bytes.bin";
		bool firstAccepted = false;
		bool overrunRejected = false;
		bool positionKept = false;
		bool headCorrect = false;
		bool tailCorrect = false;
		char readingText[384] = {};
		if (!WriteProbeFile(filePath, 16))
		{
			std::snprintf(readingText, sizeof(readingText), "构造失败：写不出 16 字节临时文件 %s",
			              filePath.string().c_str());
		}
		else
		{
			std::string const fileText = filePath.string();
			try
			{
				auto batch = pIOManager->Batch(fileText);
				unsigned char head[8] = {};
				unsigned char overrunTarget[16] = {}; // 越界那次的目标单独一块，旧实现真写进来也不越界
				unsigned char tail[8] = {};
				firstAccepted = batch->Read(8, head);
				overrunRejected = !batch->Read(16, overrunTarget);
				positionKept = batch->Read(8, tail);
				batch->SubmitAndWait();
				headCorrect = true;
				tailCorrect = true;
				for (std::size_t i = 0; i < 8; ++i)
				{
					headCorrect = headCorrect && head[i] == static_cast<unsigned char>(i);
					tailCorrect = tailCorrect && tail[i] == static_cast<unsigned char>(i + 8);
				}
				std::snprintf(readingText, sizeof(readingText),
				              "首读 8 字节被接受=%d、越界读 16 字节被拒=%d、拒绝后再读 8 字节仍被接受（位置未推进）=%d、"
				              "头 8 字节内容符合=%d、尾 8 字节内容符合=%d",
				              firstAccepted ? 1 : 0, overrunRejected ? 1 : 0, positionKept ? 1 : 0,
				              headCorrect ? 1 : 0, tailCorrect ? 1 : 0);
			}
			catch (std::exception const& e)
			{
				std::snprintf(readingText, sizeof(readingText), "意外抛出异常：%s", e.what());
			}
			catch (...)
			{
				std::snprintf(readingText, sizeof(readingText), "意外抛出未知类型的异常");
			}
		}
		addCheck("1.3",
		         "越界读返回 false、批内位置不推进、已接受的读仍读得到正确字节",
		         firstAccepted && overrunRejected && positionKept && headCorrect && tailCorrect, readingText);
	}

	// ---- 1.4① 提交期打不开：先排队一次读，再删掉源文件，`SubmitAndWait` 必须在调用线程抛 `io_error` ----
	{
		std::filesystem::path const filePath = tempGuard.root / "deleted_after_batch.bin";
		std::string const fileText = filePath.string();
		bool const created = WriteProbeFile(filePath, 16);
		if (!created)
		{
			addCheck("1.4①", "排队读之后删除源文件，SubmitAndWait 抛 ca_io::io_error 点名路径", false,
			         "构造失败：写不出 16 字节临时文件");
		}
		else
		{
			const IoThrowReading reading = ProbeThrow(fileText.c_str(), [&]() {
				auto batch = pIOManager->Batch(fileText);
				unsigned char buffer[16] = {};
				batch->Read(16, buffer); // 必须先排队：空批在 SubmitAndWait 首行就返回
				std::error_code removeError;
				std::filesystem::remove(filePath, removeError);
				batch->SubmitAndWait();
			});
			addCheck("1.4①", "排队读之后删除源文件，SubmitAndWait 抛 ca_io::io_error 点名路径", reading.Passed(),
			         reading.actual);
		}
	}

	// ---- 1.4② 提交期短读（TOCTOU）：创建期尺寸 16，提交前截短到 8，`gcount()` 检查必须抓到 ----
	{
		std::filesystem::path const filePath = tempGuard.root / "truncated_after_batch.bin";
		std::string const fileText = filePath.string();
		bool const created = WriteProbeFile(filePath, 16);
		if (!created)
		{
			addCheck("1.4②", "排队读之后把源文件截短到 8 字节，SubmitAndWait 抛 ca_io::io_error 点名路径", false,
			         "构造失败：写不出 16 字节临时文件");
		}
		else
		{
			const IoThrowReading reading = ProbeThrow(fileText.c_str(), [&]() {
				auto batch = pIOManager->Batch(fileText);
				unsigned char buffer[16] = {};
				batch->Read(16, buffer); // 创建期尺寸 16，越界检查放行
				std::error_code resizeError;
				std::filesystem::resize_file(filePath, 8, resizeError);
				batch->SubmitAndWait();
			});
			addCheck("1.4②", "排队读之后把源文件截短到 8 字节，SubmitAndWait 抛 ca_io::io_error 点名路径",
			         reading.Passed(), reading.actual);
		}
	}

	// ---- 1.5 写目标打不开：父目录不存在，`SubmitAndWait` 必须在调用线程抛 `io_error` 点名路径 ----
	{
		std::string const unwritableText = (tempGuard.root / "no_such_dir" / "output.bin").string();
		const IoThrowReading reading = ProbeThrow(unwritableText.c_str(), [&]() {
			auto batch = pIOManager->WriteBatch(unwritableText);
			unsigned char payload[16] = {};
			batch->Write(16, payload); // 必须先排队：空批在 SubmitAndWait 首行就返回
			batch->SubmitAndWait();
		});
		addCheck("1.5", "写目标打不开（父目录不存在）时 SubmitAndWait 抛 ca_io::io_error 点名路径",
		         reading.Passed(), reading.actual);
	}

	// ---- 5.1 资源层透出：资源字典里没有、磁盘上也不存在的资产路径，加载必须抛 `io_error` 点名路径 ----
	{
		char const* const kMissingAssetName = "__io_error_channel_missing__.res";
		const IoThrowReading reading = ProbeThrow(kMissingAssetName, [&]() {
			cacore::PathHash const key{ castl::string(kMissingAssetName) };
			ctx.pResourceManagingSystem->GetOrLoadResource<MissingAssetResourceProbe>(key);
		});
		addCheck("5.1", "经 GetOrLoadResource 加载缺失资产路径抛 ca_io::io_error 点名该路径", reading.Passed(),
		         reading.actual);
	}

	// ---- 汇总：逐条打印读数，再统一判红绿 ----
	std::string failedIds;
	for (auto const& check : checks)
	{
		CA_LOG("[I/O 错误通道 {}] {}：{} ⇒ {}", check.id, check.subject,
		       check.passed ? "判据成立" : "判据不成立", check.reading);
		if (!check.passed)
		{
			failedIds += check.id;
			failedIds += " ";
		}
	}
	if (!failedIds.empty())
	{
		std::snprintf(g_errorDetail, sizeof(g_errorDetail),
		              "I/O 错误通道判据不成立：%s（逐条读数见 test_output/TestIOErrorChannel.log）",
		              failedIds.c_str());
		throw std::runtime_error("E_IO_ERROR_CHANNEL");
	}
	CA_LOG("TestIOErrorChannel 通过：{} 条判据全部成立（1.2 / 1.3 / 1.4① / 1.4② / 1.5 / 5.1）", checks.size());
}

// ---- Helpers (added for diagnostics) ----

static void createDirectoryIfNeeded(const char* path)
{
	CreateDirectoryA(path, NULL);
}

// 任务 2.1（design D3）：headless 跑前只清 `test_output/*.log` —— 同名日志跨运行 / 跨后端串味是病根；
// json/png 是跨运行累积产物（C# 像素判据多 run 对账、跨后端 PNG 对比依赖它们），不能删。
static int CleanupStaleLogs(char const* path)
{
	int removed = 0;
	std::error_code ec;
	std::filesystem::directory_iterator entry(path, ec);
	if (ec)
	{
		return 0;
	}
	for (auto const& item : entry)
	{
		if (!item.is_regular_file(ec))
		{
			ec.clear();
			continue;
		}
		if (item.path().extension() != ".log")
		{
			continue;
		}
		std::error_code removeError;
		if (std::filesystem::remove(item.path(), removeError) && !removeError)
		{
			++removed;
		}
	}
	return removed;
}

// `g_errorDetail`（失败细节的静态缓冲，理由见它自己的声明处）声明在 `TestIOErrorChannel` 之前，
// 这里直接用；`appendJsonResult` 按 `char*` 把它写进结果文件。
static void appendJsonResult(std::ofstream& jsonFile, bool& isFirst,
	const char* testName, const char* status,
	long long durationMs, int exitCode, const char* error)
{
	if (!jsonFile.is_open()) return;

	if (isFirst)
	{
		jsonFile << "[\n";
		isFirst = false;
	}
	else
	{
		jsonFile << ",\n";
	}

	jsonFile << "  {\"name\":\"" << testName
		<< "\",\"status\":\"" << status
		<< "\",\"duration_ms\":" << durationMs
		<< ",\"exit_code\":" << exitCode;
	if (error)
	{
		jsonFile << ",\"error\":\"" << error << "\"";
	}
	jsonFile << "}";
	jsonFile.flush();
}

static void closeJsonArray(std::ofstream& jsonFile, bool isFirst)
{
	if (!jsonFile.is_open()) return;
	if (isFirst)
	{
		jsonFile << "[\n";
	}
	jsonFile << "\n]\n";
	jsonFile.close();
}

// ---- Entry Point ----

// 层 ②：C# 宿主可用性（docs/testing.md 的两层测试里的第 ② 层）。
// 只断言进程内状态；"坏的时候会不会响"由 Tools/check_csharp_host_failures.py 在层 ③ 覆盖。
// 怎么把它弄红：把 Host.cs 里 Tick 的 `return s_tickCount;` 改成 `return 0;` —— 只有这一条会红。
void TestScriptHost(TestContext& ctx)
{
	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		throw std::runtime_error("IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		throw std::runtime_error(std::string("托管侧不可用：") + pScriptHost->LastError());
	}
	if (pScriptHost->LastError()[0] != '\0')
	{
		throw std::runtime_error(std::string("托管侧可用但 LastError 非空：") + pScriptHost->LastError());
	}

	int32_t first = pScriptHost->Tick(0.016);
	if (first != 1)
	{
		throw std::runtime_error("第一次跨边界 Tick 期望回值 1，实际 " + std::to_string(first));
	}

	int32_t second = pScriptHost->Tick(0.016);
	if (second != 2)
	{
		throw std::runtime_error("第二次跨边界 Tick 期望回值 2（证明状态在托管侧保留了），实际 " +
			std::to_string(second));
	}

	if (pScriptHost->LastError()[0] != '\0')
	{
		throw std::runtime_error(std::string("两次 Tick 之后 LastError 非空：") + pScriptHost->LastError());
	}

	CA_LOG("TestScriptHost 通过：IsAvailable=true、Tick 回值 1 → 2、LastError 为空");
}

// 端到端：C# 侧建窗（`csharp-window-creation` 任务 2.7）。
// 与 TestScriptHost 的区别是它**真的建一个窗口**并把两个实例都登记给 CSharpHost：
// 编号 1 = IWindow（IWindow 的方法表）、编号 2 = IWindowSystem（NewWindow / GetWindowCount 那张表）。
// 不登记实例时 `OnGetInterfaceApi` 一律返回 0，托管侧只能读到「写入 0 字节、实例 0」——
// 所以「登记过」本身就是这条测试要证明的东西。
void TestCSharpWindow(TestContext& ctx)
{
	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		throw std::runtime_error("IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		throw std::runtime_error(std::string("托管侧不可用：") + pScriptHost->LastError());
	}

	// 基线必须在建窗**之前**读，否则「比基线 +1」这句话没有对照。
	int32_t const countBaseline = ctx.pWindowSystem->GetWindowCount();
	auto newWindow = ctx.pWindowSystem->NewWindow(800, 600, "CSharp Window");
	if (newWindow.expired())
	{
		throw std::runtime_error("IWindowSystem::NewWindow 返回了空弱引用");
	}
	auto window = newWindow.lock();

	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, window.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);

	// 任务 3.2：显示器读数的两侧探针。C++ 侧每次读都打一行固定格式；托管侧在同一个 Tick 里用
	// 生成的 `GetMonitor` 表面读同一个编号并打自己那行，`Tools/check_window_system_bindings.py`
	// 逐字段对拍（两个矩形 + DPI）；负数与不小于数量的编号必须抛 `IWindowSystemException`（1006）。
	{
		// 显示器列表在 `UpdateSystem` 里刷新（`UpdateMonitors`）；不先泵一帧，两侧都只会读到 0 个显示器。
		ctx.pWindowSystem->UpdateSystem();
		auto logMonitor = [](char const* tag, int monitorId, cawindow::MonitorInfo const& info) {
			CA_LOG("[C++ GetMonitor] {} id={} rect=({},{},{},{}) work=({},{},{},{}) dpi={}", tag, monitorId,
			       info.m_MonitorRect.x, info.m_MonitorRect.y, info.m_MonitorRect.width, info.m_MonitorRect.height,
			       info.m_WorkAreaRect.x, info.m_WorkAreaRect.y, info.m_WorkAreaRect.width,
			       info.m_WorkAreaRect.height, info.m_DPIScale);
		};
		const int monitorCount = ctx.pWindowSystem->GetMonitorCount();
		CA_LOG("[C++ GetMonitor] count={}", monitorCount);
		if (monitorCount > 0)
		{
			logMonitor("probe=1", 0, ctx.pWindowSystem->GetMonitor(0));
		}
		else
		{
			CA_LOG("[C++ GetMonitor] 没有显示器，跳过 0 号读数");
		}
		// 原生实现对越界编号用 `castl::clamp`，这里把它的真实行为记下来：绑定层 MUST 在调用原生
		// 实现之前拦下 -1，所以下面这行读数只用于证明"原生确实会返回另一个显示器"，不是期望结果。
		logMonitor("clamp", -1, ctx.pWindowSystem->GetMonitor(-1));
	}

	int cppWidth = 0;
	int cppHeight = 0;
	window->GetWindowSize(cppWidth, cppHeight);
	CA_LOG("C++ 侧窗口尺寸 = {} x {}（托管侧随后用同一张表读一次；不登记实例这一段读不到）", cppWidth,
	       cppHeight);
	// 任务 5.4：这一份实现归属哪个窗口系统，必须在窗口还活着的时候读（下面 `window.reset()` 之后就没了）
	void* const realWindowOwner = window->GetWindowSystem();

	// 任务 2.3：脚本在**进程的第一次成功绑定之后**建一个常驻窗口，只建一次。
	// 所以这个加号分两种情况（全量跑时脚本早在更早的测试里就建过窗了）：
	//   - 这一 Tick 是进程的第一次 Tick（回值 1）⇒ 脚本在这里建窗，计数必须 +1；
	//   - 回值 > 1 ⇒ 脚本已经在更早的 Tick 里建过，这里**不该**再 +1（+1 才说明它重复建窗了）。
	int32_t const countBeforeScript = ctx.pWindowSystem->GetWindowCount();

	int32_t const scriptTickValue = pScriptHost->Tick(0.016);
	if (pScriptHost->LastError()[0] != '\0')
	{
		// 先把跨边界的文字拷成**具名** std::string 再拼、再抛（任务 4.4）：
		// 直接写成 `std::runtime_error(std::string("…") + pScriptHost->LastError())` 时，
		// 异常里的消息在出口处已经变成 0xDD（MSVC debug 堆的"已释放"填充），
		// 实测 `e.what()` 与结果文件里的 error 字段都是乱码，而 LastError() 自己返回的
		// 62 字节是对的（`E5 8F 96 …` = "取 IWin…"）。分开写让临时量的生命周期明确。
		// 实测：短于 SSO 阈值的消息正常显示，长的变成 0xDD —— 根因是 mimalloc 与 ucrtbase
		// 两个堆共存（启动时那句 `mimalloc-redirect.dll seems to be initialized after ucrtbase.dll`）。
		// 所以跨 catch 边界只抛一句短码，详细文字走静态缓冲 `g_errorDetail`，报告直接按 char* 写出。
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "建窗 + Tick 之后 LastError 非空：%s",
		              pScriptHost->LastError());
		throw std::runtime_error("E_HANDLE_TABLE");
	}

	// 任务 2.3：脚本只建一次窗。这一 Tick 是进程第一次 Tick（回值 1）时计数必须 +1；
	// 否则说明脚本已在更早的 Tick 里建过，这里再加就说明它重复建窗了。两种情况都不许回落。
	{
		int32_t const countAfterScript = ctx.pWindowSystem->GetWindowCount();
		ctx.pWindowSystem->UpdateSystem();
		int32_t const countAfterScriptUpdate = ctx.pWindowSystem->GetWindowCount();
		bool const firstTick = scriptTickValue == 1;
		int32_t const expected = firstTick ? countBeforeScript + 1 : countBeforeScript;
		CA_LOG("脚本建窗计数：建窗前 {} → Tick(回值 {}) 之后 {} / UpdateSystem 之后 {}（{}）", countBeforeScript,
		       scriptTickValue, countAfterScript, countAfterScriptUpdate,
		       firstTick ? "本 Tick 是进程第一次 Tick，期望 +1" : "脚本已在更早的 Tick 建过，期望不涨");
		if (countAfterScript != expected)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail),
			              "脚本建窗计数不符：Tick 回值 %d（%s）、Tick 之后 = %d、建窗前 = %d（期望 %d）", scriptTickValue,
			              firstTick ? "进程第一次 Tick，期望 +1" : "脚本早建过，期望不涨", countAfterScript,
			              countBeforeScript, expected);
			throw std::runtime_error("E_SCRIPT_WINDOW");
		}
		if (countAfterScriptUpdate != countAfterScript)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail),
			              "脚本建的窗口被回收了：UpdateSystem 之后 = %d、建窗后 = %d（脚本没关窗，不许回落）",
			              countAfterScriptUpdate, countAfterScript);
			throw std::runtime_error("E_SCRIPT_KEEP");
		}
	}

	CA_LOG("TestCSharpWindow 通过：窗口已登记（编号 1 = IWindow、编号 2 = IWindowSystem），"
	       "两侧尺寸读数见 test_output/TestCSharpWindow.log");

	// 任务 2.8：关窗与回收。回收**只发生在 `UpdateSystem` 里**，不显式调它就永远回不到基线。
	int32_t const countAfterCreate = ctx.pWindowSystem->GetWindowCount();
	window->CloseWindow();
	bool const shouldCloseCpp = window->WindowShouldClose();
	// 回收条件是 `use_count() == 1 && WindowShouldClose()` —— 测试自己手里这条 shared_ptr
	// 就是"多出来的那一个"：不放掉它，计数永远回不到基线（实测：不放掉 → 建窗后 1、回收后仍 1）。
	window.reset();
	CA_LOG("关窗：建窗后计数 = {}、C++ 侧 WindowShouldClose = {}（泵帧前，两侧都应为真）",
	       countAfterCreate, shouldCloseCpp ? 1 : 0);
	pScriptHost->Tick(0.016);
	int32_t const countAfterPump = ctx.pWindowSystem->GetWindowCount();
	ctx.pWindowSystem->UpdateSystem();
	int32_t const countAfterUpdate = ctx.pWindowSystem->GetWindowCount();
	CA_LOG("关窗后计数：基线 {} → 建窗后 {} / 泵帧后 {} / UpdateSystem 之后 {}", countBaseline, countAfterCreate, countAfterPump,
	       countAfterUpdate);
	if (!shouldCloseCpp)
	{
		throw std::runtime_error("CloseWindow 之后 C++ 侧 WindowShouldClose 仍为假");
	}
	if (countAfterUpdate >= countAfterCreate)
	{
		throw std::runtime_error("UpdateSystem 之后窗口计数没有回落（建窗后 " +
			std::to_string(countAfterCreate) + "、回收后 " + std::to_string(countAfterUpdate) + "）");
	}

	// 任务 5.5：**表面建的窗口**走一整圈 —— 托管侧在第三次 Tick 里 `NewWindow` → 读尺寸 → 关窗 →
	// `Dispose`，引擎侧只看得到这里的计数：建出来的那一个让计数 +1，泵帧 + UpdateSystem 之后回基线。
	// 这一段刻意不再裸调 C ABI 入口（建窗 / 解句柄 / 读尺寸 / 关窗 / 读错误码 全部改由托管表面做）——
	// 那几条入口由 `Test/CoreTests` 的绑定用例直接对着产物验，这里只验"两侧读数一致"。
	//
	// `csharp-visible-window` 任务 1.1：脚本（`UserScript.OnEngineReady`）会建一个**常驻**窗口，从第一次
	// Tick 起就一直在计数里。所以下面两条断言的基线必须**就地重读**，而且不能再取"第一次 Tick 之后"
	// —— 那时引擎自己那个 800×600 窗口还在（它要到下面这次 `UpdateSystem()` 之后才被回收），基线会把
	// 它算进去，`+1` 就永远差 1。取在这里：引擎窗口已回收、脚本窗（若已建）已在计数里。
	int32_t const countSurfaceBaseline = ctx.pWindowSystem->GetWindowCount();
	pScriptHost->Tick(0.016);
	int32_t const countAfterSurfaceTick = ctx.pWindowSystem->GetWindowCount();
	ctx.pWindowSystem->UpdateSystem();
	int32_t const countAfterSurfaceUpdate = ctx.pWindowSystem->GetWindowCount();
	CA_LOG("表面建窗计数：基线 {} → Tick #3 之后 {} / UpdateSystem 之后 {}（托管侧在这一次 Tick 里建窗 + 读尺寸 + 关窗 + 释放）",
	       countSurfaceBaseline, countAfterSurfaceTick, countAfterSurfaceUpdate);
	if (pScriptHost->LastError()[0] != '\0')
	{
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "表面建窗那一次 Tick 之后 LastError 非空：%s",
		              pScriptHost->LastError());
		throw std::runtime_error("E_SURFACE_WINDOW");
	}
	if (countAfterSurfaceTick != countSurfaceBaseline + 1)
	{
		std::snprintf(g_errorDetail, sizeof(g_errorDetail),
		              "托管侧通过表面建的窗口没有出现在计数里：Tick #3 之后 = %d、基线 = %d（期望 +1）",
		              countAfterSurfaceTick, countSurfaceBaseline);
		throw std::runtime_error("E_SURFACE_COUNT");
	}
	if (countAfterSurfaceUpdate != countSurfaceBaseline)
	{
		std::snprintf(g_errorDetail, sizeof(g_errorDetail),
		              "表面建的窗口没有被回收：UpdateSystem 之后计数 = %d、基线 = %d（期望回基线）",
		              countAfterSurfaceUpdate, countSurfaceBaseline);
		throw std::runtime_error("E_SURFACE_RECYCLE");
	}

	// 任务 5.4：同一个接口登记**两份实现**，按实例名各取各的，互不影响。
	// 判据三条：① 按名取到的指针就是各自那一份；② 第二份上的窗口 `GetWindowSystem()` 回它自己
	// （指针相等）；③ 第一份不受影响 —— 按第一个实例名取到的仍是它，默认那一份也是它。
	// 失败细节一律写进 `g_errorDetail`、只抛短码（同上）。
	{
		fake_window::System fakeSystem;
		pScriptHost->SetInterfaceInstance(2, kFakeWindowSystemInstanceName, &fakeSystem);
		void* const realByName = pScriptHost->GetInterfaceInstance(2, kRealWindowSystemInstanceName);
		void* const fakeByName = pScriptHost->GetInterfaceInstance(2, kFakeWindowSystemInstanceName);
		if (realByName != ctx.pWindowSystem || fakeByName != &fakeSystem)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail),
			              "按实例名取实例取错了：真实那份 = %p（期望 %p）、第二份 = %p（期望 %p）", realByName,
			              static_cast<void*>(ctx.pWindowSystem), fakeByName, static_cast<void*>(&fakeSystem));
			throw std::runtime_error("E_INSTANCE_NAME");
		}
		if (pScriptHost->GetInterfaceInstance(2, nullptr) != ctx.pWindowSystem)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail),
			              "默认那一份被第二份登记影响了（应仍是最先登记的真实窗口系统 %p，实际 %p）",
			              static_cast<void*>(ctx.pWindowSystem), pScriptHost->GetInterfaceInstance(2, nullptr));
			throw std::runtime_error("E_INSTANCE_DEFAULT");
		}
		auto fakeWindow = fakeSystem.NewWindow(320, 240, "Fake Window", true, true, true, false).lock();
		if (!fakeWindow)
		{
			throw std::runtime_error("E_FAKE_WINDOW");
		}
		if (fakeWindow->GetWindowSystem() != &fakeSystem)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail),
			              "第二份上的窗口，GetWindowSystem() 回的是 %p，期望第二份 %p",
			              static_cast<void*>(fakeWindow->GetWindowSystem()), static_cast<void*>(&fakeSystem));
			throw std::runtime_error("E_FAKE_OWNER");
		}
		if (realWindowOwner != ctx.pWindowSystem)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail),
			              "第一份上的窗口，GetWindowSystem() 回的是 %p，期望第一份 %p —— 两份实现串了",
			              realWindowOwner, static_cast<void*>(ctx.pWindowSystem));
			throw std::runtime_error("E_REAL_OWNER");
		}
		CA_LOG("多实例读数：按名取到真实 = {} / 第二份 = {}；第二份窗口的 GetWindowSystem() 指向第二份，"
		       "第一份与默认那一份都不受影响",
		       static_cast<void const*>(realByName), static_cast<void const*>(fakeByName));
	}

	// 任务 4.2 的第二条：**未知接口编号不许静默返回 0**。
	// 造一次 `interfaceId = 9999` 的取表调用：返回值必须是 0，且 `LastError()` 里必须说明原因。
	// （原来用 9：那时 9 还没接线；2.3/2.4 把原生五类接到 8–12 之后 9 = GPUGraph 已是登记过的目标类型表，
	//   探针会撞上"版本/角色不符"的另一条错误文本。9999 不在登记表里，判据保持"未知编号必须点名"。）
	{
		uint32_t const rejected = pScriptHost->GetInterfaceApiForTest(9999u, nullptr, 1u, 0u, nullptr, nullptr);
		if (rejected != 0u)
		{
			throw std::runtime_error("未知接口编号 9 竟然取表成功（返回 " + std::to_string(rejected) + "）");
		}
		std::string const hostError = pScriptHost->LastError();
		if (hostError.find("未知接口编号") == std::string::npos)
		{
			throw std::runtime_error("未知接口编号 9 被静默拒绝：LastError() 里没有说明，实际内容 = \"" + hostError +
			                         "\"");
		}
		CA_LOG("未知接口编号读数：返回 0、LastError = {}", pScriptHost->LastError());
	}
}

// ---- 托管读数行与绑定对象句柄解析（csharp-native-direct-binding 4.1）----
// 桥退役后 C++ 用例不能再 dynamic_cast 适配器对象；改为读托管侧打出的机器可读读数行
// （`[托管 读数] ...`），并按行里的对象句柄从**进程级强句柄表**解析出真实的 `GPUGraph` /
// `GPUTexture` / `WindowHandle` —— 与托管侧持有的是同一个对象（同一张表、同一代际），
// 结构断言（pass 数、参数表、呈现清单、顶点流）与像素断言的强度不变。
namespace
{
	struct HostProbeReadings
	{
		std::map<std::string, std::string> values;
		std::string reject;
		bool found = false;

		bool Has(char const* key) const
		{
			return values.find(key) != values.end();
		}

		std::string const& Get(char const* key) const
		{
			static const std::string empty;
			auto it = values.find(key);
			return it == values.end() ? empty : it->second;
		}

		uint64_t U64(char const* key) const
		{
			return std::strtoull(Get(key).c_str(), nullptr, 10);
		}

		int64_t I64(char const* key) const
		{
			return std::strtoll(Get(key).c_str(), nullptr, 10);
		}
	};

	// 从本次用例自己的日志里读最后一条 `probe=<名字>` 的读数行（stdout 已被
	// runTestWithDiagnostics 重定向到 test_output/<用例名>.log）。
	bool ReadHostProbeReadings(char const* logPath, char const* probe, HostProbeReadings* out)
	{
		regression_log::FlushApplication();
		std::ifstream file(logPath);
		if (!file)
		{
			return false;
		}
		const std::string marker = std::string(" probe=") + probe + " ";
		std::string line;
		while (std::getline(file, line))
		{
			if (line.find("[托管 读数]") == std::string::npos || line.find(marker) == std::string::npos)
			{
				continue;
			}
			out->found = true;
			out->values.clear();
			out->reject.clear();
			const std::size_t rejectAt = line.find(" | reject=");
			const std::string head = rejectAt == std::string::npos ? line : line.substr(0, rejectAt);
			if (rejectAt != std::string::npos)
			{
				out->reject = line.substr(rejectAt + std::strlen(" | reject="));
			}
			std::istringstream stream(head);
			std::string token;
			while (stream >> token)
			{
				const std::size_t eq = token.find('=');
				if (eq == std::string::npos)
				{
					continue;
				}
				out->values[token.substr(0, eq)] = token.substr(eq + 1);
			}
		}
		if (out->found && out->U64("graphSelf") != 0 && (std::string_view(probe) == "referenced-mesh" ||
            std::string_view(probe) == "scene-state" || std::string_view(probe) == "script-task-scene"))
        {
            HostProbeReadings sample;
            if (ReadHostProbeReadings(logPath, "mesh-sample", &sample))
                out->values.insert(sample.values.begin(), sample.values.end());
        }
        return out->found;
	}

	// 从本次用例自己的日志里读 `[编辑器 读数] probe=editor ...` 行（editor-window-panel 1.2）：
	// 与上面的渲染读数同一套做法，只是标记行是编辑器自己的读数行。
	bool ReadEditorReadings(char const* logPath, HostProbeReadings* out)
	{
		regression_log::FlushApplication();
		std::ifstream file(logPath);
		if (!file)
		{
			return false;
		}
		const std::string marker = " probe=editor ";
		std::string line;
		out->found = false;
		while (std::getline(file, line))
		{
			if (line.find("[编辑器 读数]") == std::string::npos || line.find(marker) == std::string::npos)
			{
				continue;
			}
			out->found = true;
			out->values.clear();
			out->reject.clear();
			std::istringstream stream(line);
			std::string token;
			while (stream >> token)
			{
				const std::size_t eq = token.find('=');
				if (eq == std::string::npos)
				{
					continue;
				}
				out->values[token.substr(0, eq)] = token.substr(eq + 1);
			}
		}
		return out->found;
	}

	// Compare the browser's DOM with the independently published list-assets result.
	struct PublishedAssetCounts
	{
		std::string total, visible, outsideShaders;
		std::string Summary() const { return "共 " + total + " 条"; }
	};

	PublishedAssetCounts ReadPublishedAssetCounts(char const* path)
	{
		HostProbeReadings readings;
		if (!ReadEditorReadings(path, &readings) || std::atoi(readings.Get("asset_list_total").c_str()) <= 0)
			throw std::runtime_error("Missing nonempty list-assets result");
		return { readings.Get("asset_list_total"), readings.Get("asset_list_visible"), readings.Get("asset_list_outside_shaders") };
	}

	// 在本次用例自己的日志里找一行子串（M3：监听线程入队标记；M14/M11：服务禁用/关闭标记）。
	bool LogContains(char const* logPath, std::string const& needle)
	{
		regression_log::FlushApplication();
		std::ifstream file(logPath);
		if (!file)
		{
			return false;
		}
		std::string line;
		while (std::getline(file, line))
		{
			if (line.find(needle) != std::string::npos)
			{
				return true;
			}
		}
		return false;
	}

	// 取日志 / 读数文件里 `标记：值` 的行尾值（标记之后到行尾，去掉行尾空白）。
	// 用途：判据的期望值必须来自**服务自己解析出来的**那个值，而不是测试端另算一遍。
	// 背景（editor 批 1.11 遗留）：静态根从 CWD 相对改成绝对路径（程序集 / 进程目录下的 bin/editor-web）后，
	// `TestEditorWindowPanel` 仍用 `exists("editor-web/index.html")` 探测 —— cwd=仓库根时探测 false、
	// 服务却返 200，判据与服务实际行为脱节（全量回归里表现为 E_EDITOR_HTTP_PAGE）。改成读这条读数。
	bool ReadLoggedValue(char const* logPath, char const* marker, std::string* out)
	{
		regression_log::FlushApplication();
		std::ifstream file(logPath);
		if (!file)
		{
			return false;
		}
		const std::string needle = marker;
		std::string line;
		while (std::getline(file, line))
		{
			const std::size_t at = line.find(needle);
			if (at == std::string::npos)
			{
				continue;
			}
			std::string value = line.substr(at + needle.size());
			while (!value.empty() &&
			       (value.back() == '\r' || value.back() == '\n' || value.back() == ' '))
			{
				value.pop_back();
			}
			if (value.empty())
			{
				continue;
			}
			*out = value;
			return true;
		}
		return false;
	}

	// 句柄 = (代际 << 48) | 序号；测试进程里**没有**生成产物的句柄表（它在 CSharpHost 模块里），
	// 所以对象的核对走另一个口：托管读数行给出图的原生对象地址（对象由 C# 租约与图内引用保活），
	// 再用图里的附件 `ImageHandle` 拿到离屏纹理与窗口后台缓冲的 `shared_ptr` —— 与 C# 侧提交的
	// 是同一个对象（附件里的句柄在反序列化时从同一张对象表解析）。
	struct ProbeNativeObjects
	{
		graphics_backend::GPUGraph* graph = nullptr;
		graphics_backend::ImageHandle windowImage;
		graphics_backend::ImageHandle captureImage;
	};

	ProbeNativeObjects ResolveProbeObjects(HostProbeReadings const& readings)
	{
		ProbeNativeObjects objects;
		objects.graph = reinterpret_cast<graphics_backend::GPUGraph*>(
			static_cast<uintptr_t>(readings.U64("graphSelf")));
		if (objects.graph != nullptr)
		for (auto const& pass : objects.graph->GetRenderPasses())
		{
			for (auto const& attachment : pass.GetAttachments())
			{
				if (attachment.GetType() == graphics_backend::ImageHandle::ImageType::Backbuffer &&
					!objects.windowImage.IsValid())
				{
					objects.windowImage = attachment;
				}
				if (attachment.GetType() == graphics_backend::ImageHandle::ImageType::External &&
					!objects.captureImage.IsValid())
				{
					objects.captureImage = attachment;
				}
			}
		}
		if (auto* present = reinterpret_cast<graphics_backend::GPUGraph*>(static_cast<uintptr_t>(readings.U64("presentGraphSelf"))))
		{
			auto const& windows = present->GetFinalizePass().m_PresentBackBuffers;
			if (windows.size() == 1) objects.windowImage = windows[0];
		}
		return objects;
	}
}

// ---- TestCSharpTriangle（csharp-native-direct-binding 4.1）----
// C# 用自己的顶点字节、着色器路径、窗口与离屏目标建图并提交；原生侧按托管读数行里的句柄解析出
// 同一份 `GPUGraph` / `GPUTexture` / `WindowHandle`，读 pass 数、呈现清单与像素。
//
// Debug 自检模式（进程环境变量 `CASCADED_CSHARP_RENDER_SELFTEST`，C# 侧读同一份值）：
//   skip-draw 在调用层省略两次 `AddTrianglePass`（图 pass 数 2 → 0），以 `E_TRIANGLE_DRAW` 判红；
//   bad-vertex / skip-present / skip-wait 分别以 `E_TRIANGLE_PIXEL` / `E_TRIANGLE_PRESENT` /
//   `E_TRIANGLE_WAIT` 判红。
// `Tools/check_csharp_triangle.py` 逐后端对账正常（pass）与负向（fail + 对应错误码）。
void TestCSharpTriangle(TestContext& ctx)
{
	auto fail = [](char const* code, castl::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_TRIANGLE_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_TRIANGLE_HOST", castl::string("托管侧不可用：") + pScriptHost->LastError());
	}

	char modeBuffer[64] = {};
	::GetEnvironmentVariableA("CASCADED_CSHARP_RENDER_SELFTEST", modeBuffer, sizeof(modeBuffer));
	const std::string mode = modeBuffer;
	const bool skipDraw = mode == "skip-draw";
	const bool badVertex = mode == "bad-vertex";
	const bool skipPresent = mode == "skip-present";
	const bool skipWait = mode == "skip-wait";
	if (!(mode.empty() || skipDraw || badVertex || skipPresent || skipWait))
	{
		fail("E_TRIANGLE_MODE", castl::string("未知的自检模式：") + mode.c_str());
	}

	struct TriangleEnvGuard
	{
		~TriangleEnvGuard() { ::SetEnvironmentVariableA("CASCADED_CSHARP_RENDER_PROBE", nullptr); }
	} envGuard;
	::SetEnvironmentVariableA("CASCADED_CSHARP_RENDER_PROBE", "1");

	// 窗口接口实例：托管探针用 `IWindowSystem.NewWindow` 建自己的窗口并从它取窗口目标。
	auto newWindow = ctx.pWindowSystem->NewWindow(320, 240, "C# Triangle");
	auto windowKeepAlive = newWindow.lock();
	if (windowKeepAlive == nullptr)
	{
		fail("E_TRIANGLE_HOST", "IWindowSystem::NewWindow 返回了空弱引用");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowKeepAlive.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);

	const std::string baselineError = pScriptHost->LastError();
	const int32_t tickValue = pScriptHost->Tick(0.016);
	::SetEnvironmentVariableA("CASCADED_CSHARP_RENDER_PROBE", nullptr);
	const std::string hostError = pScriptHost->LastError();
	if (hostError != baselineError)
	{
		char detail[512] = {};
		std::snprintf(detail, sizeof(detail), "Tick(回值 %d) 之后 LastError 非空：%s", tickValue,
		              hostError.c_str());
		fail("E_TRIANGLE_HOST_ERROR", detail);
	}
	if (tickValue <= 0)
	{
		fail("E_TRIANGLE_TICK", "Tick 回值不是正数（探针没有执行）");
	}

	HostProbeReadings readings;
	if (!ReadHostProbeReadings("test_output/TestCSharpTriangle.log", "triangle", &readings))
	{
		fail("E_TRIANGLE_READINGS", "托管读数行 `[托管 读数] probe=triangle` 没有出现在日志里");
	}

	// 本用例是**第一个**渲染探针用例，之前跑的 `TestScriptHost` / `TestCSharpWindow` 都没有设置
	// 任何渲染开关 —— 探针开始前的原生调用计数必须全为 0。
	{
		const int64_t preExec = readings.I64("preExec");
		const int64_t preCapture = readings.I64("preCapture");
		const int64_t preStruct = readings.I64("preStruct");
		const int64_t preAddBuffer = readings.I64("preAddBuffer");
		const int64_t preCreateTexture = readings.I64("preCreateTexture");
		const int64_t preUpload = readings.I64("preUpload");
		const int64_t preImage = readings.I64("preImage");
		const int64_t preSampler = readings.I64("preSampler");
		CA_LOG("非探针阶段读数（TestScriptHost / TestCSharpWindow 之后）：captureTarget={} "
		       "createShaderStruct={} addBuffer={} executeGraph={} createTexture={} 上传执行={} "
		       "setImage={} setSampler={}",
		       preCapture, preStruct, preAddBuffer, preExec, preCreateTexture, preUpload, preImage,
		       preSampler);
		if (preExec != 0 || preCapture != 0 || preStruct != 0 || preAddBuffer != 0 ||
			preCreateTexture != 0 || preUpload != 0 || preImage != 0 || preSampler != 0)
		{
			char detail[384] = {};
			std::snprintf(detail, sizeof(detail),
			              "非探针测试创建了 GPU 工作：captureTarget=%lld createShaderStruct=%lld "
			              "addBuffer=%lld executeGraph=%lld createTexture=%lld 上传执行=%lld "
			              "setImage=%lld setSampler=%lld",
			              static_cast<long long>(preCapture), static_cast<long long>(preStruct),
			              static_cast<long long>(preAddBuffer), static_cast<long long>(preExec),
			              static_cast<long long>(preCreateTexture), static_cast<long long>(preUpload),
			              static_cast<long long>(preImage), static_cast<long long>(preSampler));
			fail("E_RENDER_NONPROBE_WORK", detail);
		}
	}

	ProbeNativeObjects objects = ResolveProbeObjects(readings);
	if (objects.graph == nullptr)
	{
		fail("E_TRIANGLE_GRAPH", "读数行里的 graphSelf 解析不出一张原生 GPUGraph（图没有保留或被提前释放）");
	}
	const uint32_t passCount = static_cast<uint32_t>(objects.graph->GetRenderPasses().size());
	const auto& presents = objects.graph->GetFinalizePass().m_PresentBackBuffers;
	if (skipDraw)
	{
		// `skip-draw` 在调用层省略了两次 `AddTrianglePass`：图 pass 数必须为 0（不是零面积三角形），
		// 托管前置校验拒绝空图提交、原生执行计数 0。
		if (passCount != 0u || readings.I64("exec") != 0)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail),
			              "skip-draw 没有省略 AddTrianglePass：图 pass 数 %u、原生执行 %lld（期望 0 / 0）",
			              passCount, static_cast<long long>(readings.I64("exec")));
			fail("E_TRIANGLE_DRAW", detail);
		}
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "skip-draw：图 pass 数 0、原生执行 0（正常模式 2），按预期失败");
		fail("E_TRIANGLE_DRAW", detail);
	}
	// 图里有 pass 才能从附件里拿到离屏纹理与窗口后台缓冲（skip-draw 的 0 pass 在上面的分支已经判红）。
	if (!objects.captureImage.IsValid() || !objects.windowImage.IsValid())
	{
		fail("E_TRIANGLE_TARGET", "图附件的资源引用里解析不出离屏纹理 / 窗口后台缓冲");
	}

	// 目标快照：离屏目标与窗口同尺寸、RGBA8；离屏引用是外部纹理、窗口引用是后台缓冲。
	const auto& captureDesc = objects.captureImage.GetExternalManagedTexture()->GetDescriptor();
	const auto& windowDesc = objects.windowImage.GetWindowHandle()->GetBackbufferDescriptor();
	const bool captureExternal =
		objects.captureImage.GetType() == ImageHandle::ImageType::External;
	const bool windowBackbuffer =
		objects.windowImage.GetType() == ImageHandle::ImageType::Backbuffer;
	if (windowDesc.width != 320u || windowDesc.height != 240u || captureDesc.width != 320u ||
		captureDesc.height != 240u || captureDesc.format != ETextureFormat::E_R8G8B8A8_UNORM ||
		!captureExternal || !windowBackbuffer)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "目标快照不符：窗口 %ux%u / 离屏 %ux%u（格式 %d）",
		              windowDesc.width, windowDesc.height, captureDesc.width, captureDesc.height,
		              static_cast<int>(captureDesc.format));
		fail("E_TRIANGLE_TARGET", detail);
	}

	constexpr uint32_t kExpectedPassCount = 2u;
	if (passCount != kExpectedPassCount)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "图 pass 数 %u，期望 %u（窗口 + 离屏两次同逻辑绘制）",
		              passCount, kExpectedPassCount);
		fail("E_TRIANGLE_DRAW", detail);
	}
	if (readings.I64("exec") != 1)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "原生执行入口调用增量 %lld，期望 1",
		              static_cast<long long>(readings.I64("exec")));
		fail("E_TRIANGLE_EXEC", detail);
	}

	// skip-wait：负向模式必须让等待计数不涨。
	if (skipWait)
	{
		ctx.pGPUBackend->WaitIdle(); // 清理仍在执行的 GPU 工作，再报负向失败
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "skip-wait：由本次提交引起的 WaitIdle 增量 %lld（期望 0）",
		              static_cast<long long>(readings.I64("wait")));
		fail("E_TRIANGLE_WAIT", detail);
	}
	if (readings.I64("wait") != 1)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "等待判据不符：由本次提交引起的 WaitIdle 增量 %lld（期望 1）",
		              static_cast<long long>(readings.I64("wait")));
		fail("E_TRIANGLE_WAIT", detail);
	}

	const bool presentMatches = presents.size() == 1u &&
		presents[0] == objects.windowImage &&
		presents[0].GetType() == ImageHandle::ImageType::Backbuffer;
	if (skipPresent)
	{
		ctx.pGPUBackend->WaitIdle();
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "skip-present：真实呈现清单 %zu 项（负向模式期望 0；%s）", presents.size(),
		              presents.empty() ? "呈现确实被省略" : "呈现没有被省略");
		fail("E_TRIANGLE_PRESENT", detail);
	}
	if (!presentMatches)
	{
		fail("E_TRIANGLE_PRESENT", "真实呈现清单不是唯一的窗口后台缓冲");
	}

	// 像素：既有 Readback 读取独立离屏目标；背景 (0,255,0,255)、中心 (255,0,0,255)。
	ctx.pGPUBackend->WaitIdle();
	const uint32_t width = captureDesc.width;
	const uint32_t height = captureDesc.height;
	std::vector<uint8_t> pixels(static_cast<size_t>(
		GetImageByteSize(width, height, ETextureFormat::E_R8G8B8A8_UNORM)));
	auto token = ctx.pGPUBackend->Readback(objects.captureImage, pixels);
	if (!token)
	{
		fail("E_TRIANGLE_READBACK", "离屏目标的 Readback 返回空 token");
	}
	token->Wait();
	auto pixelAt = [&pixels, width](uint32_t x, uint32_t y) {
		const size_t index = (static_cast<size_t>(y) * width + x) * 4u;
		return std::array<uint8_t, 4>{ pixels[index], pixels[index + 1], pixels[index + 2],
			                          pixels[index + 3] };
	};
	const std::array<uint8_t, 4> background = pixelAt(1, 1);
	const std::array<uint8_t, 4> center = pixelAt(width / 2, height / 2);
	const castl::string pngPath = castl::string("test_output/TestCSharpTriangle_") + ctx.backendName + "_" +
		(mode.empty() ? "normal" : mode.c_str()) + ".png";
	stbi_write_png(pngPath.c_str(), static_cast<int>(width), static_cast<int>(height), 4, pixels.data(),
	               static_cast<int>(width * 4));
	CA_LOG("TestCSharpTriangle：backend={} mode={} size={}x{} wait={} exec={} presents={} "
	       "bg=({},{},{},{}) center=({},{},{},{}) png={}",
	       ctx.backendName, mode.empty() ? "normal" : mode.c_str(), width, height,
	       static_cast<long long>(readings.I64("wait")),
	       static_cast<long long>(readings.I64("exec")), presents.size(), background[0], background[1],
	       background[2], background[3], center[0], center[1], center[2], center[3], pngPath.c_str());

	auto differs = [](std::array<uint8_t, 4> const& left, std::array<uint8_t, 4> const& right) {
		return left[0] != right[0] || left[1] != right[1] || left[2] != right[2] || left[3] != right[3];
	};
	if (badVertex)
	{
		const std::array<uint8_t, 4> pureRed{ 255, 0, 0, 255 };
		if (!differs(center, pureRed))
		{
			fail("E_TRIANGLE_PIXEL", "bad-vertex：中心仍是纯红（负向模式没有生效）");
		}
		fail("E_TRIANGLE_PIXEL", "bad-vertex：中心按预期不再是纯红");
	}
	const std::array<uint8_t, 4> expectedBackground{ 0, 255, 0, 255 };
	const std::array<uint8_t, 4> expectedCenter{ 255, 0, 0, 255 };
	if (differs(background, expectedBackground) || differs(center, expectedCenter))
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "像素不符：背景 (%u,%u,%u,%u)、中心 (%u,%u,%u,%u)", background[0], background[1],
		              background[2], background[3], center[0], center[1], center[2], center[3]);
		fail("E_TRIANGLE_PIXEL", detail);
	}
	CA_LOG("TestCSharpTriangle 通过：{} 后端背景与中心像素精确匹配", ctx.backendName);
}

// ---- TestCSharpConstantColor（csharp-native-direct-binding 4.1）----
// C# 用单 `POSITION` 顶点流 + `ConstantColor` 参数结构（3 个 `ColorSubStruct`）建图，把参数结构绑定到
// `constantColorBlock`，窗口与离屏各一个同逻辑 pass，提交并等待；原生侧按句柄解析同一份图，核对
// pass 数、每个 pass 的参数表、顶点流描述、呈现清单与像素（背景 (0,0,255,255)、中心 (255,0,0,255)）。
//
// Debug 负向（进程环境变量 `CASCADED_CSHARP_CONSTCOLOR_SELFTEST`，C# 侧读同一份值）：
//   `bad-struct-colors` 三个数组槽改成红/绿/蓝 → 中心不再是纯红，以 `E_CONSTCOLOR_PIXEL` 判红；
//   `skip-param` 完全不调 `SetPassParam` → 托管前置校验在进入后端执行前拒绝并点名 `constantColorBlock`，
//                原生以 `E_CONSTCOLOR_PARAM` 判红，**不读像素**（不对未定义内容编造期望）。
void TestCSharpConstantColor(TestContext& ctx)
{
	auto fail = [](char const* code, castl::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};

	// C++ 侧的独立夹具值：尺寸、pass 数、两个像素与块名都另写一份，不与 C# 的
	// `CSharpConstantColorProbe` 共享常量表 —— 一边改错不会两边一起绿。
	constexpr uint32_t kWindowWidth = 320u;
	constexpr uint32_t kWindowHeight = 240u;
	constexpr uint32_t kExpectedPassCount = 2u;
	const std::array<uint8_t, 4> expectedBackground{ 0u, 0u, 255u, 255u };
	const std::array<uint8_t, 4> expectedCenter{ 255u, 0u, 0u, 255u };
	char const* const kBlockName = "constantColorBlock";

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_CONSTCOLOR_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_CONSTCOLOR_HOST", castl::string("托管侧不可用：") + pScriptHost->LastError());
	}

	char modeBuffer[64] = {};
	::GetEnvironmentVariableA("CASCADED_CSHARP_CONSTCOLOR_SELFTEST", modeBuffer, sizeof(modeBuffer));
	const std::string mode = modeBuffer;
	const bool badStructColors = mode == "bad-struct-colors";
	const bool skipParam = mode == "skip-param";
	if (!(mode.empty() || badStructColors || skipParam))
	{
		fail("E_CONSTCOLOR_MODE", castl::string("未知的自检模式：") + mode.c_str());
	}

	struct ConstantColorEnvGuard
	{
		~ConstantColorEnvGuard() { ::SetEnvironmentVariableA("CASCADED_CSHARP_CONSTCOLOR_PROBE", nullptr); }
	} envGuard;
	::SetEnvironmentVariableA("CASCADED_CSHARP_CONSTCOLOR_PROBE", "1");

	// 托管探针用 `IWindowSystem.NewWindow` 建自己的窗口，并从它取窗口目标。
	auto newWindow = ctx.pWindowSystem->NewWindow(kWindowWidth, kWindowHeight, "C# ConstantColor");
	auto windowKeepAlive = newWindow.lock();
	if (windowKeepAlive == nullptr)
	{
		fail("E_CONSTCOLOR_HOST", "IWindowSystem::NewWindow 返回了空弱引用");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowKeepAlive.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);

	const std::string baselineError = pScriptHost->LastError();
	const int32_t tickValue = pScriptHost->Tick(0.016);
	::SetEnvironmentVariableA("CASCADED_CSHARP_CONSTCOLOR_PROBE", nullptr);
	const std::string hostError = pScriptHost->LastError();
	if (hostError != baselineError)
	{
		char detail[512] = {};
		std::snprintf(detail, sizeof(detail), "Tick(回值 %d) 之后 LastError 非空：%s", tickValue,
		              hostError.c_str());
		fail("E_CONSTCOLOR_HOST_ERROR", detail);
	}
	if (tickValue <= 0)
	{
		fail("E_CONSTCOLOR_TICK", "Tick 回值不是正数（探针没有执行）");
	}

	HostProbeReadings readings;
	if (!ReadHostProbeReadings("test_output/TestCSharpConstantColor.log", "constantcolor", &readings))
	{
		fail("E_CONSTCOLOR_READINGS", "托管读数行 `[托管 读数] probe=constantcolor` 没有出现在日志里");
	}

	ProbeNativeObjects objects = ResolveProbeObjects(readings);
	if (objects.graph == nullptr)
	{
		fail("E_CONSTCOLOR_GRAPH", "读数行里的 graph 句柄解析不出一张原生 GPUGraph");
	}
	if (!objects.captureImage.IsValid() || !objects.windowImage.IsValid())
	{
		fail("E_CONSTCOLOR_PROBE_MISSING", "读数行里的离屏纹理 / 窗口句柄解析不出原生对象");
	}

	// 窗口描述快照：离屏目标与窗口同尺寸、RGBA8；窗口目标是后台缓冲、离屏不是。
	const auto& windowDesc = objects.windowImage.GetWindowHandle()->GetBackbufferDescriptor();
	const auto& captureDesc = objects.captureImage.GetExternalManagedTexture()->GetDescriptor();
	if (windowDesc.width != kWindowWidth || windowDesc.height != kWindowHeight ||
		captureDesc.width != kWindowWidth || captureDesc.height != kWindowHeight ||
		captureDesc.format != ETextureFormat::E_R8G8B8A8_UNORM ||
		objects.captureImage.GetType() != ImageHandle::ImageType::External ||
		objects.windowImage.GetType() != ImageHandle::ImageType::Backbuffer)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "目标快照不符：窗口 %ux%u / 离屏 %ux%u（格式 %d）",
		              windowDesc.width, windowDesc.height, captureDesc.width, captureDesc.height,
		              static_cast<int>(captureDesc.format));
		fail("E_CONSTCOLOR_TARGET", detail);
	}

	const auto& passes = objects.graph->GetRenderPasses();
	const uint32_t passCount = static_cast<uint32_t>(passes.size());
	if (passCount != kExpectedPassCount)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "图 pass 数 %u，期望 %u（窗口 + 离屏两次同逻辑绘制）",
		              passCount, kExpectedPassCount);
		fail("E_CONSTCOLOR_GRAPH", detail);
	}
	size_t totalBoundParams = 0;
	uint32_t passesWithBlock = 0;
	for (auto const& pass : passes)
	{
		auto const& bound = pass.GetShaderStructs();
		totalBoundParams += bound.size();
		auto entry = bound.find(CANAME(kBlockName));
		if (entry != bound.end() && entry->second != nullptr)
		{
			++passesWithBlock;
		}
	}

	// 探针调用计数必须与 C# 的实际调用逐项对上（读数来自托管侧的进入原生实现之前的计数）。
	// 正常模式在像素判据之后还要跑两个**托管前置校验负例**（未知类型名 / 未登记着色器路径），
	// 其中"未登记路径"的负例要建一个真实参数结构 —— 所以正常模式比 skip-param 多 1 次创建。
	{
		const int64_t createStructDelta = readings.I64("createStruct");
		const int64_t setFloat3Delta = readings.I64("setFloat3");
		const int64_t setStructDelta = readings.I64("setStruct");
		const int64_t setPassParamDelta = readings.I64("setPassParam");
		const int64_t captureDelta = readings.I64("captureCount");
		const int64_t executeDelta = readings.I64("exec");
		const int64_t expectedCreateStruct = mode.empty() ? 5 : 4;
		const int64_t expectedPassParam = skipParam ? 0 : 2;
		const int64_t expectedExecute = skipParam ? 0 : 1;
		CA_LOG("TestCSharpConstantColor 调用计数：createStruct={} setFloat3={} setStruct={} "
		       "setPassParam={} captureTarget={} executeGraph={}",
		       static_cast<long long>(createStructDelta), static_cast<long long>(setFloat3Delta),
		       static_cast<long long>(setStructDelta), static_cast<long long>(setPassParamDelta),
		       static_cast<long long>(captureDelta), static_cast<long long>(executeDelta));
		if (createStructDelta != expectedCreateStruct || setFloat3Delta != 3 || setStructDelta != 3 ||
			setPassParamDelta != expectedPassParam || captureDelta != 1 ||
			executeDelta != expectedExecute)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail),
			              "调用计数不符：createStruct=%lld/%lld setFloat3=%lld/3 setStruct=%lld/3 "
			              "setPassParam=%lld/%lld captureTarget=%lld/1 executeGraph=%lld/%lld",
			              static_cast<long long>(createStructDelta),
			              static_cast<long long>(expectedCreateStruct),
			              static_cast<long long>(setFloat3Delta),
			              static_cast<long long>(setStructDelta),
			              static_cast<long long>(setPassParamDelta),
			              static_cast<long long>(expectedPassParam),
			              static_cast<long long>(captureDelta),
			              static_cast<long long>(executeDelta),
			              static_cast<long long>(expectedExecute));
			fail("E_CONSTCOLOR_COUNTS", detail);
		}
	}

	if (skipParam)
	{
		// 提交前拒绝：参数表为空、托管错误文本点名块名、本次提交的原生执行增量为 0。
		const bool namedBlock = readings.reject.find(kBlockName) != std::string::npos;
		if (totalBoundParams != 0)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "skip-param：参数表仍有 %zu 条绑定", totalBoundParams);
			fail("E_CONSTCOLOR_PARAM", detail);
		}
		if (!namedBlock)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail), "skip-param：拒绝文本没有点名 %s，实际 = \"%s\"",
			              kBlockName, readings.reject.c_str());
			fail("E_CONSTCOLOR_PARAM", detail);
		}
		if (readings.I64("exec") != 0)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "skip-param：原生执行增量 %lld（期望 0）",
			              static_cast<long long>(readings.I64("exec")));
			fail("E_CONSTCOLOR_PARAM", detail);
		}
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "skip-param：参数表 0 条、拒绝文本点名 %s、后端执行次数 0，按预期失败", kBlockName);
		fail("E_CONSTCOLOR_PARAM", detail);
	}

	if (totalBoundParams != kExpectedPassCount || passesWithBlock != kExpectedPassCount)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "参数表不符：%zu 条绑定、%u 个 pass 有 %s（期望 %u 个 pass 各 1 条）", totalBoundParams,
		              passesWithBlock, kBlockName, kExpectedPassCount);
		fail("E_CONSTCOLOR_PARAM", detail);
	}
	if (readings.I64("wait") != 1)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "等待判据不符：WaitIdle 增量 %lld（期望 1）",
		              static_cast<long long>(readings.I64("wait")));
		fail("E_CONSTCOLOR_WAIT", detail);
	}
	// 顶点流：单 `POSITION` 布局。两个 pass 的顶点流描述都必须只有一条 POSITION 属性、偏移 0、步长 12。
	{
		uint32_t checkedBatches = 0;
		for (auto const& pass : passes)
		{
			for (auto const& batch : pass.GetDrawCallBatches())
			{
				++checkedBatches;
				if (batch.m_VertexInputDescs.size() != 1u)
				{
					fail("E_CONSTCOLOR_STREAM", "绘制批次里的顶点流不止一个");
				}
				auto const& streamDescriptor = batch.m_VertexInputDescs.begin()->second.Get();
				auto const& attributes = streamDescriptor.attributes;
				if (attributes.size() != 1u || attributes[0].semanticName != CANAME("POSITION") ||
					attributes[0].offset != 0u || streamDescriptor.stride != 12u)
				{
					char detail[256] = {};
					std::snprintf(detail, sizeof(detail),
					              "顶点流不是单 POSITION：属性 %zu、首个语义 %s、偏移 %u、步长 %u",
					              attributes.size(),
					              attributes.empty() ? "?" : attributes[0].semanticName.c_str(),
					              attributes.empty() ? 0u : attributes[0].offset, streamDescriptor.stride);
					fail("E_CONSTCOLOR_STREAM", detail);
				}
			}
		}
		if (checkedBatches != kExpectedPassCount)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "检查到 %u 个绘制批次，期望 %u", checkedBatches,
			              kExpectedPassCount);
			fail("E_CONSTCOLOR_STREAM", detail);
		}
	}
	const auto& presents = objects.graph->GetFinalizePass().m_PresentBackBuffers;
	if (presents.size() != 1u || presents[0] != objects.windowImage)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "真实呈现清单 %zu 项，期望唯一的窗口后台缓冲",
		              presents.size());
		fail("E_CONSTCOLOR_PRESENT", detail);
	}

	// 像素：既有 `Readback` 读取独立离屏目标。背景来自清除色 (0,0,1,1)、中心来自三槽同红。
	ctx.pGPUBackend->WaitIdle();
	const uint32_t width = captureDesc.width;
	const uint32_t height = captureDesc.height;
	std::vector<uint8_t> pixels(static_cast<size_t>(
		GetImageByteSize(width, height, ETextureFormat::E_R8G8B8A8_UNORM)));
	auto token = ctx.pGPUBackend->Readback(objects.captureImage, pixels);
	if (!token)
	{
		fail("E_CONSTCOLOR_READBACK", "离屏目标的 Readback 返回空 token");
	}
	token->Wait();
	auto pixelAt = [&pixels, width](uint32_t x, uint32_t y) {
		const size_t index = (static_cast<size_t>(y) * width + x) * 4u;
		return std::array<uint8_t, 4>{ pixels[index], pixels[index + 1], pixels[index + 2],
			                          pixels[index + 3] };
	};
	const std::array<uint8_t, 4> background = pixelAt(1, 1);
	const std::array<uint8_t, 4> center = pixelAt(width / 2, height / 2);
	const castl::string pngPath = castl::string("test_output/TestCSharpConstantColor_") +
		ctx.backendName + "_" + (mode.empty() ? "normal" : mode.c_str()) + ".png";
	stbi_write_png(pngPath.c_str(), static_cast<int>(width), static_cast<int>(height), 4, pixels.data(),
	               static_cast<int>(width * 4));
	CA_LOG("TestCSharpConstantColor：backend={} mode={} size={}x{} wait={} presents={} passes={} "
	       "boundParams={} bg=({},{},{},{}) center=({},{},{},{}) png={}",
	       ctx.backendName, mode.empty() ? "normal" : mode.c_str(), width, height,
	       static_cast<long long>(readings.I64("wait")), presents.size(), passCount, totalBoundParams,
	       background[0], background[1], background[2], background[3], center[0], center[1], center[2],
	       center[3], pngPath.c_str());

	auto differs = [](std::array<uint8_t, 4> const& left, std::array<uint8_t, 4> const& right) {
		return left[0] != right[0] || left[1] != right[1] || left[2] != right[2] || left[3] != right[3];
	};
	if (badStructColors)
	{
		// 三槽改成红/绿/蓝：中心不再是纯红，证明颜色确实来自 C# 写入的参数值。
		if (!differs(center, expectedCenter))
		{
			fail("E_CONSTCOLOR_PIXEL", "bad-struct-colors：中心仍是纯红（负向模式没有生效）");
		}
		fail("E_CONSTCOLOR_PIXEL", "bad-struct-colors：中心按预期不再是纯红");
	}
	if (differs(background, expectedBackground) || differs(center, expectedCenter))
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "像素不符：背景 (%u,%u,%u,%u)、中心 (%u,%u,%u,%u)", background[0], background[1],
		              background[2], background[3], center[0], center[1], center[2], center[3]);
		fail("E_CONSTCOLOR_PIXEL", detail);
	}
	CA_LOG("TestCSharpConstantColor 通过：{} 后端背景与中心像素精确匹配、两个 pass 各 1 条 {}", 
	       ctx.backendName, kBlockName);

	// 托管前置校验负例（design D6）：未知类型名与未登记着色器路径都必须在进入原生实现之前被拒绝。
	{
		const bool unknownOk = readings.Get("negUnknown") == "1";
		const bool pathOk = readings.Get("negPath") == "1";
		if (!unknownOk || !pathOk)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail),
			              "负例没有被挡下：negUnknown=%s negPath=%s unknownText=\"%s\" pathText=\"%s\"",
			              readings.Get("negUnknown").c_str(), readings.Get("negPath").c_str(),
			              readings.Get("negUnknownText").c_str(), readings.Get("negPathText").c_str());
			fail("E_CONSTCOLOR_NEGATIVE_PATH", detail);
		}
		CA_LOG("托管前置校验负例：未知类型名 / 未登记着色器路径都被拒绝（原生创建计数 0）");
	}
}

// ---- TestCSharpStructuredBuffer（csharp-native-direct-binding 4.1）----
// C# 用单 `POSITION` 顶点流 + `StructuredColor` 参数结构（一个 `StructuredBuffer<float3>` 字段，经
// `SetBuffer` 按名绑定图内登记的缓冲）建图：窗口与离屏各一个同逻辑 pass、两次
// `SetPassParam("structuredColorBlock", …)`，提交并等待。原生侧按句柄解析同一份图，核对 pass 数、
// 每个 pass 的参数表、缓冲字段解析名、呈现清单与像素（背景 (0,255,0,255)、中心 (255,0,255,255)）。
//
// Debug 负向（进程环境变量 `CASCADED_CSHARP_SB_SELFTEST`，C# 侧读同一份值）：
//   `bad-buffer-color` 缓冲元素写成 (0,0,1) → 中心 MUST 精确等于 (0,0,255,255)，以 `E_SB_PIXEL` 判红；
//   `unbound-field`    完全不调 `SetBuffer` → 托管前置校验拒绝并点名 `colorStructuredBuffer`；
//   `bad-buffer-name`  绑未登记的 `sbColorsMissing` → 同样在提交前拒绝并点名缓冲名。
void TestCSharpStructuredBuffer(TestContext& ctx)
{
	auto fail = [](char const* code, castl::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};

	// C++ 侧的独立夹具值：尺寸、pass 数、两个像素、缓冲颜色与清除色都另写一份，不与 C# 的
	// `CSharpStructuredBufferProbe` 共享常量表 —— 一边改错不会两边一起绿。
	constexpr uint32_t kWindowWidth = 320u;
	constexpr uint32_t kWindowHeight = 240u;
	constexpr uint32_t kExpectedPassCount = 2u;
	const std::array<uint8_t, 4> expectedBackground{ 0u, 255u, 0u, 255u };
	const std::array<uint8_t, 4> expectedCenter{ 255u, 0u, 255u, 255u };
	const std::array<uint8_t, 4> expectedBadBufferCenter{ 0u, 0u, 255u, 255u };
	const std::array<float, 3> expectedBufferColor{ 1.0f, 0.0f, 1.0f };
	const std::array<float, 4> expectedClearColor{ 0.0f, 1.0f, 0.0f, 1.0f };
	char const* const kBlockName = "structuredColorBlock";
	char const* const kFieldName = "colorStructuredBuffer";
	char const* const kBufferName = "sbColors";
	char const* const kMissingBufferName = "sbColorsMissing";

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_SB_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_SB_HOST", castl::string("托管侧不可用：") + pScriptHost->LastError());
	}

	char modeBuffer[64] = {};
	::GetEnvironmentVariableA("CASCADED_CSHARP_SB_SELFTEST", modeBuffer, sizeof(modeBuffer));
	const std::string mode = modeBuffer;
	const bool badBufferColor = mode == "bad-buffer-color";
	const bool unboundField = mode == "unbound-field";
	const bool badBufferName = mode == "bad-buffer-name";
	if (!(mode.empty() || badBufferColor || unboundField || badBufferName))
	{
		fail("E_SB_MODE", castl::string("未知的自检模式：") + mode.c_str());
	}

	struct StructuredBufferEnvGuard
	{
		~StructuredBufferEnvGuard() { ::SetEnvironmentVariableA("CASCADED_CSHARP_SB_PROBE", nullptr); }
	} envGuard;
	::SetEnvironmentVariableA("CASCADED_CSHARP_SB_PROBE", "1");

	CA_LOG("TestCSharpStructuredBuffer 夹具期望：缓冲颜色=({},{},{}) 清除色=({},{},{},{}) "
	       "block={} field={} buffer={}",
	       expectedBufferColor[0], expectedBufferColor[1], expectedBufferColor[2], expectedClearColor[0],
	       expectedClearColor[1], expectedClearColor[2], expectedClearColor[3], kBlockName, kFieldName,
	       kBufferName);

	// 托管探针用 `IWindowSystem.NewWindow` 建自己的窗口，并从它取窗口目标。
	auto newWindow = ctx.pWindowSystem->NewWindow(kWindowWidth, kWindowHeight, "C# StructuredBuffer");
	auto windowKeepAlive = newWindow.lock();
	if (windowKeepAlive == nullptr)
	{
		fail("E_SB_HOST", "IWindowSystem::NewWindow 返回了空弱引用");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowKeepAlive.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);

	const std::string baselineError = pScriptHost->LastError();
	const int32_t tickValue = pScriptHost->Tick(0.016);
	::SetEnvironmentVariableA("CASCADED_CSHARP_SB_PROBE", nullptr);
	const std::string hostError = pScriptHost->LastError();
	if (hostError != baselineError)
	{
		char detail[512] = {};
		std::snprintf(detail, sizeof(detail), "Tick(回值 %d) 之后 LastError 非空：%s", tickValue,
		              hostError.c_str());
		fail("E_SB_HOST_ERROR", detail);
	}
	if (tickValue <= 0)
	{
		fail("E_SB_TICK", "Tick 回值不是正数（探针没有执行）");
	}

	HostProbeReadings readings;
	if (!ReadHostProbeReadings("test_output/TestCSharpStructuredBuffer.log", "structuredbuffer",
			&readings))
	{
		fail("E_SB_READINGS", "托管读数行 `[托管 读数] probe=structuredbuffer` 没有出现在日志里");
	}

	// 7.1 验收：后端直建缓冲（`CreateBuffer`）跨两张图复用 —— 第一张图上传、图 Dispose 后第二张图
	// 仍绑定**同一个**后端对象并提交成功。回退到图内 `AllocBuffer` 时第二次绑定的是另一个对象
	// （且第一张图销毁后不可达），这三条读数做不出来。
	if (mode.empty())
	{
		if (!readings.Has("bufferReuse") || readings.U64("bufferReuse") != 1 ||
			readings.U64("bufferSubmits") != 2 || readings.U64("bufferAfterDispose") != 1)
		{
			fail("E_SB_CREATEBUFFER",
			     castl::string("后端直建缓冲跨图复用读数不符：reuse=") + readings.Get("bufferReuse") +
			         " submits=" + readings.Get("bufferSubmits") +
			         " afterDispose=" + readings.Get("bufferAfterDispose") +
			         " createCount=" + readings.Get("bufferCreateCount") +
			         " err=" + readings.Get("bufferError"));
		}
	}

	ProbeNativeObjects objects = ResolveProbeObjects(readings);
	if (objects.graph == nullptr)
	{
		fail("E_SB_GRAPH", "读数行里的 graph 句柄解析不出一张原生 GPUGraph");
	}
	if (!objects.captureImage.IsValid() || !objects.windowImage.IsValid())
	{
		fail("E_SB_PROBE_MISSING", "读数行里的离屏纹理 / 窗口句柄解析不出原生对象");
	}

	// 窗口描述快照：离屏目标与窗口同尺寸、RGBA8；窗口目标是后台缓冲、离屏不是。
	const auto& windowDesc = objects.windowImage.GetWindowHandle()->GetBackbufferDescriptor();
	const auto& captureDesc = objects.captureImage.GetExternalManagedTexture()->GetDescriptor();
	if (windowDesc.width != kWindowWidth || windowDesc.height != kWindowHeight ||
		captureDesc.width != kWindowWidth || captureDesc.height != kWindowHeight ||
		captureDesc.format != ETextureFormat::E_R8G8B8A8_UNORM ||
		objects.captureImage.GetType() != ImageHandle::ImageType::External ||
		objects.windowImage.GetType() != ImageHandle::ImageType::Backbuffer)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "目标快照不符：窗口 %ux%u / 离屏 %ux%u（格式 %d）",
		              windowDesc.width, windowDesc.height, captureDesc.width, captureDesc.height,
		              static_cast<int>(captureDesc.format));
		fail("E_SB_TARGET", detail);
	}

	// 图结构与参数表：两个 pass（窗口 + 离屏），每个 pass 的参数表正好 1 条 `structuredColorBlock`。
	const auto& passes = objects.graph->GetRenderPasses();
	const uint32_t passCount = static_cast<uint32_t>(passes.size());
	if (passCount != kExpectedPassCount)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "图 pass 数 %u，期望 %u（窗口 + 离屏两次同逻辑绘制）",
		              passCount, kExpectedPassCount);
		fail("E_SB_GRAPH", detail);
	}
	size_t totalBoundParams = 0;
	uint32_t passesWithBlock = 0;
	for (auto const& pass : passes)
	{
		auto const& bound = pass.GetShaderStructs();
		totalBoundParams += bound.size();
		auto entry = bound.find(CANAME(kBlockName));
		if (entry != bound.end() && entry->second != nullptr)
		{
			++passesWithBlock;
		}
	}
	if (totalBoundParams != kExpectedPassCount || passesWithBlock != kExpectedPassCount)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "参数表不符：%zu 条绑定、%u 个 pass 有 %s（期望 %u 个 pass 各 1 条）", totalBoundParams,
		              passesWithBlock, kBlockName, kExpectedPassCount);
		fail("E_SB_PARAM", detail);
	}

	// 缓冲字段解析名读托管计划的登记表：`unbound-field` 必须是空、`bad-buffer-name` 必须是
	// `sbColorsMissing`、正常模式必须是 `sbColors`（两个 pass 各一次）。
	{
		const std::string expectedName = unboundField ? "-" : (badBufferName ? kMissingBufferName : kBufferName);
		for (uint32_t passIndex = 0; passIndex < kExpectedPassCount; ++passIndex)
		{
			const std::string resolved =
				readings.Get(passIndex == 0 ? "boundBuffer0" : "boundBuffer1");
			if (resolved != expectedName)
			{
				char detail[512] = {};
				std::snprintf(detail, sizeof(detail),
				              "pass %u 的缓冲字段解析不是预期名字：期望 %s，实际 %s", passIndex,
				              expectedName.c_str(), resolved.c_str());
				fail("E_SB_BIND", detail);
			}
			CA_LOG("TestCSharpStructuredBuffer pass={} 缓冲字段解析={}", passIndex, resolved.c_str());
		}
	}

	// 两种提交前拒绝：参数表 2 条、拒绝文本点名缺失项、本次提交执行增量 0、不读像素。
	if (unboundField || badBufferName)
	{
		char const* const requiredName = unboundField ? kFieldName : kMissingBufferName;
		const bool named = readings.reject.find(requiredName) != std::string::npos;
		if (!named)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail), "%s：拒绝文本没有点名 %s，实际 = \"%s\"",
			              mode.c_str(), requiredName, readings.reject.c_str());
			fail("E_SB_BIND", detail);
		}
		if (readings.I64("exec") != 0)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "%s：本次提交执行增量 %lld（期望 0）", mode.c_str(),
			              static_cast<long long>(readings.I64("exec")));
			fail("E_SB_BIND", detail);
		}
		const int64_t expectedSetBuffer = unboundField ? 0 : 1;
		CA_LOG("TestCSharpStructuredBuffer 负向计数：setBuffer={}（期望 {}） addBuffer={}（期望 2）",
		       static_cast<long long>(readings.I64("setBuffer")),
		       static_cast<long long>(expectedSetBuffer),
		       static_cast<long long>(readings.I64("addBuffer")));
		if (readings.I64("setBuffer") != expectedSetBuffer || readings.I64("addBuffer") != 2)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "%s：计数不符 setBuffer=%lld/%lld addBuffer=%lld/2",
			              mode.c_str(), static_cast<long long>(readings.I64("setBuffer")),
			              static_cast<long long>(expectedSetBuffer),
			              static_cast<long long>(readings.I64("addBuffer")));
			fail("E_SB_COUNTS", detail);
		}
		char detail[512] = {};
		std::snprintf(detail, sizeof(detail),
		              "%s：参数表 %zu 条、拒绝文本点名 %s、后端执行次数 0，按预期失败", mode.c_str(),
		              totalBoundParams, requiredName);
		fail("E_SB_BIND", detail);
	}

	// 正常 / bad-buffer-color：调用计数逐项对上。
	{
		CA_LOG("TestCSharpStructuredBuffer 调用计数：createStruct={} setBuffer={} setFloat3={} setStruct={} "
		       "setPassParam={} addBuffer={} captureTarget={} executeGraph={}",
		       static_cast<long long>(readings.I64("createStruct")),
		       static_cast<long long>(readings.I64("setBuffer")),
		       static_cast<long long>(readings.I64("setFloat3")),
		       static_cast<long long>(readings.I64("setStruct")),
		       static_cast<long long>(readings.I64("setPassParam")),
		       static_cast<long long>(readings.I64("addBuffer")),
		       static_cast<long long>(readings.I64("captureCount")),
		       static_cast<long long>(readings.I64("exec")));
		if (readings.I64("createStruct") != 1 || readings.I64("setBuffer") != 1 ||
			readings.I64("setFloat3") != 0 || readings.I64("setStruct") != 0 ||
			readings.I64("setPassParam") != 2 || readings.I64("addBuffer") != 2 ||
			readings.I64("captureCount") != 1 || readings.I64("exec") != 1)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail),
			              "调用计数不符：createStruct=%lld/1 setBuffer=%lld/1 setFloat3=%lld/0 "
			              "setStruct=%lld/0 setPassParam=%lld/2 addBuffer=%lld/2 captureTarget=%lld/1 "
			              "executeGraph=%lld/1",
			              static_cast<long long>(readings.I64("createStruct")),
			              static_cast<long long>(readings.I64("setBuffer")),
			              static_cast<long long>(readings.I64("setFloat3")),
			              static_cast<long long>(readings.I64("setStruct")),
			              static_cast<long long>(readings.I64("setPassParam")),
			              static_cast<long long>(readings.I64("addBuffer")),
			              static_cast<long long>(readings.I64("captureCount")),
			              static_cast<long long>(readings.I64("exec")));
			fail("E_SB_COUNTS", detail);
		}
	}

	if (readings.I64("wait") != 1)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "等待判据不符：WaitIdle 增量 %lld（期望 1）",
		              static_cast<long long>(readings.I64("wait")));
		fail("E_SB_WAIT", detail);
	}
	const auto& presents = objects.graph->GetFinalizePass().m_PresentBackBuffers;
	if (presents.size() != 1u || presents[0] != objects.windowImage)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "真实呈现清单 %zu 项，期望唯一的窗口后台缓冲",
		              presents.size());
		fail("E_SB_PRESENT", detail);
	}

	// 像素：既有 `Readback` 读取同一次 C# 提交的独立离屏目标。背景来自清除色 (0,1,0,1)、
	// 中心来自缓冲颜色 (1,0,1)；bad-buffer-color 的缓冲是 (0,0,1)，中心必须精确变成 (0,0,255,255)。
	ctx.pGPUBackend->WaitIdle();
	const uint32_t width = captureDesc.width;
	const uint32_t height = captureDesc.height;
	std::vector<uint8_t> pixels(static_cast<size_t>(
		GetImageByteSize(width, height, ETextureFormat::E_R8G8B8A8_UNORM)));
	auto token = ctx.pGPUBackend->Readback(objects.captureImage, pixels);
	if (!token)
	{
		fail("E_SB_READBACK", "离屏目标的 Readback 返回空 token");
	}
	token->Wait();
	auto pixelAt = [&pixels, width](uint32_t x, uint32_t y) {
		const size_t index = (static_cast<size_t>(y) * width + x) * 4u;
		return std::array<uint8_t, 4>{ pixels[index], pixels[index + 1], pixels[index + 2],
			                          pixels[index + 3] };
	};
	const std::array<uint8_t, 4> background = pixelAt(1, 1);
	const std::array<uint8_t, 4> center = pixelAt(width / 2, height / 2);
	const castl::string pngPath = castl::string("test_output/TestCSharpStructuredBuffer_") +
		ctx.backendName + "_" + (mode.empty() ? "normal" : mode.c_str()) + ".png";
	stbi_write_png(pngPath.c_str(), static_cast<int>(width), static_cast<int>(height), 4, pixels.data(),
	               static_cast<int>(width * 4));
	CA_LOG("TestCSharpStructuredBuffer：backend={} mode={} size={}x{} wait={} presents={} passes={} "
	       "boundParams={} bg=({},{},{},{}) center=({},{},{},{}) png={}",
	       ctx.backendName, mode.empty() ? "normal" : mode.c_str(), width, height,
	       static_cast<long long>(readings.I64("wait")), presents.size(), passCount, totalBoundParams,
	       background[0], background[1], background[2], background[3], center[0], center[1], center[2],
	       center[3], pngPath.c_str());

	auto differs = [](std::array<uint8_t, 4> const& left, std::array<uint8_t, 4> const& right) {
		return left[0] != right[0] || left[1] != right[1] || left[2] != right[2] || left[3] != right[3];
	};
	if (badBufferColor)
	{
		// 缓冲元素 (0,0,1)：中心 MUST 精确等于 (0,0,255,255)。判据不能写成"中心非 magenta"或
		// "中心不等于背景" —— 空帧 / 黑帧都能通过那种弱判据。
		if (differs(center, expectedBadBufferCenter))
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail),
			              "bad-buffer-color：中心 (%u,%u,%u,%u) 不等于 (0,0,255,255)（负向模式没有生效）",
			              center[0], center[1], center[2], center[3]);
			fail("E_SB_PIXEL", detail);
		}
		fail("E_SB_PIXEL", "bad-buffer-color：中心精确等于 (0,0,255,255)，按预期失败");
	}
	if (differs(background, expectedBackground) || differs(center, expectedCenter))
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "像素不符：背景 (%u,%u,%u,%u)、中心 (%u,%u,%u,%u)", background[0], background[1],
		              background[2], background[3], center[0], center[1], center[2], center[3]);
		fail("E_SB_PIXEL", detail);
	}
	CA_LOG("TestCSharpStructuredBuffer 通过：{} 后端背景与中心像素精确匹配、两个 pass 各 1 条 {}",
	       ctx.backendName, kBlockName);

	// 托管前置校验负例（design D6）：缓冲表外字段名 `SetBuffer` 必须在进入原生实现之前被拒绝。
	{
		const bool negativeOk = readings.Get("negField") == "1";
		if (!negativeOk)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail), "负例没有被挡下：negField=%s 文本=\"%s\"",
			              readings.Get("negField").c_str(), readings.Get("negFieldText").c_str());
			fail("E_SB_NEGATIVE", detail);
		}
		CA_LOG("托管前置校验负例：缓冲表外字段名 SetBuffer 被拒绝（原生 SetBuffer 计数 0）");
	}
}

// ---- TestCSharpTextureSampling（csharp-native-direct-binding 4.1）----
// C# 建 2×2 RGBA8 纹理（一次调用完成创建 + 上传 + 转采样态），用位置 + 纹理坐标顶点流与
// `TextureSampleBlock` 参数结构提交窗口 / 离屏两个同逻辑 pass，原生侧按句柄解析同一份图与同一份
// 纹理对象，核对 pass 数、参数表条目、纹理字段对象同一性、调用计数（上传执行与提交执行分开读）
// 与像素（背景 (0,0,255,255)、中心 (255,255,0,255)）。
void TestCSharpTextureSampling(TestContext& ctx)
{
	auto fail = [](char const* code, castl::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};

	// C++ 侧的独立夹具值：尺寸、pass 数、两个像素、纹理字节与清除色都另写一份，不与 C# 的
	// `CSharpTextureProbe` 共享常量表 —— 一边改错不会两边一起绿。
	constexpr uint32_t kWindowWidth = 320u;
	constexpr uint32_t kWindowHeight = 240u;
	constexpr uint32_t kExpectedPassCount = 2u;
	constexpr uint32_t kTextureSize = 2u;
	const std::array<uint8_t, 4> expectedBackground{ 0u, 0u, 255u, 255u };
	const std::array<uint8_t, 4> expectedCenter{ 255u, 255u, 0u, 255u };
	const std::array<uint8_t, 4> expectedBadTextureCenter{ 0u, 255u, 255u, 255u };
	const std::array<uint8_t, 4> expectedTexel{ 255u, 255u, 0u, 255u };
	const std::array<uint8_t, 4> expectedBadTexel{ 0u, 255u, 255u, 255u };
	const std::array<float, 4> expectedClearColor{ 0.0f, 0.0f, 1.0f, 1.0f };
	char const* const kBlockName = "textureBlock";
	char const* const kTextureField = "testTexture";
	char const* const kSamplerField = "testSampler";
	char const* const kStructTypeName = "TextureSampleBlock";
	char const* const kTextureName = "texYellow2x2";
	char const* const kProbeLogPath = "test_output/TestCSharpTextureSampling.log";

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_TEX_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_TEX_HOST", castl::string("托管侧不可用：") + pScriptHost->LastError());
	}

	char modeBuffer[64] = {};
	::GetEnvironmentVariableA("CASCADED_CSHARP_TEX_SELFTEST", modeBuffer, sizeof(modeBuffer));
	const std::string mode = modeBuffer;
	const bool badTextureColor = mode == "bad-texture-color";
	const bool unboundImage = mode == "unbound-image";
	const bool unboundSampler = mode == "unbound-sampler";
	if (!(mode.empty() || badTextureColor || unboundImage || unboundSampler))
	{
		fail("E_TEX_MODE", castl::string("未知的自检模式：") + mode.c_str());
	}

	struct TextureEnvGuard
	{
		~TextureEnvGuard() { ::SetEnvironmentVariableA("CASCADED_CSHARP_TEX_PROBE", nullptr); }
	} envGuard;
	::SetEnvironmentVariableA("CASCADED_CSHARP_TEX_PROBE", "1");

	CA_LOG("TestCSharpTextureSampling 夹具期望：纹理 {}x{} 纹素=({},{},{},{}) 清除色=({},{},{},{}) "
	       "block={} field={} sampler={}",
	       kTextureSize, kTextureSize, expectedTexel[0], expectedTexel[1], expectedTexel[2],
	       expectedTexel[3], expectedClearColor[0], expectedClearColor[1], expectedClearColor[2],
	       expectedClearColor[3], kBlockName, kTextureField, kSamplerField);

	// 托管探针用 `IWindowSystem.NewWindow` 建自己的窗口，并从它取窗口目标。
	auto newWindow = ctx.pWindowSystem->NewWindow(kWindowWidth, kWindowHeight, "C# Texture");
	auto windowKeepAlive = newWindow.lock();
	if (windowKeepAlive == nullptr)
	{
		fail("E_TEX_HOST", "IWindowSystem::NewWindow 返回了空弱引用");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowKeepAlive.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);

	const std::string baselineError = pScriptHost->LastError();
	const int32_t tickValue = pScriptHost->Tick(0.016);
	::SetEnvironmentVariableA("CASCADED_CSHARP_TEX_PROBE", nullptr);
	const std::string hostError = pScriptHost->LastError();
	if (hostError != baselineError)
	{
		char detail[512] = {};
		std::snprintf(detail, sizeof(detail), "Tick(回值 %d) 之后 LastError 非空：%s", tickValue,
		              hostError.c_str());
		fail("E_TEX_HOST_ERROR", detail);
	}
	if (tickValue <= 0)
	{
		fail("E_TEX_TICK", "Tick 回值不是正数（探针没有执行）");
	}

	HostProbeReadings readings;
	if (!ReadHostProbeReadings(kProbeLogPath, "texture", &readings))
	{
		fail("E_TEX_READINGS", "托管读数行 `[托管 读数] probe=texture` 没有出现在日志里");
	}

	ProbeNativeObjects objects = ResolveProbeObjects(readings);
	if (objects.graph == nullptr)
	{
		fail("E_TEX_GRAPH", "读数行里的 graph 句柄解析不出一张原生 GPUGraph");
	}
	if (!objects.captureImage.IsValid() || !objects.windowImage.IsValid())
	{
		fail("E_TEX_PROBE_MISSING", "读数行里的离屏纹理 / 窗口句柄解析不出原生对象");
	}

	// 窗口描述快照：离屏目标与窗口同尺寸、RGBA8；窗口目标是后台缓冲、离屏不是。
	const auto& windowDesc = objects.windowImage.GetWindowHandle()->GetBackbufferDescriptor();
	const auto& captureDesc = objects.captureImage.GetExternalManagedTexture()->GetDescriptor();
	if (windowDesc.width != kWindowWidth || windowDesc.height != kWindowHeight ||
		captureDesc.width != kWindowWidth || captureDesc.height != kWindowHeight ||
		captureDesc.format != ETextureFormat::E_R8G8B8A8_UNORM ||
		objects.captureImage.GetType() != ImageHandle::ImageType::External ||
		objects.windowImage.GetType() != ImageHandle::ImageType::Backbuffer)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "目标快照不符：窗口 %ux%u / 离屏 %ux%u（格式 %d）",
		              windowDesc.width, windowDesc.height, captureDesc.width, captureDesc.height,
		              static_cast<int>(captureDesc.format));
		fail("E_TEX_TARGET", detail);
	}

	// 图结构与参数表：两个 pass（窗口 + 离屏），每个 pass 的参数表正好 1 条 `textureBlock`。
	const auto& passes = objects.graph->GetRenderPasses();
	const uint32_t passCount = static_cast<uint32_t>(passes.size());
	if (passCount != kExpectedPassCount)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "图 pass 数 %u，期望 %u（窗口 + 离屏两次同逻辑绘制）",
		              passCount, kExpectedPassCount);
		fail("E_TEX_GRAPH", detail);
	}
	size_t totalBoundParams = 0;
	uint32_t passesWithBlock = 0;
	for (auto const& pass : passes)
	{
		auto const& bound = pass.GetShaderStructs();
		totalBoundParams += bound.size();
		auto entry = bound.find(CANAME(kBlockName));
		if (entry != bound.end() && entry->second != nullptr)
		{
			++passesWithBlock;
		}
	}
	if (totalBoundParams != kExpectedPassCount || passesWithBlock != kExpectedPassCount)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "参数表不符：%zu 条绑定、%u 个 pass 有 %s（期望 %u 个 pass 各 1 条）", totalBoundParams,
		              passesWithBlock, kBlockName, kExpectedPassCount);
		fail("E_TEX_PARAM", detail);
	}

	// `TextureSampleBlock` 的元数据读数（复核 design 前提，不改规则）：纹理条目是只读 + 描述符数组
	// 长度 1，采样器表里有 `testSampler`。查询方法在 `CRenderBackend` 上，所以经后端对象读。
	{
		ShaderCompilerSlang::ShaderStructData const* structData =
			ctx.pGPUBackend->FindShaderStructData(CANAME(kStructTypeName));
		if (structData == nullptr)
		{
			fail("E_TEX_STRUCT", "后端查不到 TextureSampleBlock 的编译元数据");
		}
		ShaderCompilerSlang::ShaderTextureData const* textureEntry = nullptr;
		for (auto const& candidate : structData->m_Textures)
		{
			if (candidate.m_Name == CANAME(kTextureField))
			{
				textureEntry = &candidate;
				break;
			}
		}
		if (textureEntry == nullptr)
		{
			fail("E_TEX_STRUCT", "TextureSampleBlock 的元数据纹理表里没有 testTexture");
		}
		bool samplerListed = false;
		for (auto const& sampler : structData->m_TextureSamplers)
		{
			if (sampler == CANAME(kSamplerField))
			{
				samplerListed = true;
				break;
			}
		}
		CA_LOG("TestCSharpTextureSampling 元数据读数：type={} textures={} texField={} rw={} elements={} "
		       "samplers={} samplerListed={}",
		       kStructTypeName, structData->m_Textures.size(), textureEntry->m_Name.c_str(),
		       static_cast<int>(textureEntry->m_RWType), textureEntry->m_ElementCount,
		       structData->m_TextureSamplers.size(), samplerListed ? 1 : 0);
		if (textureEntry->m_RWType != ShaderCompilerSlang::EShaderResourceAccess::eReadOnly ||
			textureEntry->m_ElementCount != 1u || !samplerListed)
		{
			fail("E_TEX_STRUCT",
			     "TextureSampleBlock 的 testTexture 不是「只读 + 描述符数组长度 1」，或采样器表里没有 testSampler");
		}
	}

	// 探针那次 `CreateTexture` 返回的纹理对象：按读数行里的原生对象地址取（纹理由图内参数结构
	// 强引用保活，探针末尾的 Dispose 只失效托管表面、不销毁原生对象）。
	GPUTexture* probeTexture = reinterpret_cast<GPUTexture*>(
		static_cast<uintptr_t>(readings.U64("textureSelf")));
	if (probeTexture == nullptr)
	{
		fail("E_TEX_CREATE", "读数行里的 textureSelf 是空（CreateTexture 没建出对象）");
	}
	{
		const auto& textureDesc = probeTexture->GetDescriptor();
		if (textureDesc.width != kTextureSize || textureDesc.height != kTextureSize ||
			textureDesc.format != ETextureFormat::E_R8G8B8A8_UNORM)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "创建的纹理描述不符：%ux%u 格式 %u",
			              textureDesc.width, textureDesc.height, static_cast<unsigned>(textureDesc.format));
			fail("E_TEX_CREATE", detail);
		}
	}

	// 两种提交前拒绝：参数表 2 条、拒绝文本点名缺失项、本次提交执行增量 0（上传执行另计，必须仍是 1）、
	// 不读像素 —— 以 `E_TEX_BIND` 判红。
	if (unboundImage || unboundSampler)
	{
		char const* const requiredName = unboundImage ? kTextureField : kSamplerField;
		const bool named = readings.reject.find(requiredName) != std::string::npos;
		if (!named)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail), "%s：拒绝文本没有点名 %s，实际 = \"%s\"",
			              mode.c_str(), requiredName, readings.reject.c_str());
			fail("E_TEX_BIND", detail);
		}
		if (readings.I64("exec") != 0)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "%s：本次提交执行增量 %lld（期望 0）", mode.c_str(),
			              static_cast<long long>(readings.I64("exec")));
			fail("E_TEX_BIND", detail);
		}
		if (readings.I64("upload") != 1)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "%s：上传执行增量 %lld（期望 1，另计不进提交判据）",
			              mode.c_str(), static_cast<long long>(readings.I64("upload")));
			fail("E_TEX_COUNTS", detail);
		}
		const int64_t expectedSetImage = unboundImage ? 0 : 1;
		const int64_t expectedSetSampler = unboundSampler ? 0 : 1;
		CA_LOG("TestCSharpTextureSampling 负向计数：setImage={}（期望 {}） setSampler={}（期望 {}） "
		       "上传执行={}（期望 1） 本次提交执行增量={}（期望 0）",
		       static_cast<long long>(readings.I64("setImage")),
		       static_cast<long long>(expectedSetImage),
		       static_cast<long long>(readings.I64("setSampler")),
		       static_cast<long long>(expectedSetSampler),
		       static_cast<long long>(readings.I64("upload")),
		       static_cast<long long>(readings.I64("exec")));
		if (readings.I64("setImage") != expectedSetImage ||
			readings.I64("setSampler") != expectedSetSampler)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "%s：计数不符 setImage=%lld/%lld setSampler=%lld/%lld",
			              mode.c_str(), static_cast<long long>(readings.I64("setImage")),
			              static_cast<long long>(expectedSetImage),
			              static_cast<long long>(readings.I64("setSampler")),
			              static_cast<long long>(expectedSetSampler));
			fail("E_TEX_COUNTS", detail);
		}
		char detail[512] = {};
		std::snprintf(detail, sizeof(detail),
		              "%s：参数表 %zu 条、拒绝文本点名 %s、本次提交执行增量 0（上传执行 1 另计），按预期失败",
		              mode.c_str(), totalBoundParams, requiredName);
		fail("E_TEX_BIND", detail);
	}

	// 纹理字段解析读**托管计划的登记表**：两个 pass 都要解析到探针那次 CreateTexture 的同一个对象
	// （读数行里的 `texture` 句柄与 `boundTexture0/1` 必须相等）。这一块排在两种漏绑的拒绝之后：
	// `unbound-image` 里根本没有绑定，先跑同一性核对会把错误文本换成"不是同一对象"。
	{
		const uint64_t createdToken = readings.U64("texture");
		for (uint32_t passIndex = 0; passIndex < kExpectedPassCount; ++passIndex)
		{
			const uint64_t boundToken =
				readings.U64(passIndex == 0 ? "boundTexture0" : "boundTexture1");
			const bool sameObject = createdToken != 0u && boundToken == createdToken;
			CA_LOG("TestCSharpTextureSampling pass={} 纹理字段解析={} 同一对象={}", passIndex,
			       boundToken != 0u ? "非空" : "(空)", sameObject ? 1 : 0);
			if (!sameObject)
			{
				char detail[256] = {};
				std::snprintf(detail, sizeof(detail),
				              "pass %u 的纹理字段解析到的不是探针 CreateTexture 返回的同一对象", passIndex);
				fail("E_TEX_BIND", detail);
			}
		}
	}

	// 正常 / bad-texture-color：调用计数逐项对上（上传执行与提交执行分开读）。
	{
		CA_LOG("TestCSharpTextureSampling 调用计数：createTexture={} setImage={} setSampler={} "
		       "setPassParam={} setFloat3={} setStruct={} setBuffer={} captureTarget={} 上传执行={} "
		       "本次提交执行={}",
		       static_cast<long long>(readings.I64("createTexture")),
		       static_cast<long long>(readings.I64("setImage")),
		       static_cast<long long>(readings.I64("setSampler")),
		       static_cast<long long>(readings.I64("setPassParam")),
		       static_cast<long long>(readings.I64("setFloat3")),
		       static_cast<long long>(readings.I64("setStruct")),
		       static_cast<long long>(readings.I64("setBuffer")),
		       static_cast<long long>(readings.I64("captureCount")),
		       static_cast<long long>(readings.I64("upload")),
		       static_cast<long long>(readings.I64("exec")));
		if (readings.I64("createTexture") != 1 || readings.I64("setImage") != 1 ||
			readings.I64("setSampler") != 1 || readings.I64("setPassParam") != 2 ||
			readings.I64("setFloat3") != 0 || readings.I64("setStruct") != 0 ||
			readings.I64("setBuffer") != 0 || readings.I64("captureCount") != 1 ||
			readings.I64("upload") != 1 || readings.I64("exec") != 1)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail),
			              "调用计数不符：createTexture=%lld/1 setImage=%lld/1 setSampler=%lld/1 "
			              "setPassParam=%lld/2 setFloat3=%lld/0 setStruct=%lld/0 setBuffer=%lld/0 "
			              "captureTarget=%lld/1 上传执行=%lld/1 本次提交执行=%lld/1",
			              static_cast<long long>(readings.I64("createTexture")),
			              static_cast<long long>(readings.I64("setImage")),
			              static_cast<long long>(readings.I64("setSampler")),
			              static_cast<long long>(readings.I64("setPassParam")),
			              static_cast<long long>(readings.I64("setFloat3")),
			              static_cast<long long>(readings.I64("setStruct")),
			              static_cast<long long>(readings.I64("setBuffer")),
			              static_cast<long long>(readings.I64("captureCount")),
			              static_cast<long long>(readings.I64("upload")),
			              static_cast<long long>(readings.I64("exec")));
			fail("E_TEX_COUNTS", detail);
		}
	}

	if (readings.I64("wait") != 1)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "等待判据不符：WaitIdle 增量 %lld（期望 1）",
		              static_cast<long long>(readings.I64("wait")));
		fail("E_TEX_WAIT", detail);
	}
	const auto& presents = objects.graph->GetFinalizePass().m_PresentBackBuffers;
	if (presents.size() != 1u || presents[0] != objects.windowImage)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "真实呈现清单 %zu 项，期望唯一的窗口后台缓冲",
		              presents.size());
		fail("E_TEX_PRESENT", detail);
	}

	// 托管侧的 disposed 摘要行：先 flush 当前 stdout，再从本次运行自己的日志文件里读那一行 ——
	// 日志是这一层唯一能读到托管摘要的通道。
	{
		regression_log::FlushApplication();
		std::ifstream logFile(kProbeLogPath);
		std::string logText;
		bool disposedLine = false;
		std::string line;
		while (std::getline(logFile, line))
		{
			if (line.find("ObjectDisposedException") != std::string::npos &&
				line.find("原生 SetImage 调用 0") != std::string::npos)
			{
				disposedLine = true;
				logText = line;
			}
		}
		CA_LOG("TestCSharpTextureSampling disposed 摘要行={}", disposedLine ? logText.c_str() : "(未命中)");
		if (!disposedLine)
		{
			fail("E_TEX_DISPOSED",
			     "托管日志里没有 disposed 摘要行（ObjectDisposedException + 原生 SetImage 调用 0）");
		}
	}

	// 像素：既有 `Readback` 读取同一次 C# 提交的独立离屏目标。背景来自清除色 (0,0,1,1)，
	// 中心来自纹理采样色；bad-texture-color 的纹素是青色，中心必须精确变成 (0,255,255,255)。
	ctx.pGPUBackend->WaitIdle();
	const uint32_t width = captureDesc.width;
	const uint32_t height = captureDesc.height;
	std::vector<uint8_t> pixels(static_cast<size_t>(
		GetImageByteSize(width, height, ETextureFormat::E_R8G8B8A8_UNORM)));
	auto token = ctx.pGPUBackend->Readback(objects.captureImage, pixels);
	if (!token)
	{
		fail("E_TEX_READBACK", "离屏目标的 Readback 返回空 token");
	}
	token->Wait();
	auto pixelAt = [&pixels, width](uint32_t x, uint32_t y) {
		const size_t index = (static_cast<size_t>(y) * width + x) * 4u;
		return std::array<uint8_t, 4>{ pixels[index], pixels[index + 1], pixels[index + 2],
			                          pixels[index + 3] };
	};
	const std::array<uint8_t, 4> background = pixelAt(1, 1);
	const std::array<uint8_t, 4> center = pixelAt(width / 2, height / 2);
	const castl::string pngPath = castl::string("test_output/TestCSharpTextureSampling_") +
		ctx.backendName + "_" + (mode.empty() ? "normal" : mode.c_str()) + ".png";
	stbi_write_png(pngPath.c_str(), static_cast<int>(width), static_cast<int>(height), 4, pixels.data(),
	               static_cast<int>(width * 4));
	CA_LOG("TestCSharpTextureSampling：backend={} mode={} size={}x{} wait={} presents={} passes={} "
	       "boundParams={} bg=({},{},{},{}) center=({},{},{},{}) png={}",
	       ctx.backendName, mode.empty() ? "normal" : mode.c_str(), width, height,
	       static_cast<long long>(readings.I64("wait")), presents.size(), passCount, totalBoundParams,
	       background[0], background[1], background[2], background[3], center[0], center[1], center[2],
	       center[3], pngPath.c_str());

	auto differs = [](std::array<uint8_t, 4> const& left, std::array<uint8_t, 4> const& right) {
		return left[0] != right[0] || left[1] != right[1] || left[2] != right[2] || left[3] != right[3];
	};
	if (badTextureColor)
	{
		// 纹素 (0,255,255,255)：中心 MUST 精确等于它。判据不能写成"中心非黄"或"中心不等于背景" ——
		// 空帧 / 黑帧都能通过那种弱判据。
		if (differs(center, expectedBadTextureCenter))
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail),
			              "bad-texture-color：中心 (%u,%u,%u,%u) 不等于 (0,255,255,255)（负向模式没有生效）",
			              center[0], center[1], center[2], center[3]);
			fail("E_TEX_PIXEL", detail);
		}
		fail("E_TEX_PIXEL", "bad-texture-color：中心精确等于 (0,255,255,255)，按预期失败");
	}
	if (differs(background, expectedBackground) || differs(center, expectedCenter))
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "像素不符：背景 (%u,%u,%u,%u)、中心 (%u,%u,%u,%u)", background[0], background[1],
		              background[2], background[3], center[0], center[1], center[2], center[3]);
		fail("E_TEX_PIXEL", detail);
	}
	CA_LOG("TestCSharpTextureSampling 通过：{} 后端背景与中心像素精确匹配、两个 pass 各 1 条 {}",
	       ctx.backendName, kBlockName);

	// 托管前置校验负例（design D6）：字节数不符的创建与纹理表外字段 `SetImage` 都必须被拒绝，
	// 且原生计数不涨。
	{
		const bool bytesOk = readings.Get("negBytes") == "1";
		const bool fieldOk = readings.Get("negField") == "1";
		if (!bytesOk || !fieldOk)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail),
			              "负例没有被挡下：negBytes=%s negField=%s bytesText=\"%s\" fieldText=\"%s\"",
			              readings.Get("negBytes").c_str(), readings.Get("negField").c_str(),
			              readings.Get("negBytesText").c_str(), readings.Get("negFieldText").c_str());
			fail("E_TEX_NEGATIVE", detail);
		}
		CA_LOG("托管前置校验负例：字节数不符创建 / 纹理表外字段 SetImage 都被拒绝（原生创建与写入计数 0）");
	}
	CA_LOG("TestCSharpTextureSampling 夹具纹理读数：badTexel=({},{},{},{}) 清除色=({},{},{},{})",
	       expectedBadTexel[0], expectedBadTexel[1], expectedBadTexel[2], expectedBadTexel[3],
	       expectedClearColor[0], expectedClearColor[1], expectedClearColor[2], expectedClearColor[3]);
}

// ---- editor-window-panel 3.1 / 3.2：进程内最小 WebSocket 客户端与像素/屏幕捕获助手 ----
// 全部自带，零新依赖：Winsock 手写 RFC6455（客户端握手 + 掩码文本帧）；像素读回走既有
// `ctx.pGPUBackend->Readback`（只读离屏捕获纹理，不碰已呈现的 swapchain backbuffer —— D12）。
namespace
{
	bool WsEnsureWinsock(std::string& error)
	{
		static bool started = false;
		static std::string startupError;
		if (started)
		{
			return true;
		}
		if (!startupError.empty())
		{
			error = startupError;
			return false;
		}
		WSADATA data{};
		const int code = ::WSAStartup(MAKEWORD(2, 2), &data);
		if (code != 0)
		{
			startupError = "WSAStartup 失败：" + std::to_string(code);
			error = startupError;
			return false;
		}
		started = true;
		return true;
	}

	class WsClient
	{
	public:
		~WsClient() { Close(); }

		bool Connect(int port, std::string& error)
		{
			Close();
			if (!WsEnsureWinsock(error))
			{
				return false;
			}
			m_socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
			if (m_socket == INVALID_SOCKET)
			{
				error = "socket() 失败：" + std::to_string(::WSAGetLastError());
				return false;
			}
			sockaddr_in address{};
			address.sin_family = AF_INET;
			address.sin_port = ::htons(static_cast<u_short>(port));
			::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
			if (::connect(m_socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR)
			{
				error = "connect 127.0.0.1:" + std::to_string(port) + " 失败：" +
					std::to_string(::WSAGetLastError());
				Close();
				return false;
			}
			const char* key = "dGhlIHNhbXBsZSBub25jZQ==";
			char request[512] = {};
			std::snprintf(request, sizeof(request),
				"GET /ws HTTP/1.1\r\nHost: localhost:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
				"Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n", port, key);
			if (!SendAll(request, std::strlen(request), error))
			{
				Close();
				return false;
			}
			std::string response;
			char byte = 0;
			while (response.find("\r\n\r\n") == std::string::npos)
			{
				if (!RecvExact(&byte, 1, 5000, error))
				{
					Close();
					return false;
				}
				response.push_back(byte);
				if (response.size() > 16384)
				{
					error = "WebSocket 握手响应头过长";
					Close();
					return false;
				}
			}
			if (response.find(" 101 ") == std::string::npos)
			{
				error = "WebSocket 握手失败（响应不是 101）：" + response.substr(0, 160);
				Close();
				return false;
			}
			return true;
		}

		bool SendText(std::string const& text, std::string& error)
		{
			std::vector<unsigned char> frame;
			frame.push_back(0x81); // FIN + 文本帧
			const size_t length = text.size();
			if (length < 126)
			{
				frame.push_back(static_cast<unsigned char>(0x80 | length));
			}
			else if (length <= 0xFFFF)
			{
				frame.push_back(static_cast<unsigned char>(0x80 | 126));
				frame.push_back(static_cast<unsigned char>((length >> 8) & 0xFF));
				frame.push_back(static_cast<unsigned char>(length & 0xFF));
			}
			else
			{
				frame.push_back(static_cast<unsigned char>(0x80 | 127));
				for (int shift = 7; shift >= 0; --shift)
				{
					frame.push_back(static_cast<unsigned char>((static_cast<uint64_t>(length) >> (8 * shift)) & 0xFF));
				}
			}
			const unsigned char mask[4] = { 0x37, 0xFA, 0x21, 0x3D };
			frame.insert(frame.end(), mask, mask + 4);
			for (size_t index = 0; index < length; ++index)
			{
				frame.push_back(static_cast<unsigned char>(text[index]) ^ mask[index % 4]);
			}
			return SendAll(reinterpret_cast<const char*>(frame.data()), frame.size(), error);
		}

		// 收一条完整文本消息；超时返回 false 且 error 里含"超时"（调用方据此推进主循环）。
		bool ReceiveText(std::string& out, int timeoutMs, std::string& error)
		{
			out.clear();
			for (;;)
			{
				unsigned char header[2] = {};
				if (!RecvExact(reinterpret_cast<char*>(header), 2, timeoutMs, error))
				{
					return false;
				}
				const bool finalFrame = (header[0] & 0x80) != 0;
				const int opcode = header[0] & 0x0F;
				const bool masked = (header[1] & 0x80) != 0;
				uint64_t length = header[1] & 0x7F;
				if (length == 126)
				{
					unsigned char extended[2] = {};
					if (!RecvExact(reinterpret_cast<char*>(extended), 2, timeoutMs, error))
					{
						return false;
					}
					length = (static_cast<uint64_t>(extended[0]) << 8) | extended[1];
				}
				else if (length == 127)
				{
					unsigned char extended[8] = {};
					if (!RecvExact(reinterpret_cast<char*>(extended), 8, timeoutMs, error))
					{
						return false;
					}
					length = 0;
					for (int index = 0; index < 8; ++index)
					{
						length = (length << 8) | extended[index];
					}
				}
				unsigned char mask[4] = {};
				if (masked && !RecvExact(reinterpret_cast<char*>(mask), 4, timeoutMs, error))
				{
					return false;
				}
				std::vector<unsigned char> payload(static_cast<size_t>(length));
				if (length != 0 && !RecvExact(reinterpret_cast<char*>(payload.data()),
					static_cast<size_t>(length), timeoutMs, error))
				{
					return false;
				}
				if (masked)
				{
					for (size_t index = 0; index < payload.size(); ++index)
					{
						payload[index] ^= mask[index % 4];
					}
				}
				if (opcode == 0x8)
				{
					error = "服务端关闭了连接";
					return false;
				}
				if (opcode == 0x9 || opcode == 0xA)
				{
					continue; // ping/pong：本测试的服务端不发，忽略即可
				}
				out.append(reinterpret_cast<const char*>(payload.data()), payload.size());
				if (finalFrame)
				{
					return true;
				}
			}
		}

		void Close()
		{
			if (m_socket != INVALID_SOCKET)
			{
				::closesocket(m_socket);
				m_socket = INVALID_SOCKET;
			}
		}

	private:
		bool SendAll(const char* data, size_t length, std::string& error)
		{
			size_t sent = 0;
			while (sent < length)
			{
				const int written = ::send(m_socket, data + sent, static_cast<int>(length - sent), 0);
				if (written <= 0)
				{
					error = "send() 失败：" + std::to_string(::WSAGetLastError());
					return false;
				}
				sent += static_cast<size_t>(written);
			}
			return true;
		}

		bool RecvExact(char* data, size_t length, int timeoutMs, std::string& error)
		{
			size_t received = 0;
			while (received < length)
			{
				fd_set readSet;
				FD_ZERO(&readSet);
				FD_SET(m_socket, &readSet);
				timeval timeout{ timeoutMs / 1000, (timeoutMs % 1000) * 1000 };
				const int ready = ::select(0, &readSet, nullptr, nullptr, &timeout);
				if (ready == 0)
				{
					error = "接收超时（" + std::to_string(timeoutMs) + " ms）";
					return false;
				}
				if (ready == SOCKET_ERROR)
				{
					error = "select() 失败：" + std::to_string(::WSAGetLastError());
					return false;
				}
				const int got = ::recv(m_socket, data + received, static_cast<int>(length - received), 0);
				if (got <= 0)
				{
					error = "连接已关闭（recv=" + std::to_string(got) + "）";
					return false;
				}
				received += static_cast<size_t>(got);
			}
			return true;
		}

		SOCKET m_socket = INVALID_SOCKET;
	};

	// 服务端用 System.Text.Json 紧凑序列化，token 形状固定；判据只认这些 token。
	bool JsonHas(std::string const& text, char const* token)
	{
		return text.find(token) != std::string::npos;
	}

	bool JsonIsResult(std::string const& text)
	{
		return text.find("\"type\":\"result\"") != std::string::npos;
	}

	bool JsonIsEvent(std::string const& text, char const* name)
	{
		return text.find("\"type\":\"event\"") != std::string::npos &&
			text.find(std::string("\"event\":\"") + name + "\"") != std::string::npos;
	}

	int JsonRequestId(std::string const& text)
	{
		const std::string key = "\"requestId\":";
		const std::size_t at = text.find(key);
		if (at == std::string::npos)
		{
			return -1;
		}
		return std::atoi(text.c_str() + at + key.size());
	}

	std::string JsonErrorCode(std::string const& text)
	{
		const std::string key = "\"code\":\"";
		const std::size_t at = text.find(key);
		if (at == std::string::npos)
		{
			return std::string();
		}
		const std::size_t begin = at + key.size();
		const std::size_t end = text.find('"', begin);
		return end == std::string::npos ? std::string() : text.substr(begin, end - begin);
	}

	struct Rect4
	{
		int x = 0;
		int y = 0;
		int w = 0;
		int h = 0;
	};

	bool ParseRect(std::string const& text, Rect4& out)
	{
		return std::sscanf(text.c_str(), "%d,%d,%d,%d", &out.x, &out.y, &out.w, &out.h) == 4;
	}

	bool ParseSize(std::string const& text, int& width, int& height)
	{
		return std::sscanf(text.c_str(), "%dx%d", &width, &height) == 2;
	}

	// 等一条指定 requestId 的 result：期间交替"短暂收包 + 推进一帧主循环"；事件收进 events。
	bool PumpUntilResult(cs_script::IScriptHost* host, TestContext& ctx, WsClient& client, int requestId,
		std::string& result, std::vector<std::string>& events, int timeoutMs)
	{
		const auto startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > timeoutMs)
			{
				return false;
			}
			std::string message;
			std::string receiveError;
			if (client.ReceiveText(message, 50, receiveError))
			{
				if (JsonIsResult(message) && JsonRequestId(message) == requestId)
				{
					result = message;
					return true;
				}
				events.push_back(message);
				continue;
			}
			if (receiveError.find("超时") == std::string::npos)
			{
				return false;
			}
			host->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
		}
	}

	// 纯 socket 的 HTTP GET（用于"资源缺失错误页 / 正常页面"读数）。
	bool HttpGet(int port, std::string const& path, int& status, std::string& body, std::string& error)
	{
		if (!WsEnsureWinsock(error))
		{
			return false;
		}
		SOCKET socketHandle = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (socketHandle == INVALID_SOCKET)
		{
			error = "socket() 失败：" + std::to_string(::WSAGetLastError());
			return false;
		}
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = ::htons(static_cast<u_short>(port));
		::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
		if (::connect(socketHandle, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR)
		{
			error = "connect 失败：" + std::to_string(::WSAGetLastError());
			::closesocket(socketHandle);
			return false;
		}
		char request[512] = {};
		std::snprintf(request, sizeof(request),
			"GET %s HTTP/1.1\r\nHost: localhost:%d\r\nConnection: close\r\n\r\n", path.c_str(), port);
		std::string raw;
		if (::send(socketHandle, request, static_cast<int>(std::strlen(request)), 0) <= 0)
		{
			error = "send 失败";
			::closesocket(socketHandle);
			return false;
		}
		char buffer[4096];
		for (;;)
		{
			fd_set readSet;
			FD_ZERO(&readSet);
			FD_SET(socketHandle, &readSet);
			timeval timeout{ 5, 0 };
			const int ready = ::select(0, &readSet, nullptr, nullptr, &timeout);
			if (ready <= 0)
			{
				break;
			}
			const int got = ::recv(socketHandle, buffer, sizeof(buffer), 0);
			if (got <= 0)
			{
				break;
			}
			raw.append(buffer, static_cast<size_t>(got));
		}
		::closesocket(socketHandle);
		const std::size_t headerEnd = raw.find("\r\n\r\n");
		if (headerEnd == std::string::npos)
		{
			error = "HTTP 响应不完整";
			return false;
		}
		const std::string header = raw.substr(0, headerEnd);
		if (header.find("HTTP/1.1 ") != 0)
		{
			error = "HTTP 状态行格式不符：" + header.substr(0, 64);
			return false;
		}
		status = std::atoi(header.c_str() + std::strlen("HTTP/1.1 "));
		body = raw.substr(headerEnd + 4);
		return true;
	}

	bool DesktopSessionAvailable()
	{
		HDESK desktop = ::OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
		if (desktop == nullptr)
		{
			return false;
		}
		::CloseDesktop(desktop);
		return true;
	}

	// 从屏幕 DC 的 (screenX, screenY) 抓 1 个像素（D12：OS 级屏幕捕获，不读 backbuffer）。
	bool CaptureScreenPixel(int screenX, int screenY, unsigned char outRgba[4], std::string& error)
	{
		HDC screen = ::GetDC(nullptr);
		if (screen == nullptr)
		{
			error = "GetDC(NULL) 失败（没有 desktop 会话？）";
			return false;
		}
		HDC memory = ::CreateCompatibleDC(screen);
		HBITMAP bitmap = ::CreateCompatibleBitmap(screen, 1, 1);
		HGDIOBJ oldObject = ::SelectObject(memory, bitmap);
		bool ok = ::BitBlt(memory, 0, 0, 1, 1, screen, screenX, screenY, SRCCOPY) != 0;
		unsigned char pixel[4] = { 0, 0, 0, 0 };
		BITMAPINFO info{};
		info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		info.bmiHeader.biWidth = 1;
		info.bmiHeader.biHeight = -1;
		info.bmiHeader.biPlanes = 1;
		info.bmiHeader.biBitCount = 32;
		info.bmiHeader.biCompression = BI_RGB;
		if (ok)
		{
			ok = ::GetDIBits(memory, bitmap, 0, 1, pixel, &info, DIB_RGB_COLORS) != 0;
		}
		::SelectObject(memory, oldObject);
		::DeleteObject(bitmap);
		::DeleteDC(memory);
		::ReleaseDC(nullptr, screen);
		if (!ok)
		{
			error = "屏幕捕获失败（BitBlt/GetDIBits）";
			return false;
		}
		outRgba[0] = pixel[2]; // DIB 是 BGRA，转 RGBA
		outRgba[1] = pixel[1];
		outRgba[2] = pixel[0];
		outRgba[3] = pixel[3];
		return true;
	}

	// 屏幕捕获前把本进程其它可见顶层窗口藏起来（测试自己建的主机窗/脚本常驻窗可能压在目标窗口上，
	// 用 SetForegroundWindow 不一定能提到前面）。只影响本进程窗口，跑完 RestoreAll 还原。
	struct OtherWindowHider
	{
		std::vector<HWND> Hidden;

		void HideAllExcept(HWND keep)
		{
			Hidden.clear();
			Params params{ this, keep };
			::EnumWindows(&OtherWindowHider::EnumProc, reinterpret_cast<LPARAM>(&params));
		}

		void RestoreAll()
		{
			for (HWND window : Hidden)
			{
				::ShowWindow(window, SW_SHOW);
			}
			Hidden.clear();
		}

	private:
		struct Params
		{
			OtherWindowHider* Self;
			HWND Keep;
		};

		static BOOL CALLBACK EnumProc(HWND window, LPARAM param)
		{
			Params* params = reinterpret_cast<Params*>(param);
			DWORD processId = 0;
			::GetWindowThreadProcessId(window, &processId);
			if (processId != ::GetCurrentProcessId() || window == params->Keep)
			{
				return TRUE;
			}
			if (!::IsWindowVisible(window) || ::IsIconic(window))
			{
				return TRUE;
			}
			::ShowWindow(window, SW_HIDE);
			params->Self->Hidden.push_back(window);
			return TRUE;
		}
	};

	UINT WindowDpi(HWND hwnd)
	{
		typedef UINT(WINAPI* GetDpiForWindowFn)(HWND);
		HMODULE user32 = ::GetModuleHandleA("user32.dll");
		auto getDpi = user32 == nullptr
			? nullptr
			: reinterpret_cast<GetDpiForWindowFn>(::GetProcAddress(user32, "GetDpiForWindow"));
		return getDpi == nullptr ? 0u : getDpi(hwnd);
	}

	// 把整个窗口客户区从屏幕 DC 抓下来存 PNG（诊断用：看"屏幕捕获到底抓到了什么"）。
	bool SaveClientAreaPng(HWND hwnd, std::string const& path, int& outWidth, int& outHeight, std::string& error)
	{
		RECT client{};
		if (!::GetClientRect(hwnd, &client))
		{
			error = "GetClientRect 失败";
			return false;
		}
		outWidth = client.right - client.left;
		outHeight = client.bottom - client.top;
		if (outWidth <= 0 || outHeight <= 0)
		{
			error = "客户区尺寸为空";
			return false;
		}
		POINT origin{ 0, 0 };
		if (!::ClientToScreen(hwnd, &origin))
		{
			error = "ClientToScreen 失败";
			return false;
		}
		HDC screen = ::GetDC(nullptr);
		if (screen == nullptr)
		{
			error = "GetDC(NULL) 失败";
			return false;
		}
		HDC memory = ::CreateCompatibleDC(screen);
		HBITMAP bitmap = ::CreateCompatibleBitmap(screen, outWidth, outHeight);
		HGDIOBJ oldObject = ::SelectObject(memory, bitmap);
		const BOOL copied = ::BitBlt(memory, 0, 0, outWidth, outHeight, screen, origin.x, origin.y, SRCCOPY);
		std::vector<uint8_t> rgba(static_cast<size_t>(outWidth) * static_cast<size_t>(outHeight) * 4u, 0);
		bool ok = copied != 0;
		if (ok)
		{
			BITMAPINFO info{};
			info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
			info.bmiHeader.biWidth = outWidth;
			info.bmiHeader.biHeight = -outHeight; // 自上而下，stbi 按行写
			info.bmiHeader.biPlanes = 1;
			info.bmiHeader.biBitCount = 32;
			info.bmiHeader.biCompression = BI_RGB;
			ok = ::GetDIBits(memory, bitmap, 0, static_cast<UINT>(outHeight), rgba.data(), &info,
			                 DIB_RGB_COLORS) != 0;
			if (ok)
			{
				for (size_t index = 0; index + 3 < rgba.size(); index += 4)
				{
					const uint8_t blue = rgba[index];
					rgba[index] = rgba[index + 2];
					rgba[index + 2] = blue;
					rgba[index + 3] = 255;
				}
			}
		}
		::SelectObject(memory, oldObject);
		::DeleteObject(bitmap);
		::DeleteDC(memory);
		::ReleaseDC(nullptr, screen);
		if (!ok)
		{
			error = "BitBlt/GetDIBits 失败";
			return false;
		}
		if (stbi_write_png(path.c_str(), outWidth, outHeight, 4, rgba.data(), outWidth * 4) == 0)
		{
			error = "stbi_write_png 失败";
			return false;
		}
		return true;
	}

	std::string HexHresult(HRESULT result)
	{
		char buffer[32] = {};
		std::snprintf(buffer, sizeof(buffer), "0x%08lX", static_cast<unsigned long>(result));
		return std::string(buffer);
	}

	LRESULT CALLBACK CaptureStimulusProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		return ::DefWindowProcW(window, message, wParam, lParam);
	}

	// 抓屏刺激窗口：64×64 无边框弹窗，抓帧期间用 GDI 交替刷红/蓝，让 DWM 持续产出新帧
	//（桌面复制的 AcquireNextFrame 只在桌面内容变化时返回）。
	HWND CreateCaptureStimulusWindow(int size)
	{
		const wchar_t* className = L"CascadedEditorCaptureStimulus";
		static bool registered = false;
		HINSTANCE instance = ::GetModuleHandleW(nullptr);
		if (!registered)
		{
			WNDCLASSEXW windowClass{};
			windowClass.cbSize = sizeof(windowClass);
			windowClass.lpfnWndProc = CaptureStimulusProc;
			windowClass.hInstance = instance;
			windowClass.lpszClassName = className;
			// 刺激窗口只用来制造桌面更新，不需要光标；不写 hCursor 也避免 IDC_ARROW 的
			// ANSI/UNICODE 宏在个别包含顺序下解析成 LPSTR（实测 C2664）。
			windowClass.hCursor = nullptr;
			if (::RegisterClassExW(&windowClass) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
			{
				return nullptr;
			}
			registered = true;
		}
		return ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, className,
			L"capture-stimulus", WS_POPUP | WS_VISIBLE, 0, 0, size, size, nullptr, nullptr, instance, nullptr);
	}

	// 用 DXGI Desktop Duplication 抓真实桌面输出（含 independent-flip 交换链）上的一点。
	// 用途（editor-window-panel 3.2 ⑩）：屏幕 DC 的 BitBlt 在 flip 呈现下可能只抓到窗口背景（白），
	// 这条通道拿到的是 DWM 真实合成输出；判据仍是"视口中心是三角形红"，不放松。
	bool CaptureDesktopPixelDxgi(int screenX, int screenY, HWND stimulusWindow, unsigned char outRgba[4],
		std::string& error, int acquireAttempts = 20, int acquireTimeoutMs = 200)
	{
		ID3D11Device* device = nullptr;
		ID3D11DeviceContext* context = nullptr;
		D3D_FEATURE_LEVEL featureLevel = D3D_FEATURE_LEVEL_11_0;
		HRESULT result = ::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
			D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, &featureLevel, &context);
		if (FAILED(result) || device == nullptr)
		{
			error = "D3D11CreateDevice 失败：" + HexHresult(result);
			return false;
		}
		IDXGIDevice* dxgiDevice = nullptr;
		IDXGIAdapter* adapter = nullptr;
		IDXGIOutput* output = nullptr;
		IDXGIOutput1* output1 = nullptr;
		IDXGIOutputDuplication* duplication = nullptr;
		bool success = false;
		do
		{
			result = device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice));
			if (FAILED(result) || dxgiDevice == nullptr)
			{
				error = "IDXGIDevice 取不到：" + HexHresult(result);
				break;
			}
			result = dxgiDevice->GetAdapter(&adapter);
			if (FAILED(result) || adapter == nullptr)
			{
				error = "GetAdapter 失败：" + HexHresult(result);
				break;
			}
			DXGI_OUTPUT_DESC outputDesc{};
			for (UINT index = 0;; ++index)
			{
				IDXGIOutput* candidate = nullptr;
				if (adapter->EnumOutputs(index, &candidate) == DXGI_ERROR_NOT_FOUND || candidate == nullptr)
				{
					break;
				}
				DXGI_OUTPUT_DESC candidateDesc{};
				candidate->GetDesc(&candidateDesc);
				const RECT& rect = candidateDesc.DesktopCoordinates;
				if (screenX >= rect.left && screenX < rect.right && screenY >= rect.top && screenY < rect.bottom)
				{
					output = candidate;
					outputDesc = candidateDesc;
					break;
				}
				candidate->Release();
			}
			if (output == nullptr)
			{
				error = "找不到包含采样点的显示器输出";
				break;
			}
			result = output->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void**>(&output1));
			if (FAILED(result) || output1 == nullptr)
			{
				error = "IDXGIOutput1 取不到：" + HexHresult(result);
				break;
			}
			result = output1->DuplicateOutput(device, &duplication);
			if (FAILED(result) || duplication == nullptr)
			{
				error = "DuplicateOutput 失败：" + HexHresult(result) +
					"（可能有别的程序正在抓屏，或当前会话不支持桌面复制）";
				break;
			}
			// 诊断读数（请求 K 要求）：DuplicateOutput 的 HRESULT 与选中 output 的桌面坐标，
			// 用于核对"duplication 抓的是不是窗口所在那块输出"。
			CA_LOG("[编辑器 测试] ⑩ DXGI 诊断：DuplicateOutput={} desktop=({},{},{},{}) 采样点=({},{}) "
			       "attached={}",
			       HexHresult(result).c_str(), outputDesc.DesktopCoordinates.left,
			       outputDesc.DesktopCoordinates.top, outputDesc.DesktopCoordinates.right,
			       outputDesc.DesktopCoordinates.bottom, screenX, screenY,
			       outputDesc.AttachedToDesktop ? 1 : 0);
			const int localX = screenX - outputDesc.DesktopCoordinates.left;
			const int localY = screenY - outputDesc.DesktopCoordinates.top;
			for (int attempt = 0; attempt < acquireAttempts && !success; ++attempt)
			{
				// 桌面复制只在桌面内容变化时递帧。同一个 duplication 会话里、每次 Acquire 之前用 GDI 在
				// 刺激窗口上刷一块交替色，保证 DWM 有持续更新（新建 duplication 后第一次 Acquire 也常超时）。
				if (stimulusWindow != nullptr)
				{
					HDC stimulusDc = ::GetDC(stimulusWindow);
					if (stimulusDc != nullptr)
					{
						RECT stimulusRect{};
						::GetClientRect(stimulusWindow, &stimulusRect);
						HBRUSH stimulusBrush =
							::CreateSolidBrush((attempt % 2 == 0) ? RGB(255, 0, 0) : RGB(0, 0, 255));
						::FillRect(stimulusDc, &stimulusRect, stimulusBrush);
						::DeleteObject(stimulusBrush);
						::ReleaseDC(stimulusWindow, stimulusDc);
					}
				}
				// 光标移动是桌面复制帧的固有部分（比 GDI 刺激更直接）：在采样点附近左右各 1px 移动。
				::SetCursorPos(screenX + ((attempt % 2 == 0) ? 1 : -1), screenY);
				::Sleep(30);
				DXGI_OUTDUPL_FRAME_INFO frameInfo{};
				IDXGIResource* resource = nullptr;
				result = duplication->AcquireNextFrame(static_cast<UINT>(acquireTimeoutMs), &frameInfo, &resource);
				if (result == DXGI_ERROR_WAIT_TIMEOUT)
				{
					continue;
				}
				if (FAILED(result) || resource == nullptr)
				{
					error = "AcquireNextFrame 失败：" + HexHresult(result);
					break;
				}
				ID3D11Texture2D* texture = nullptr;
				result = resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture));
				if (SUCCEEDED(result) && texture != nullptr)
				{
					D3D11_TEXTURE2D_DESC textureDesc{};
					texture->GetDesc(&textureDesc);
					D3D11_TEXTURE2D_DESC stagingDesc = textureDesc;
					stagingDesc.Usage = D3D11_USAGE_STAGING;
					stagingDesc.BindFlags = 0;
					stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
					stagingDesc.MiscFlags = 0;
					stagingDesc.ArraySize = 1;
					stagingDesc.MipLevels = 1;
					stagingDesc.SampleDesc.Count = 1;
					stagingDesc.SampleDesc.Quality = 0;
					ID3D11Texture2D* staging = nullptr;
					if (SUCCEEDED(device->CreateTexture2D(&stagingDesc, nullptr, &staging)) && staging != nullptr)
					{
						context->CopyResource(staging, texture);
						D3D11_MAPPED_SUBRESOURCE mapped{};
						if (SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped)))
						{
							if (localX >= 0 && localY >= 0 && localX < static_cast<int>(textureDesc.Width) &&
								localY < static_cast<int>(textureDesc.Height))
							{
								const unsigned char* row = static_cast<const unsigned char*>(mapped.pData) +
									static_cast<size_t>(localY) * mapped.RowPitch +
									static_cast<size_t>(localX) * 4u;
								outRgba[0] = row[2];
								outRgba[1] = row[1];
								outRgba[2] = row[0];
								outRgba[3] = row[3];
								success = true;
							}
							else
							{
								error = "采样点不在桌面纹理范围内";
							}
							context->Unmap(staging, 0);
						}
						else
						{
							error = "Map staging 纹理失败";
						}
						staging->Release();
					}
					else
					{
						error = "创建 staging 纹理失败";
					}
					texture->Release();
				}
				else
				{
					error = "桌面资源转 ID3D11Texture2D 失败";
				}
				resource->Release();
				duplication->ReleaseFrame();
				if (!success)
				{
					::Sleep(100);
				}
			}
			if (!success && error.empty())
			{
				error = "Desktop Duplication " + std::to_string(acquireAttempts) + " 次尝试内没有可用帧";
			}
		} while (false);
		if (duplication != nullptr)
		{
			duplication->Release();
		}
		if (output1 != nullptr)
		{
			output1->Release();
		}
		if (output != nullptr)
		{
			output->Release();
		}
		if (adapter != nullptr)
		{
			adapter->Release();
		}
		if (dxgiDevice != nullptr)
		{
			dxgiDevice->Release();
		}
		if (context != nullptr)
		{
			context->Release();
		}
		if (device != nullptr)
		{
			device->Release();
		}
		return success;
	}

	// Windows.Graphics.Capture（按窗口抓内容）：主通道。窗口内容由 DWM 直接交付，不依赖桌面变化递帧，
	// 也不依赖 BitBlt 能否看到 flip-model 呈现。采样点按「捕获帧尺寸 / 读数客户区尺寸」换算。
	bool CaptureItemPixelWgc(winrt::Windows::Graphics::Capture::GraphicsCaptureItem const& item, int clientX,
		int clientY, int referenceClientWidth, int referenceClientHeight, unsigned char outRgba[4],
		std::string& error, int timeoutMs = 6000)
	{
		using namespace winrt;
		using namespace winrt::Windows::Graphics;
		using namespace winrt::Windows::Graphics::Capture;
		using namespace winrt::Windows::Graphics::DirectX;
		using namespace winrt::Windows::Graphics::DirectX::Direct3D11;
		try
		{
			try
			{
				winrt::init_apartment(winrt::apartment_type::multi_threaded);
			}
			catch (winrt::hresult_error const&)
			{
				// 线程已初始化过（公寓模式不同）：自由线程帧池不依赖公寓模式，继续。
			}
			com_ptr<ID3D11Device> device;
			com_ptr<ID3D11DeviceContext> context;
			D3D_FEATURE_LEVEL featureLevel = D3D_FEATURE_LEVEL_11_0;
			check_hresult(::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
				D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, device.put(), &featureLevel,
				context.put()));
			com_ptr<IDXGIDevice> dxgiDevice = device.as<IDXGIDevice>();
			com_ptr<::IInspectable> inspectableDevice;
			check_hresult(::CreateDirect3D11DeviceFromDXGIDevice(dxgiDevice.get(), inspectableDevice.put()));
			IDirect3DDevice direct3DDevice = inspectableDevice.as<IDirect3DDevice>();

			auto framePool = Direct3D11CaptureFramePool::CreateFreeThreaded(direct3DDevice,
				DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, item.Size());
			auto session = framePool.CreateCaptureSession(item);

			struct WgcFrameState
			{
				std::mutex Mutex;
				bool Got = false;
				int Width = 0;
				int Height = 0;
				std::string Error;
				unsigned char Pixel[4] = { 0, 0, 0, 0 };
			};
			// 帧回调可能在函数返回后仍有 in-flight 一次：状态放 shared_ptr 里被回调按值持有，避免悬空引用。
			auto state = std::make_shared<WgcFrameState>();
			auto handler = [state, device, context, clientX, clientY, referenceClientWidth, referenceClientHeight](
				Direct3D11CaptureFramePool const& sender, winrt::Windows::Foundation::IInspectable const&) {
				try
				{
					auto frame = sender.TryGetNextFrame();
					::IUnknown* rawSurface = winrt::get_unknown(frame.Surface());
					com_ptr<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess> access;
					check_hresult(rawSurface->QueryInterface(
						__uuidof(::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess),
						access.put_void()));
					com_ptr<ID3D11Texture2D> texture;
					check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D), texture.put_void()));
					D3D11_TEXTURE2D_DESC description{};
					texture->GetDesc(&description);
					D3D11_TEXTURE2D_DESC stagingDescription = description;
					stagingDescription.Usage = D3D11_USAGE_STAGING;
					stagingDescription.BindFlags = 0;
					stagingDescription.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
					stagingDescription.MiscFlags = 0;
					stagingDescription.ArraySize = 1;
					stagingDescription.MipLevels = 1;
					stagingDescription.SampleDesc.Count = 1;
					stagingDescription.SampleDesc.Quality = 0;
					com_ptr<ID3D11Texture2D> stagingTexture;
					check_hresult(device->CreateTexture2D(&stagingDescription, nullptr, stagingTexture.put()));
					context->CopyResource(stagingTexture.get(), texture.get());
					D3D11_MAPPED_SUBRESOURCE mapped{};
					check_hresult(context->Map(stagingTexture.get(), 0, D3D11_MAP_READ, 0, &mapped));
					const int width = static_cast<int>(description.Width);
					const int height = static_cast<int>(description.Height);
					int sampleX = clientX;
					int sampleY = clientY;
					if (referenceClientWidth > 0 && referenceClientHeight > 0)
					{
						sampleX = static_cast<int>(static_cast<long long>(clientX) * width / referenceClientWidth);
						sampleY = static_cast<int>(static_cast<long long>(clientY) * height / referenceClientHeight);
					}
					{
						std::lock_guard<std::mutex> guard(state->Mutex);
						state->Width = width;
						state->Height = height;
						if (sampleX >= 0 && sampleY >= 0 && sampleX < width && sampleY < height)
						{
							const unsigned char* row = static_cast<const unsigned char*>(mapped.pData) +
								static_cast<size_t>(sampleY) * mapped.RowPitch +
								static_cast<size_t>(sampleX) * 4u;
							state->Pixel[0] = row[2];
							state->Pixel[1] = row[1];
							state->Pixel[2] = row[0];
							state->Pixel[3] = row[3];
							state->Got = true;
						}
						else
						{
							state->Error = "采样点不在捕获帧内";
						}
					}
					context->Unmap(stagingTexture.get(), 0);
				}
				catch (winrt::hresult_error const& ex)
				{
					std::lock_guard<std::mutex> guard(state->Mutex);
					state->Error =
						"帧处理失败：" + winrt::to_string(ex.message()) + "（" + HexHresult(ex.code()) + "）";
				}
				catch (...)
				{
					std::lock_guard<std::mutex> guard(state->Mutex);
					state->Error = "帧处理失败：未知异常";
				}
			};
			auto token = framePool.FrameArrived(handler);
			session.StartCapture();
			for (int waited = 0; waited < timeoutMs; waited += 50)
			{
				{
					std::lock_guard<std::mutex> guard(state->Mutex);
					if (state->Got)
					{
						break;
					}
				}
				::Sleep(50);
			}
			session.Close();
			framePool.FrameArrived(token);
			framePool.Close();
			{
				std::lock_guard<std::mutex> guard(state->Mutex);
				if (!state->Got)
				{
					error = state->Error.empty() ? "Windows.Graphics.Capture 在超时内没有帧" : state->Error;
					return false;
				}
				outRgba[0] = state->Pixel[0];
				outRgba[1] = state->Pixel[1];
				outRgba[2] = state->Pixel[2];
				outRgba[3] = state->Pixel[3];
				CA_LOG("[编辑器 测试] ⑩ WGC 帧尺寸={}x{} 采样点=({},{})", state->Width, state->Height, clientX,
				       clientY);
			}
			return true;
		}
		catch (winrt::hresult_error const& ex)
		{
			error = "Windows.Graphics.Capture 失败：" + winrt::to_string(ex.message()) + "（" + HexHresult(ex.code()) +
				"）";
			return false;
		}
		catch (std::exception const& ex)
		{
			error = std::string("Windows.Graphics.Capture 异常：") + ex.what();
			return false;
		}
	}

	// WGC 按窗口捕获：采样点是客户区坐标，按「帧尺寸 / 读数客户区尺寸」换算（帧可能含边框）。
	bool CaptureWindowPixelWgc(HWND hwnd, int clientX, int clientY, int referenceClientWidth,
		int referenceClientHeight, unsigned char outRgba[4], std::string& error, int timeoutMs = 6000)
	{
		using namespace winrt;
		using namespace winrt::Windows::Graphics::Capture;
		try
		{
			auto interop = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
			GraphicsCaptureItem item{ nullptr };
			check_hresult(interop->CreateForWindow(hwnd, winrt::guid_of<GraphicsCaptureItem>(),
				winrt::put_abi(item)));
			return CaptureItemPixelWgc(item, clientX, clientY, referenceClientWidth, referenceClientHeight, outRgba,
				error, timeoutMs);
		}
		catch (winrt::hresult_error const& ex)
		{
			error = "CreateForWindow 失败：" + winrt::to_string(ex.message()) + "（" + HexHresult(ex.code()) + "）";
			return false;
		}
	}

	// WGC 按显示器捕获：DWM 合成后的真实屏幕内容（independent-flip 的窗口也应包含），是展示证明最强通道。
	bool CaptureMonitorPixelWgc(HMONITOR monitor, int screenX, int screenY, unsigned char outRgba[4],
		std::string& error, int timeoutMs = 6000)
	{
		using namespace winrt;
		using namespace winrt::Windows::Graphics::Capture;
		try
		{
			MONITORINFO monitorInfo{};
			monitorInfo.cbSize = sizeof(monitorInfo);
			if (!::GetMonitorInfoW(monitor, &monitorInfo))
			{
				error = "GetMonitorInfo 失败";
				return false;
			}
			auto interop = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
			GraphicsCaptureItem item{ nullptr };
			check_hresult(interop->CreateForMonitor(monitor, winrt::guid_of<GraphicsCaptureItem>(),
				winrt::put_abi(item)));
			const int monitorWidth = monitorInfo.rcMonitor.right - monitorInfo.rcMonitor.left;
			const int monitorHeight = monitorInfo.rcMonitor.bottom - monitorInfo.rcMonitor.top;
			const int localX = screenX - monitorInfo.rcMonitor.left;
			const int localY = screenY - monitorInfo.rcMonitor.top;
			return CaptureItemPixelWgc(item, localX, localY, monitorWidth, monitorHeight, outRgba, error, timeoutMs);
		}
		catch (winrt::hresult_error const& ex)
		{
			error = "CreateForMonitor 失败：" + winrt::to_string(ex.message()) + "（" + HexHresult(ex.code()) + "）";
			return false;
		}
	}

	// 渲染证明（⑨/⑪）：按读数行的 graphSelf 解析出离屏捕获纹理，Readback 它的中心像素并判红。
	// 容差与 D12 的屏幕捕获一致（R>200、G<60、B<60），背景是 (0,128,0) 的清除色，不会误判。
	bool ReadCaptureCenterRed(TestContext& ctx, HostProbeReadings const& readings, std::string& detail)
	{
		ProbeNativeObjects objects = ResolveProbeObjects(readings);
		if (objects.graph == nullptr || !objects.captureImage.IsValid())
		{
			detail = "读数行 graphSelf/capture 解析失败（graph=0x" +
				std::to_string(reinterpret_cast<uintptr_t>(objects.graph)) + "）";
			return false;
		}
		int captureWidth = 0;
		int captureHeight = 0;
		if (!ParseSize(readings.Get("capture"), captureWidth, captureHeight) || captureWidth <= 0 ||
			captureHeight <= 0)
		{
			detail = "读数行的捕获尺寸非法：" + readings.Get("capture");
			return false;
		}
		std::vector<uint8_t> pixels(static_cast<size_t>(
			GetImageByteSize(captureWidth, captureHeight, ETextureFormat::E_R8G8B8A8_UNORM)));
		auto token = ctx.pGPUBackend->Readback(objects.captureImage, pixels);
		if (!token)
		{
			detail = "Readback 返回空 token";
			return false;
		}
		token->Wait();
		const size_t index =
			(static_cast<size_t>(captureHeight / 2) * static_cast<size_t>(captureWidth) +
			 static_cast<size_t>(captureWidth / 2)) * 4u;
		const unsigned char r = pixels[index];
		const unsigned char g = pixels[index + 1];
		const unsigned char b = pixels[index + 2];
		const unsigned char a = pixels[index + 3];
		char text[256] = {};
		std::snprintf(text, sizeof(text), "capture=%dx%d center=(%u,%u,%u,%u)", captureWidth, captureHeight,
		              r, g, b, a);
		detail = text;
		// 判据（工件修订：与既有探针一致的精确像素，不放宽）：离屏捕获中心必须精确是三角形红。
		return r == 255 && g == 0 && b == 0 && a == 255;
	}

	std::string ReadWindowTitle(cawindow::IWindow* window)
	{
		if (window == nullptr)
		{
			return std::string();
		}
		castl::string_view title = window->GetWindowName();
		return std::string(title.data(), title.size());
	}
}

// ---- TestEditorWindowPanel（editor-window-panel 第 18 用例）----
// 覆盖（tasks 1.2/1.3/1.5/1.6/1.7 与 3.1/3.2）：服务门控与握手、对象往返（C++ 读回）、撤销、六个协议
// 错误码、对象失效、线程边界、单窗口分栏读数、scene view 两层像素证据、改尺寸后重建。
//
// 读数来源：托管侧每帧写 `[编辑器 读数]`（窗口/分栏/图对象句柄/执行计数/命令原生调用计数），C++ 侧读
// 自己的日志；像素由 C++ 侧按 `graphSelf` 解析出离屏捕获纹理后 Readback（1.7 修订：托管绑定面无
// Readback）。本用例必须用 `--headless` 跑（日志才会落盘到 test_output/TestEditorWindowPanel.log）。
void TestEditorWindowPanel(TestContext& ctx)
{
	auto fail = [](char const* code, castl::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_EDITOR_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_EDITOR_HOST", castl::string("托管侧不可用：") + pScriptHost->LastError());
	}

	struct EditorEnvGuard
	{
		~EditorEnvGuard()
		{
			::SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);
			// imgui-asset-browser 1.1：仅后端门控残留 =off 会让本用例（依赖壳窗）40 秒超时且不点名门控，
			// 所以每个会碰 CASCADED_EDITOR 的用例/守卫都把它清回未设置。
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL_SELFTEST", nullptr);
			// editor-imgui-shell：UI 门控与捕获间隔（残留会把后续用例拖进 imgui 壳模式或改捕获节奏）。
			::SetEnvironmentVariableA("CASCADED_EDITOR_UI", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PANEL_WIDTH", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", nullptr);
		}
	} envGuard;
	// D9：测试自己设门控与**专用端口**（避开默认 18390，防止干扰本机其它实例），跑后由守卫清理。
	::SetEnvironmentVariableA("CASCADED_EDITOR", "1");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", "18391");

	// 编号 1 = 一个存活窗口（默认 IWindow 表面），编号 2 = 窗口系统；编辑器另建它**唯一**的目标窗口。
	auto newWindow = ctx.pWindowSystem->NewWindow(640, 480, "Editor Test Host Window");
	auto windowKeepAlive = newWindow.lock();
	if (windowKeepAlive == nullptr)
	{
		fail("E_EDITOR_WINDOW", "IWindowSystem::NewWindow 返回了空弱引用");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowKeepAlive.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);

	const std::string baselineError = pScriptHost->LastError();

	// 真实帧语义：每帧 Tick（主线程 drain + 渲染）+ UpdateSystem（glfwPollEvents 泵线程消息）。
	auto pumpFrames = [&](int frames) {
		for (int index = 0; index < frames; ++index)
		{
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};

	// 读数行落盘文件（托管侧每帧追加）：不依赖 --headless 的 stdout 重定向 —— 可见窗口模式
	// （CASCADED_EDITOR_DISPLAY_PROOF=1，不带 --headless）也能读读数与服务标记行。
	const char* readingsPath = "test_output/editor_readings.txt";
	std::filesystem::create_directories("test_output");
	std::error_code readingsRemoveError;
	std::filesystem::remove(readingsPath, readingsRemoveError);
	::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", readingsPath);
	char displayProofEnv[16] = {};
	::GetEnvironmentVariableA("CASCADED_EDITOR_DISPLAY_PROOF", displayProofEnv, sizeof(displayProofEnv));
	const bool displayProofMode = std::string(displayProofEnv) == "1";
	pumpFrames(1); // 第一次 Tick：绑定表面 + 脚本建常驻窗
	const int baselineCount = ctx.pWindowSystem->GetWindowCount();

	// M14（工件修订）：Debug 自检开关 no-runtime 变体 —— 断言编辑器明确禁用、进程不崩，然后结束用例。
	{
		char selfTest[64] = {};
		::GetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", selfTest, sizeof(selfTest));
		if (std::string(selfTest) == "no-runtime")
		{
			pumpFrames(6);
			HostProbeReadings disabledReadings;
			if (ReadEditorReadings(readingsPath, &disabledReadings) && disabledReadings.Get("state") == "running")
			{
				fail("E_EDITOR_NO_RUNTIME", "自检开关 no-runtime 下编辑器仍进入运行态");
			}
			if (!LogContains(readingsPath, "禁用：") || !LogContains(readingsPath, "运行时缺失"))
			{
				fail("E_EDITOR_NO_RUNTIME", "no-runtime 自检没有产生明确的运行时缺失禁用日志");
			}
			if (!LogContains(readingsPath, "已关闭"))
			{
				fail("E_EDITOR_NO_RUNTIME", "no-runtime 禁用之后服务没有走关闭路径");
			}
			CA_LOG("[编辑器 测试] M14 no-runtime 自检通过：编辑器明确禁用（日志含运行时缺失原因）、服务已关闭，"
			       "进程未崩");
			windowKeepAlive->CloseWindow();
			windowKeepAlive.reset();
			ctx.pWindowSystem->UpdateSystem();
			return;
		}
	}

	// 等编辑器进入运行态：读数行 objects=1（目标窗口已登记）+ controller=1 + nav=1 + exec>0（已渲染过）。
	// 上限 40 秒（测试内常量，不是产品默认值）：WebView2 首启 + 渲染首帧；0.2 探针实测 22 帧内完成。
	HostProbeReadings readings;
	bool ready = false;
	{
		const auto startedAt = std::chrono::steady_clock::now();
		int frames = 0;
		while (true)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 40000.0)
			{
				break;
			}
			++frames;
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			// 三分区（D9）：**两个** WebView2 控制器都要就绪（controller/nav = 对象检查器，
			// dockController/dockNav = 底部资产浏览器 dock）—— 第一控制器绿就整体当绿是不合格的判据。
			if ((frames % 5) == 0 && ReadEditorReadings(readingsPath, &readings) &&
				readings.Get("objects") == "1" && readings.I64("exec") > 0 &&
				readings.Get("controller") == "1" && readings.Get("nav") == "1" &&
				readings.Get("dockController") == "1" && readings.Get("dockNav") == "1")
			{
				ready = true;
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	}
	if (!ready)
	{
		ReadEditorReadings(readingsPath, &readings);
		// 启动阶段的禁用（dock 高越界等）发生在读数泵跑起来之前：那时没有 `[编辑器 读数]` 行可读，
		// error 字段会空着。退回服务写进读数文件的「禁用：<原因>」标记行 —— 判据要求的是"原因点名"
		// （CASCADED_EDITOR_DOCK_HEIGHT=0 非法 / 超出范围 1..客户区高-1），不要求从哪个通道读。
		std::string errorText = readings.Get("error");
		if (errorText.empty() || errorText == "-")
		{
			std::string disabledReason;
			if (ReadLoggedValue(readingsPath, "禁用：", &disabledReason))
			{
				errorText = "禁用：" + disabledReason;
			}
		}
		char detail[768] = {};
		std::snprintf(detail, sizeof(detail),
		              "编辑器 40 秒内没有进入运行态：objects=%s controller=%s nav=%s dockController=%s "
		              "dockNav=%s exec=%s error=%s；LastError=%s",
		              readings.Get("objects").c_str(), readings.Get("controller").c_str(),
		              readings.Get("nav").c_str(), readings.Get("dockController").c_str(),
		              readings.Get("dockNav").c_str(), readings.Get("exec").c_str(),
		              errorText.c_str(), pScriptHost->LastError());
		fail("E_EDITOR_START", detail);
	}
	CA_LOG("[编辑器 测试] 启动读数：mode={} objects={} controller={} nav={} dockController={} dockNav={} "
	       "exec={} client={} panel={} viewport={} dock={} windowSelf={}",
	       readings.Get("mode").c_str(), readings.Get("objects").c_str(), readings.Get("controller").c_str(),
	       readings.Get("nav").c_str(), readings.Get("dockController").c_str(), readings.Get("dockNav").c_str(),
	       readings.Get("exec").c_str(), readings.Get("client").c_str(), readings.Get("panel").c_str(),
	       readings.Get("viewport").c_str(), readings.Get("dock").c_str(), readings.Get("windowSelf").c_str());

	// ⑥ 单窗口三分区：窗口计数增量 1；读数行有两控制器 + 导航 + 模式 + 面板/视口/dock 三矩形铺满客户区。
	const int countAfterStart = ctx.pWindowSystem->GetWindowCount();
	if (countAfterStart != baselineCount + 1)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "编辑器窗口计数不符：基线 %d → 运行态 %d（期望 +1，不许出现第二个壳窗口）", baselineCount,
		              countAfterStart);
		fail("E_EDITOR_WINDOW_COUNT", detail);
	}
	if (readings.Get("mode") != "main-thread")
	{
		fail("E_EDITOR_MODE", "UI 线程模式不是 main-thread：" + readings.Get("mode"));
	}
	int clientWidth = 0;
	int clientHeight = 0;
	Rect4 panelRect;
	Rect4 viewportRect;
	Rect4 dockRect;
	// 三分区（editor-asset-browser D9）：dock 高默认 240（EditorService.DefaultDockHeight），期望视口高 =
	// 客户区高 − 240 在这里**写死**（不从被测读数自取；2026-11-24 用户裁定底部通栏 dock）。
	const int expectedDockHeight = 240;
	if (!ParseSize(readings.Get("client"), clientWidth, clientHeight) ||
		!ParseRect(readings.Get("panel"), panelRect) || !ParseRect(readings.Get("viewport"), viewportRect) ||
		!ParseRect(readings.Get("dock"), dockRect))
	{
		fail("E_EDITOR_LAYOUT_READINGS", "读数行缺少 client/panel/viewport/dock：" + readings.Get("panel") + " / " +
			readings.Get("viewport") + " / " + readings.Get("dock"));
	}
	if (panelRect.x != viewportRect.w || panelRect.w + viewportRect.w != clientWidth ||
		viewportRect.h != clientHeight - expectedDockHeight || panelRect.h != clientHeight - expectedDockHeight)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "分栏没有铺满客户区：client=%dx%d viewport=(%d,%d,%d,%d) panel=(%d,%d,%d,%d)", clientWidth,
		              clientHeight, viewportRect.x, viewportRect.y, viewportRect.w, viewportRect.h, panelRect.x,
		              panelRect.y, panelRect.w, panelRect.h);
		fail("E_EDITOR_LAYOUT", detail);
	}
	// dock 底部通栏：y = 客户区高 − 240、宽 = 客户区宽、高 = 240（三分区铺满的另一半）。
	if (dockRect.x != 0 || dockRect.y != clientHeight - expectedDockHeight || dockRect.w != clientWidth ||
		dockRect.h != expectedDockHeight)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "底部 dock 矩形不对：dock=(%d,%d,%d,%d) 期望=(0,%d,%d,%d)", dockRect.x, dockRect.y,
		              dockRect.w, dockRect.h, clientHeight - expectedDockHeight, clientWidth, expectedDockHeight);
		fail("E_EDITOR_LAYOUT_DOCK", detail);
	}
	const uint64_t windowSelf = readings.U64("windowSelf");
	if (windowSelf == 0)
	{
		fail("E_EDITOR_WINDOW_SELF", "读数行 windowSelf 为 0");
	}
	auto* targetWindow = reinterpret_cast<cawindow::IWindow*>(static_cast<uintptr_t>(windowSelf));
	const std::string originalTitle = ReadWindowTitle(targetWindow);

	if (std::getenv("CASCADED_WEBVIEW_EMPTY"))
	{
		auto output = ResolveProbeObjects(readings);
		if (output.graph || readings.I64("passes") != 0 || !output.windowImage.IsValid())
			fail("E_EMPTY_VIEWPORT", "Expected an empty project and a host presentation");
		auto desc = output.windowImage.GetWindowHandle()->GetBackbufferDescriptor();
		std::vector<uint8_t> pixels(size_t(desc.width) * desc.height * 4);
		auto pending = ctx.pGPUBackend->Readback(output.windowImage, pixels);
		if (!pending) fail("E_EMPTY_VIEWPORT", "Missing window readback");
		pumpFrames(2);
		pending->Wait();
		auto offset = (size_t(viewportRect.h/2)*desc.width + viewportRect.w/2)*4;
		if (!pending->IsReady() || pixels[offset] || pixels[offset+1] || pixels[offset+2] || pixels[offset+3] != 255)
			fail("E_EMPTY_VIEWPORT", "Empty WebView scene was not opaque black");
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
		pumpFrames(2);
		windowKeepAlive->CloseWindow();
		return;
	}
	CA_LOG("[编辑器 测试] 目标窗口：windowSelf=0x{:x} 原标题=\"{}\" 初始尺寸={}x{}", windowSelf,
	       originalTitle.c_str(), clientWidth, clientHeight);

	// ⑨ 渲染证明（首帧）：读数行 exec>0 且离屏捕获中心像素是三角形红。
	{
		std::string pixelDetail;
		const bool red = ReadCaptureCenterRed(ctx, readings, pixelDetail);
		CA_LOG("[编辑器 像素] 渲染证明（首帧）：{}（exec={} capture={}）", pixelDetail.c_str(),
		       readings.Get("exec").c_str(), readings.Get("capture").c_str());
		if (!red)
		{
			fail("E_EDITOR_CAPTURE_PIXEL", "离屏捕获中心不是三角形红：" + pixelDetail);
		}
	}

	// M6（工件修订）视口正控：直接从原生图记录里读**批级与绘制级**的视口/剪裁矩形：
	//   · 捕获 pass（外部纹理附件、无参 AddTrianglePass）= 整张捕获目标；
	//   · 窗口 pass（后台缓冲附件、带视口重载）= 左侧视口区域。
	// 现有 17 用例不读这两个字段，所以这条是独立判据（默认视口不被零矩形/错值破坏）。
	{
		ProbeNativeObjects objects = ResolveProbeObjects(readings);
		if (objects.graph == nullptr)
		{
			fail("E_EDITOR_GRAPH", "读数行 graphSelf 解析失败（图对象为空）");
		}
		int captureWidth = 0;
		int captureHeight = 0;
		if (!ParseSize(readings.Get("capture"), captureWidth, captureHeight) || captureWidth <= 0 ||
			captureHeight <= 0)
		{
			fail("E_EDITOR_GRAPH", "读数行 capture 尺寸非法：" + readings.Get("capture"));
		}
		Rect4 viewportNow;
		if (!ParseRect(readings.Get("viewport"), viewportNow))
		{
			fail("E_EDITOR_GRAPH", "读数行 viewport 非法");
		}
		int checkedPasses = 0;
		auto* presentation = reinterpret_cast<GPUGraph*>(static_cast<uintptr_t>(readings.U64("presentGraphSelf")));
		if (!presentation || presentation->GetFinalizePass().m_PresentBackBuffers.size() != 1)
			fail("E_EDITOR_GRAPH", "Missing host presentation");
		for (auto* graph : {objects.graph, presentation})
		for (RenderPass const& pass : graph->GetRenderPasses())
		{
			ImageHandle attachment;
			for (ImageHandle const& candidate : pass.GetAttachments())
			{
				if (candidate.IsValid())
				{
					attachment = candidate;
					break;
				}
			}
			if (!attachment.IsValid())
			{
				fail("E_EDITOR_GRAPH", "图里的 pass 没有附件");
			}
			const bool backbuffer = attachment.GetType() == ImageHandle::ImageType::Backbuffer;
			const int expectedX = 0;
			const int expectedY = 0;
			const int expectedW = backbuffer ? viewportNow.w : captureWidth;
			const int expectedH = backbuffer ? viewportNow.h : captureHeight;
			for (DrawCallBatch const& batch : pass.GetDrawCallBatches())
			{
				if (!batch.m_ViewPort.Valid() || !batch.m_Sissor.Valid())
				{
					fail("E_EDITOR_DEFAULT_VIEWPORT", "pass 的批级视口/剪裁矩形无效（默认视口正控失败）");
				}
				ViewRectData const& batchViewport = batch.m_ViewPort.Get();
				ViewRectData const& batchScissor = batch.m_Sissor.Get();
				if (batchViewport.x != expectedX || batchViewport.y != expectedY ||
					batchViewport.width != expectedW || batchViewport.height != expectedH ||
					batchScissor.x != expectedX || batchScissor.y != expectedY ||
					batchScissor.width != expectedW || batchScissor.height != expectedH)
				{
					char detail[512] = {};
					std::snprintf(detail, sizeof(detail),
					              "批级矩形不符（backbuffer=%d）：viewport=(%d,%d,%d,%d) scissor=(%d,%d,%d,%d) "
					              "期望=(%d,%d,%d,%d)",
					              backbuffer ? 1 : 0, batchViewport.x, batchViewport.y, batchViewport.width,
					              batchViewport.height, batchScissor.x, batchScissor.y, batchScissor.width,
					              batchScissor.height, expectedX, expectedY, expectedW, expectedH);
					fail("E_EDITOR_DEFAULT_VIEWPORT", detail);
				}
				for (DrawCall const& call : batch.m_DrawCalls)
				{
					if (!call.GetViewPort().Valid() || !call.GetScissor().Valid())
					{
						fail("E_EDITOR_DEFAULT_VIEWPORT", "绘制级视口/剪裁矩形无效");
					}
					ViewRectData const& callViewport = call.GetViewPort().Get();
					ViewRectData const& callScissor = call.GetScissor().Get();
					if (callViewport.x != expectedX || callViewport.y != expectedY ||
						callViewport.width != expectedW || callViewport.height != expectedH ||
						callScissor.x != expectedX || callScissor.y != expectedY ||
						callScissor.width != expectedW || callScissor.height != expectedH)
					{
						fail("E_EDITOR_DEFAULT_VIEWPORT", "绘制级矩形与批级/期望不一致");
					}
				}
			}
			++checkedPasses;
		}
		if (checkedPasses != 2)
		{
			char detail[128] = {};
			std::snprintf(detail, sizeof(detail), "图的 pass 数 %d ≠ 2（窗口 + 捕获）", checkedPasses);
			fail("E_EDITOR_GRAPH", detail);
		}
		CA_LOG("[编辑器 测试] M6 视口正控通过：2 个 pass 的批级/绘制级视口与剪裁矩形分别等于窗口左侧视口"
		       "({}x{}) 与整张捕获目标({}x{})",
		       viewportNow.w, viewportNow.h, captureWidth, captureHeight);
	}

	// ⑩ 的诊断（初始布局，改尺寸之前）：把客户区整块抓成 PNG。这条不是断言，只是证据 ——
	// 屏幕捕获失败时用它区分"抓错区域"与"渲染没上屏"。
	if (DesktopSessionAvailable())
	{
		void* diagnosticHandle = targetWindow->GetNativeWindowHandle();
		HWND diagnosticWindow = diagnosticHandle == nullptr ? nullptr : *static_cast<HWND*>(diagnosticHandle);
		if (diagnosticWindow != nullptr)
		{
			::ShowWindow(diagnosticWindow, SW_SHOW);
			::SetForegroundWindow(diagnosticWindow);
			OtherWindowHider diagnosticHider;
			diagnosticHider.HideAllExcept(diagnosticWindow);
			::Sleep(300);
			ctx.pWindowSystem->UpdateSystem();
			int diagnosticWidth = 0;
			int diagnosticHeight = 0;
			std::string diagnosticError;
			const std::string diagnosticPath =
				std::string("test_output/editor_screen_capture_") + ctx.backendName + "_initial.png";
			if (SaveClientAreaPng(diagnosticWindow, diagnosticPath, diagnosticWidth, diagnosticHeight,
			                      diagnosticError))
			{
				CA_LOG("[编辑器 测试] 诊断 PNG（初始布局）：{} 客户区={}x{}", diagnosticPath.c_str(), diagnosticWidth,
				       diagnosticHeight);
			}
			else
			{
				CA_LOG("[编辑器 测试] 诊断 PNG 写入失败：{}", diagnosticError.c_str());
			}
			diagnosticHider.RestoreAll();
		}
	}

	// ⑥ 单窗口尺寸同步：C++ 侧直接 SetWindowSize → 读数行的客户区/视口/面板必须同步。
	targetWindow->SetWindowSize(1000, 640);
	pumpFrames(4);
	if (!ReadEditorReadings(readingsPath, &readings))
	{
		fail("E_EDITOR_LAYOUT_READINGS", "尺寸同步后没有读数行");
	}
	if (readings.Get("client") != "1000x640")
	{
		fail("E_EDITOR_LAYOUT", "C++ SetWindowSize(1000,640) 之后读数行 client=" + readings.Get("client"));
	}
	if (!ParseRect(readings.Get("viewport"), viewportRect) || !ParseRect(readings.Get("panel"), panelRect) ||
		!ParseRect(readings.Get("dock"), dockRect))
	{
		fail("E_EDITOR_LAYOUT_READINGS", "尺寸同步后读数行缺少矩形");
	}
	if (viewportRect.w != 680 || panelRect.x != 680 || panelRect.w != 320 ||
		viewportRect.h != 640 - expectedDockHeight)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "改尺寸后分栏不对：viewport=(%d,%d,%d,%d) panel=(%d,%d,%d,%d)",
		              viewportRect.x, viewportRect.y, viewportRect.w, viewportRect.h, panelRect.x, panelRect.y,
		              panelRect.w, panelRect.h);
		fail("E_EDITOR_LAYOUT", detail);
	}
	// 改尺寸后 dock 仍底部通栏（1000x640 客户区 → dock=(0,400,1000,240)）。
	if (dockRect.x != 0 || dockRect.y != 640 - expectedDockHeight || dockRect.w != 1000 ||
		dockRect.h != expectedDockHeight)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail),
		              "改尺寸后 dock 矩形不对：dock=(%d,%d,%d,%d) 期望=(0,%d,1000,%d)", dockRect.x, dockRect.y,
		              dockRect.w, dockRect.h, 640 - expectedDockHeight, expectedDockHeight);
		fail("E_EDITOR_LAYOUT_DOCK", detail);
	}
	CA_LOG("[编辑器 测试] ⑥ 单窗口三分区：计数 +1、两控制器/导航就绪、C++ SetWindowSize 后读数同步"
	       "（client=1000x640、viewport=680x400、panel=680,0,320,400、dock=0,400,1000,240）");

	// 1.2 的静态页读数：资源存在 ⇒ 200 + 页面本体；资源缺失 ⇒ 503 + 说明"资源未构建"的错误页。
	// **期望值来自服务自己打出的「面板静态根：<绝对路径>」行**（读数文件，两条通道都在），
	// 不在测试端按 CWD 另算一遍 —— 1.11 把静态根从 CWD 相对改成绝对路径之后，原来的
	// `exists("editor-web/index.html")` 探测与服务实际行为脱节（cwd=仓库根 ⇒ 探测 false、服务 200），
	// 那是 editor 批遗留的判据 bug，本批全量回归里以 E_EDITOR_HTTP_PAGE 暴露。
	{
		int status = 0;
		std::string body;
		std::string httpError;
		if (!HttpGet(18391, "/", status, body, httpError))
		{
			fail("E_EDITOR_HTTP", httpError);
		}
		std::string staticRoot;
		if (!ReadLoggedValue(readingsPath, "面板静态根：", &staticRoot))
		{
			fail("E_EDITOR_HTTP_PAGE",
			     "读数文件里没有「面板静态根：」行，静态页判据的期望值无法确定（服务没走 ServeStatic？）");
		}
		const bool hasIndex = std::filesystem::exists(std::filesystem::path(staticRoot) / "index.html");
		// 判据只认 ASCII 标记（"editor-web" 出现在错误页正文里）：C++ 窄字符串与 UTF-8 的编码约定不写死，
		// 中文正文只用来看，不用来比。
		const bool hasErrorMarker = body.find("editor-web") != std::string::npos;
		CA_LOG("[编辑器 测试] 静态页：status={} bytes={} index存在={} 静态根={} editor-web标记={}", status,
		       static_cast<long long>(body.size()), hasIndex ? 1 : 0, staticRoot.c_str(), hasErrorMarker ? 1 : 0);
		if (hasIndex)
		{
			if (status != 200)
			{
				fail("E_EDITOR_HTTP_PAGE", "面板资源已构建但 GET / 返回 " + std::to_string(status));
			}
		}
		else if (status != 503 || !hasErrorMarker)
		{
			fail("E_EDITOR_HTTP_PAGE", "缺面板资源时没有返回说明原因的错误页：status=" + std::to_string(status));
		}
	}

	// ---- WebSocket 会话（3.1 正向 + 3.2 负向）----
	WsClient client;
	std::string wsError;
	if (!client.Connect(18391, wsError))
	{
		fail("E_EDITOR_WS", wsError);
	}
	std::vector<std::string> events;
	auto sendCommand = [&](std::string const& json) {
		std::string error;
		if (!client.SendText(json, error))
		{
			fail("E_EDITOR_WS_SEND", error);
		}
	};
	auto waitResult = [&](int requestId, std::string& result) {
		if (!PumpUntilResult(pScriptHost, ctx, client, requestId, result, events, 10000))
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "requestId=%d 在 10 秒内没有收到 result", requestId);
			fail("E_EDITOR_WS_RESULT", detail);
		}
	};

	// 握手：welcome 带 protocolVersion=1 与对象快照。
	{
		sendCommand("{\"type\":\"hello\",\"protocolVersion\":1}");
		std::string welcome;
		const auto startedAt = std::chrono::steady_clock::now();
		for (;;)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 5000.0)
			{
				fail("E_EDITOR_WS_WELCOME", "5 秒内没有收到 welcome");
			}
			std::string message;
			std::string receiveError;
			if (client.ReceiveText(message, 100, receiveError))
			{
				welcome = message;
				break;
			}
			if (receiveError.find("超时") == std::string::npos)
			{
				fail("E_EDITOR_WS_CLOSED", "握手期间连接被关闭：" + receiveError);
			}
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
		}
		CA_LOG("[编辑器 测试] welcome：{}", welcome.c_str());
		if (welcome.find("\"type\":\"welcome\"") == std::string::npos ||
			welcome.find("\"protocolVersion\":1") == std::string::npos)
		{
			fail("E_EDITOR_WS_WELCOME", "welcome 形状不对：" + welcome);
		}
		if (welcome.find("\"objects\":[{\"id\":1") == std::string::npos)
		{
			fail("E_EDITOR_WS_OBJECTS", "welcome 的对象快照里没有编号 1：" + welcome);
		}
	}

	// ① set-title 唯一串 → C++ 侧 GetWindowName 逐字相同。
	const std::string uniqueTitle = std::string("editor-title-") + std::to_string(::GetCurrentProcessId()) + "-" +
		std::to_string(static_cast<long long>(::GetTickCount64()));
	{
		sendCommand("{\"type\":\"command\",\"requestId\":101,\"command\":\"set-title\",\"objectId\":1,"
		            "\"args\":{\"title\":\"" + uniqueTitle + "\"}}");
		std::string result;
		waitResult(101, result);
		if (!JsonHas(result, "\"ok\":true"))
		{
			fail("E_EDITOR_SET_TITLE", "set-title 结果不是 ok：" + result);
		}
		const std::string readBack = ReadWindowTitle(targetWindow);
		if (readBack != uniqueTitle)
		{
			fail("E_EDITOR_TITLE_READBACK", "C++ 读回标题与请求不一致：读回=\"" + readBack + "\" 请求=\"" +
				uniqueTitle + "\"");
		}
		bool sawChanged = false;
		for (std::string const& event : events)
		{
			if (JsonIsEvent(event, "object-changed") && event.find("\"title\"") != std::string::npos)
			{
				sawChanged = true;
			}
		}
		events.clear();
		if (!sawChanged)
		{
			fail("E_EDITOR_EVENT_CHANGED", "set-title 成功但没有收到 object-changed(title) 事件");
		}
		CA_LOG("[编辑器 测试] ① set-title 往返：唯一串 = \"{}\"（C++ 读回逐字相同）", uniqueTitle.c_str());
	}

	// M7（工件修订）计数器正控：先证明"真实命令会让 cmdCalls 增长"，③④ 的"增量 0"才有对照。
	{
		pumpFrames(1);
		if (!ReadEditorReadings(readingsPath, &readings))
		{
			fail("E_EDITOR_COUNTER", "set-title 之后没有读数行");
		}
		if (readings.I64("cmdRequest") != 101 || readings.I64("cmdCalls") < 2)
		{
			fail("E_EDITOR_COUNTER", "计数器正控失败：cmdRequest=" + readings.Get("cmdRequest") + " cmdCalls=" +
				readings.Get("cmdCalls") + "（set-title 至少应有 SetWindowName + 读回两次原生调用）");
		}
		CA_LOG("[编辑器 测试] M7 计数器正控：set-title 期间 cmdCalls={}（>0，后续零增量断言有对照）",
		       readings.Get("cmdCalls").c_str());
	}

	// ⑦ 撤销：标题回到原值；再撤销 → E_UNDO_EMPTY。
	{
		sendCommand("{\"type\":\"command\",\"requestId\":102,\"command\":\"undo\",\"objectId\":1}");
		std::string result;
		waitResult(102, result);
		if (!JsonHas(result, "\"ok\":true"))
		{
			fail("E_EDITOR_UNDO", "undo 标题结果不是 ok：" + result);
		}
		const std::string afterUndo = ReadWindowTitle(targetWindow);
		if (afterUndo != originalTitle)
		{
			fail("E_EDITOR_UNDO", "undo 之后标题没有回到原值：读回=\"" + afterUndo + "\"");
		}
		sendCommand("{\"type\":\"command\",\"requestId\":103,\"command\":\"undo\",\"objectId\":1}");
		waitResult(103, result);
		if (!JsonHas(result, "\"ok\":false") || JsonErrorCode(result) != "E_UNDO_EMPTY")
		{
			fail("E_EDITOR_UNDO_EMPTY", "空槽 undo 不是 E_UNDO_EMPTY：" + result);
		}
		CA_LOG("[编辑器 测试] ⑦ 撤销：标题恢复原值，再撤销 → E_UNDO_EMPTY");
	}

	// ② set-size 合法宽高 → C++ 侧 GetWindowSize 相等；⑪ 改尺寸后捕获目标按新视口重建且中心仍红。
	{
		sendCommand("{\"type\":\"command\",\"requestId\":104,\"command\":\"set-size\",\"objectId\":1,"
		            "\"args\":{\"width\":900,\"height\":560}}");
		std::string result;
		waitResult(104, result);
		if (!JsonHas(result, "\"ok\":true"))
		{
			fail("E_EDITOR_SET_SIZE", "set-size 结果不是 ok：" + result);
		}
		int width = 0;
		int height = 0;
		targetWindow->GetWindowSize(width, height);
		if (width != 900 || height != 560)
		{
			char detail[128] = {};
			std::snprintf(detail, sizeof(detail), "C++ 读回尺寸 %dx%d ≠ 请求 900x560", width, height);
			fail("E_EDITOR_SIZE_READBACK", detail);
		}
		pumpFrames(3);
		if (!ReadEditorReadings(readingsPath, &readings))
		{
			fail("E_EDITOR_READINGS", "set-size 之后没有读数行");
		}
		// 三分区：set-size 到 900x560 之后视口 = (900-320) x (560-240) = 580x320，捕获目标随之重建。
		// 期望值写死（580x320），不从被测读数自取 —— 只靠中心像素对高度不敏感，必须有这条显式断言。
		if (readings.Get("capture") != "580x320")
		{
			fail("E_EDITOR_CAPTURE_SIZE", "改尺寸后捕获尺寸不是新视口 580x320：" + readings.Get("capture"));
		}
		std::string pixelDetail;
		const bool red = ReadCaptureCenterRed(ctx, readings, pixelDetail);
		CA_LOG("[编辑器 像素] 改尺寸后：{}（exec={}）", pixelDetail.c_str(), readings.Get("exec").c_str());
		if (!red)
		{
			fail("E_EDITOR_RESIZE_PIXEL", "改尺寸后离屏捕获中心不是三角形红：" + pixelDetail);
		}
		CA_LOG("[编辑器 测试] ②⑪ set-size 往返 + 捕获重建：读回 900x560、capture={}、中心红",
		       readings.Get("capture").c_str());
	}

	// ⑤ 线程边界：命令发出后、下一次 Tick drain 之前，C++ 侧标题必须不变（网络线程不许直接动引擎）。
	{
		const std::string laterTitle = uniqueTitle + "-after-tick";
		const std::string titleBefore = ReadWindowTitle(targetWindow);
		sendCommand("{\"type\":\"command\",\"requestId\":105,\"command\":\"set-title\",\"objectId\":1,"
		            "\"args\":{\"title\":\"" + laterTitle + "\"}}");
		// 只泵引擎消息、**不调 Tick**：监听线程有时间收包入队，但主线程没有 drain —— 标题必须不动。
		bool changedTooEarly = false;
		const auto startedAt = std::chrono::steady_clock::now();
		while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count() <
			800.0)
		{
			ctx.pWindowSystem->UpdateSystem();
			if (ReadWindowTitle(targetWindow) != titleBefore)
			{
				changedTooEarly = true;
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		if (changedTooEarly)
		{
			fail("E_EDITOR_THREAD_BOUNDARY",
			     "命令在 Tick 之前就改了引擎状态：网络路径直接调用了引擎（D1 边界被破坏）");
		}
		std::string result;
		waitResult(105, result);
		if (!JsonHas(result, "\"ok\":true"))
		{
			fail("E_EDITOR_THREAD_BOUNDARY", "drain 之后 set-title 没有成功：" + result);
		}
		if (ReadWindowTitle(targetWindow) != laterTitle)
		{
			fail("E_EDITOR_THREAD_BOUNDARY", "drain 之后标题没有变成新值");
		}
		CA_LOG("[编辑器 测试] ⑤ 线程边界：800ms 不 Tick 期间标题不变；Tick 之后变为 \"{}\"", laterTitle.c_str());
	}

	// ⑧ 协议版本不符：独立连接 hello=999 → E_PROTOCOL_VERSION 且连接被关闭。
	{
		WsClient badVersion;
		std::string error;
		if (!badVersion.Connect(18391, error))
		{
			fail("E_EDITOR_WS_VERSION", error);
		}
		if (!badVersion.SendText("{\"type\":\"hello\",\"protocolVersion\":999}", error))
		{
			fail("E_EDITOR_WS_VERSION", error);
		}
		std::string message;
		if (!badVersion.ReceiveText(message, 5000, error))
		{
			fail("E_EDITOR_WS_VERSION", "没有收到版本拒绝结果：" + error);
		}
		if (!JsonHas(message, "\"ok\":false") || JsonErrorCode(message) != "E_PROTOCOL_VERSION")
		{
			fail("E_EDITOR_WS_VERSION", "版本拒绝不是 E_PROTOCOL_VERSION：" + message);
		}
		std::string afterClose;
		std::string closeError;
		const bool gotMore = badVersion.ReceiveText(afterClose, 3000, closeError);
		if (gotMore)
		{
			fail("E_EDITOR_WS_VERSION", "版本拒绝之后连接没有关闭，还收到：" + afterClose);
		}
		CA_LOG("[编辑器 测试] ⑧ 协议版本 999 → E_PROTOCOL_VERSION，连接已关闭（{}）", closeError.c_str());
	}

	// ③ 未知编号：E_UNKNOWN_OBJECT；状态不变；最近一条命令的原生调用数 0。
	{
		const std::string titleBefore = ReadWindowTitle(targetWindow);
		sendCommand("{\"type\":\"command\",\"requestId\":106,\"command\":\"set-title\",\"objectId\":9999,"
		            "\"args\":{\"title\":\"should-not-apply\"}}");
		std::string result;
		waitResult(106, result);
		if (!JsonHas(result, "\"ok\":false") || JsonErrorCode(result) != "E_UNKNOWN_OBJECT")
		{
			fail("E_EDITOR_UNKNOWN_OBJECT", "未知编号结果不是 E_UNKNOWN_OBJECT：" + result);
		}
		if (ReadWindowTitle(targetWindow) != titleBefore)
		{
			fail("E_EDITOR_UNKNOWN_OBJECT", "未知编号的命令动了目标窗口状态");
		}
		pumpFrames(1);
		ReadEditorReadings(readingsPath, &readings);
		if (readings.I64("cmdRequest") != 106 || readings.I64("cmdCalls") != 0)
		{
			fail("E_EDITOR_UNKNOWN_CALLS", "未知编号命令的原生调用读数不是 0：" + readings.Get("cmdCalls"));
		}
		CA_LOG("[编辑器 测试] ③ 未知编号 9999 → E_UNKNOWN_OBJECT，cmdCalls={}", readings.Get("cmdCalls").c_str());
	}

	// 形状错（E_BAD_MESSAGE，两个变体）与非法参数（E_INVALID_ARG）：都不进引擎队列、原生调用 0。
	{
		// 缺 requestId：requestId 回填 0（PROTOCOL.md 第 3 节约定）。
		sendCommand("{\"type\":\"command\",\"command\":\"get-object\",\"objectId\":1}");
		std::string message;
		bool gotBadMessage = false;
		const auto startedAt = std::chrono::steady_clock::now();
		while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count() <
			10000.0)
		{
			std::string receiveError;
			if (client.ReceiveText(message, 100, receiveError))
			{
				if (JsonIsResult(message))
				{
					gotBadMessage = JsonErrorCode(message) == "E_BAD_MESSAGE";
					break;
				}
				events.push_back(message);
				continue;
			}
			if (receiveError.find("超时") == std::string::npos)
			{
				fail("E_EDITOR_BAD_MESSAGE", "连接被关闭：" + receiveError);
			}
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
		}
		if (!gotBadMessage)
		{
			fail("E_EDITOR_BAD_MESSAGE", "缺 requestId 的消息没有被 E_BAD_MESSAGE 拒绝：" + message);
		}

		sendCommand("{\"type\":\"command\",\"requestId\":107,\"command\":\"explode\",\"objectId\":1}");
		std::string result;
		waitResult(107, result);
		if (JsonErrorCode(result) != "E_BAD_MESSAGE")
		{
			fail("E_EDITOR_BAD_MESSAGE", "未知 command 没有被 E_BAD_MESSAGE 拒绝：" + result);
		}

		sendCommand(R"({"type":"command","requestId":1120,"command":"scene-asset-action","args":{"action":"open","path":"Level.scene"}})");
		waitResult(1120, result);
		if (JsonErrorCode(result) != "E_SCENE_EDIT") fail("E_EDITOR_BROWSE_ONLY", result);

		sendCommand("{\"type\":\"command\",\"requestId\":108,\"command\":\"set-size\",\"objectId\":1,"
		            "\"args\":{\"width\":0,\"height\":560}}");
		waitResult(108, result);
		if (JsonErrorCode(result) != "E_INVALID_ARG")
		{
			fail("E_EDITOR_INVALID_ARG", "width=0 没有被 E_INVALID_ARG 拒绝：" + result);
		}
		pumpFrames(1);
		ReadEditorReadings(readingsPath, &readings);
		if (readings.I64("cmdCalls") != 0)
		{
			fail("E_EDITOR_INVALID_ARG", "非法参数命令的原生调用读数不是 0：" + readings.Get("cmdCalls"));
		}
		// B2（工件修订）：宽度必须大于面板宽（默认 320）—— width=320 也必须 E_INVALID_ARG，
		// 否则左侧视口宽会被压成 0。
		sendCommand("{\"type\":\"command\",\"requestId\":110,\"command\":\"set-size\",\"objectId\":1,"
		            "\"args\":{\"width\":320,\"height\":560}}");
		waitResult(110, result);
		if (JsonErrorCode(result) != "E_INVALID_ARG")
		{
			fail("E_EDITOR_INVALID_ARG", "width=面板宽(320) 没有被 E_INVALID_ARG 拒绝：" + result);
		}
		// D9（三分区）：高度必须大于 dock 高（默认 240）—— height=240 也必须 E_INVALID_ARG，
		// 否则视口高 = 高 − dock 高 = 0（场景视口没有渲染区）。这条判据随三分区引入。
		sendCommand("{\"type\":\"command\",\"requestId\":111,\"command\":\"set-size\",\"objectId\":1,"
		            "\"args\":{\"width\":900,\"height\":240}}");
		waitResult(111, result);
		if (JsonErrorCode(result) != "E_INVALID_ARG")
		{
			fail("E_EDITOR_INVALID_ARG", "height=dock高(240) 没有被 E_INVALID_ARG 拒绝：" + result);
		}
		CA_LOG("[编辑器 测试] 形状错（E_BAD_MESSAGE×2）/ 非法参数（E_INVALID_ARG，含 width=0、width=面板宽、"
		       "height=dock高）均零原生调用");
	}

	// 正控（工件修订 M6b 的呈现层诊断）：用**原生 C++ 路径**（与 TestSimpleTriangle 相同）直接建图、
	// 画绿底红三角并 Present 到一个新窗口，再用 WGC（窗口 + 显示器）抓窗口中心。
	// 若红 ⇒ 引擎呈现正常，问题在编辑器图/糖层（窗口 pass 没画窗口附件或 Present 目标不符）；
	// 若也白 ⇒ 本环境窗口呈现层本身有问题。
	if (DesktopSessionAvailable())
	{
		auto controlWindowWeak = ctx.pWindowSystem->NewWindow(320, 240, "Editor Capture Control");
		auto controlWindow = controlWindowWeak.lock();
		if (controlWindow)
		{
			auto controlHandle = ctx.pGPUBackend->GetWindowHandle(controlWindow);
			struct ControlVertex
			{
				std::array<float, 3> pos;
				std::array<float, 3> color;
			};
			cacore::HashObj<VertexInputsDescriptor> controlDescriptors = VertexInputsDescriptor::Create(
				sizeof(ControlVertex),
				{
					VertexAttribute::Create(offsetof(ControlVertex, pos), VertexInputFormat::eR32G32B32_SFloat,
						CANAME("POSITION")),
					VertexAttribute::Create(offsetof(ControlVertex, color), VertexInputFormat::eR32G32B32_SFloat,
						CANAME("COLOR")),
				},
				false);
			std::vector<ControlVertex> controlVertices = {
				{ { -0.25f, -0.25f, 0.25f }, { 1.0f, 0.0f, 0.0f } },
				{ { 0.25f, -0.25f, 0.25f }, { 1.0f, 0.0f, 0.0f } },
				{ { 0.0f, 0.5f, 0.5f }, { 1.0f, 0.0f, 0.0f } },
			};
			ImageHandle controlBackbuffer(controlHandle);
			BufferHandle controlBuffer(CANAME("EditorControlVertices"));
			castl::shared_ptr<GPUGraph> controlGraph = castl::make_shared<GPUGraph>();
			controlGraph->Present(controlBackbuffer)
				.AllocBuffer(controlBuffer,
					GPUBufferDescriptor::Create(controlVertices.size(), sizeof(ControlVertex)))
				.ScheduleData(controlBuffer, controlVertices.data(),
					controlVertices.size() * sizeof(ControlVertex))
				.Rast(RenderPass::New(controlBackbuffer,
						AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0.5f, 0, 1)))
						.SetShaderInfo({ CAPATH("Shaders/Test/TestSimpleTriangle") })
						.Batch(DrawCallBatch::New()
							.VertexStream(CANAME("EditorControlVertices"), controlDescriptors)
							.DrawCall(DrawCall::New()
								.SetVertexBuffer(CANAME("EditorControlVertices"), controlBuffer)
								.Draw(controlVertices.size()))));
			for (int frame = 0; frame < 20; ++frame)
			{
				ctx.pWindowSystem->UpdateSystem();
				auto scheduler = ctx.pThreadManager->NewScheduler();
				ctx.pGPUBackend->ExecuteGraph(scheduler.get(), controlGraph);
			}
			ctx.pGPUBackend->WaitIdle();
			// 正控的呈现证明：登记窗口 backbuffer 呈现前捕获 → 再跑两帧（含 Present）→ 读中心精确红。
			// 这条验证"引擎的 C++ 原生呈现路径把三角形写进了窗口交换链表面"，不依赖屏幕合成。
			auto controlWindowHandle = ctx.pGPUBackend->GetWindowHandle(controlWindow);
			if (!controlWindowHandle)
			{
				fail("E_EDITOR_CONTROL_PIXEL", "正控窗口 GetWindowHandle 返回空");
			}
			auto const& controlDesc = controlWindowHandle->GetBackbufferDescriptor();
			const uint64_t controlBytes = GetImageByteSize(controlDesc.width, controlDesc.height, controlDesc.format);
			if (controlBytes == 0)
			{
				fail("E_EDITOR_CONTROL_PIXEL", "正控窗口 backbuffer 格式不支持紧凑回读");
			}
			std::vector<uint8_t> controlPixels(static_cast<size_t>(controlBytes), 0);
			auto controlToken = ctx.pGPUBackend->Readback(ImageHandle(controlWindowHandle), controlPixels);
			if (!controlToken)
			{
				fail("E_EDITOR_CONTROL_PIXEL", "正控窗口 Readback(backbuffer) 被拒绝（能力/格式/重复请求）");
			}
			for (int frame = 0; frame < 2; ++frame)
			{
				ctx.pWindowSystem->UpdateSystem();
				auto scheduler = ctx.pThreadManager->NewScheduler();
				ctx.pGPUBackend->ExecuteGraph(scheduler.get(), controlGraph);
			}
			ctx.pGPUBackend->WaitIdle();
			controlToken->Wait();
			if (!controlToken->IsReady())
			{
				fail("E_EDITOR_CONTROL_PIXEL", "正控窗口 backbuffer 捕获未完成（token 未 ready）");
			}
			bool controlRed = false;
			unsigned char controlBytes4[4] = { 0, 0, 0, 0 };
			const bool controlBgra = controlDesc.format == ETextureFormat::E_B8G8R8A8_UNORM;
			if (controlDesc.width > 0 && controlDesc.height > 0)
			{
				const size_t centerIndex =
					(static_cast<size_t>(controlDesc.height / 2) * controlDesc.width + controlDesc.width / 2) * 4u;
				controlBytes4[0] = controlPixels[centerIndex];
				controlBytes4[1] = controlPixels[centerIndex + 1];
				controlBytes4[2] = controlPixels[centerIndex + 2];
				controlBytes4[3] = controlPixels[centerIndex + 3];
				const unsigned char red = controlBgra ? controlBytes4[2] : controlBytes4[0];
				const unsigned char green = controlBytes4[1];
				const unsigned char blue = controlBgra ? controlBytes4[0] : controlBytes4[2];
				controlRed = red == 255 && green == 0 && blue == 0 && controlBytes4[3] == 255;
			}
			CA_LOG("[编辑器 测试] 正控（原生 C++ 渲染窗口）：backbuffer {}x{} format={} 中心字节=({},{},{},{}) "
			       "色序={} 红={}",
			       controlDesc.width, controlDesc.height, static_cast<int>(controlDesc.format), controlBytes4[0],
			       controlBytes4[1], controlBytes4[2], controlBytes4[3], controlBgra ? "BGRA" : "RGBA",
			       controlRed ? 1 : 0);
			if (!controlRed)
			{
				fail("E_EDITOR_CONTROL_PIXEL", "原生 C++ 呈现正控失败：窗口交换链中心不是精确三角形红");
			}
			controlWindow->CloseWindow();
			controlWindow.reset();
			ctx.pWindowSystem->UpdateSystem();
		}
	}

	// ⑩ 展示证明（工件修订方向）：读回窗口**真实 swapchain backbuffer** 中心像素。捕获发生在
	// Present 之前（PresentWindows 钩子），证明渲染后端把三角形写进了窗口交换链表面；不依赖屏幕
	// 合成/虚拟显示，headless 也可跑。判据：精确 (255,0,0,255)（按 backbuffer 格式判色序）。
	{
		if (!ReadEditorReadings(readingsPath, &readings))
		{
			fail("E_EDITOR_READINGS", "backbuffer 读回前没有读数行");
		}
		// 用编辑器图里的**窗口 backbuffer 附件**（不是裸 IWindow*）：与 C# 侧同一个 WindowHandle，
		// 也避免 GetWindowHandle 的 shared_ptr 参数要求（裸指针不能新建拥有型 shared_ptr）。
		ProbeNativeObjects backbufferObjects = ResolveProbeObjects(readings);
		if (backbufferObjects.graph == nullptr || !backbufferObjects.windowImage.IsValid())
		{
			fail("E_EDITOR_BACKBUFFER", "读数行 graphSelf 解析失败或图里没有窗口 backbuffer 附件");
		}
		auto windowHandle = backbufferObjects.windowImage.GetWindowHandle();
		if (!windowHandle)
		{
			fail("E_EDITOR_BACKBUFFER", "窗口 backbuffer 附件里没有 WindowHandle");
		}
		auto const& backbufferDesc = windowHandle->GetBackbufferDescriptor();
		const uint64_t backbufferBytes =
			GetImageByteSize(backbufferDesc.width, backbufferDesc.height, backbufferDesc.format);
		if (backbufferBytes == 0 || backbufferDesc.width == 0 || backbufferDesc.height == 0)
		{
			fail("E_EDITOR_BACKBUFFER", "窗口 backbuffer 描述非法/格式不支持紧凑回读");
		}
		// 采样点 = **左侧视口区域中心**（不是整张 backbuffer 中心：右侧 320px 是面板条），按
		// backbuffer 尺寸 / 读数 client 尺寸换算（两者应相等，缩放时也不抓偏）。
		int bbClientWidth = 0;
		int bbClientHeight = 0;
		Rect4 bbViewport;
		if (!ParseSize(readings.Get("client"), bbClientWidth, bbClientHeight) ||
			!ParseRect(readings.Get("viewport"), bbViewport) || bbClientWidth <= 0 || bbClientHeight <= 0)
		{
			fail("E_EDITOR_BACKBUFFER", "读数行缺少合法 client/viewport");
		}
		const double bbScaleX = static_cast<double>(backbufferDesc.width) / bbClientWidth;
		const double bbScaleY = static_cast<double>(backbufferDesc.height) / bbClientHeight;
		const uint32_t sampleX = static_cast<uint32_t>((bbViewport.x + bbViewport.w / 2) * bbScaleX);
		const uint32_t sampleY = static_cast<uint32_t>((bbViewport.y + bbViewport.h / 2) * bbScaleY);
		if (sampleX >= backbufferDesc.width || sampleY >= backbufferDesc.height)
		{
			fail("E_EDITOR_BACKBUFFER", "视口中心换算后超出 backbuffer 范围");
		}
		std::vector<uint8_t> backbufferPixels(static_cast<size_t>(backbufferBytes), 0);
		auto backbufferToken = ctx.pGPUBackend->Readback(backbufferObjects.windowImage, backbufferPixels);
		if (!backbufferToken)
		{
			fail("E_EDITOR_BACKBUFFER",
			     "Readback(窗口 backbuffer) 被拒绝（surface 无 TRANSFER_SRC / 格式不支持 / 已有未完成请求）");
		}
		// 跑两帧：编辑器在 Tick 内 SubmitGraph（含 Present）；捕获在 Present 之前完成。
		pumpFrames(2);
		backbufferToken->Wait();
		if (!backbufferToken->IsReady())
		{
			fail("E_EDITOR_BACKBUFFER", "窗口 backbuffer 捕获未完成（token 未 ready）");
		}
		const size_t centerIndex =
			(static_cast<size_t>(sampleY) * backbufferDesc.width + sampleX) * 4u;
		const unsigned char bytes4[4] = { backbufferPixels[centerIndex], backbufferPixels[centerIndex + 1],
			                             backbufferPixels[centerIndex + 2], backbufferPixels[centerIndex + 3] };
		const bool bgra = backbufferDesc.format == ETextureFormat::E_B8G8R8A8_UNORM;
		const unsigned char red = bgra ? bytes4[2] : bytes4[0];
		const unsigned char green = bytes4[1];
		const unsigned char blue = bgra ? bytes4[0] : bytes4[2];
		const bool backbufferRed = red == 255 && green == 0 && blue == 0 && bytes4[3] == 255;
		CA_LOG("[编辑器 像素] 展示证明（窗口 backbuffer 回读）：{}x{} format={} 视口中心=({},{}) 中心字节="
		       "({},{},{},{}) 色序={} 红={}",
		       backbufferDesc.width, backbufferDesc.height, static_cast<int>(backbufferDesc.format), sampleX, sampleY,
		       bytes4[0], bytes4[1], bytes4[2], bytes4[3], bgra ? "BGRA" : "RGBA", backbufferRed ? 1 : 0);
		if (!backbufferRed)
		{
			fail("E_EDITOR_BACKBUFFER_PIXEL", "窗口交换链 backbuffer 中心不是精确三角形红");
		}
		CA_LOG("[编辑器 测试] ⑩ 展示证明通过：窗口真实交换链 backbuffer 中心精确红（Present 前捕获，"
		       "不依赖屏幕合成）");
        for (auto action : {"partial", "skip"})
        {
            SetEnvironmentVariableA("CASCADED_VIEWPORT_ACTION", action);
            auto checkFrame = ctx.pGPUBackend->Readback(backbufferObjects.windowImage, backbufferPixels);
            if (!checkFrame) fail("E_VIEWPORT_READBACK", action);
            pumpFrames(2);
            checkFrame->Wait();
            if (backbufferPixels[centerIndex] != 0 || backbufferPixels[centerIndex+1] != 0 ||
                backbufferPixels[centerIndex+2] != 0 || backbufferPixels[centerIndex+3] != 255)
                fail("E_VIEWPORT_PRESENT", action);
        }
        SetEnvironmentVariableA("CASCADED_VIEWPORT_ACTION", nullptr);
        pumpFrames(2);
	}

	// 可选诊断（默认关）：屏幕捕获（WGC 窗口/显示器、BitBlt、DXGI）。本机虚拟显示适配器抓不到
	// Vulkan 呈现内容（实测原生 C++ 正控也是白），所以默认不跑、不作断言；`CASCADED_EDITOR_DISPLAY_PROOF=1`
	// 时才执行并只打印读数。
	if (displayProofMode)
	{
		// 可见窗口模式：先保持渲染 120 帧（≈2 秒）让 DWM 真正合成上屏，再做多通道捕获。
		for (int frame = 0; frame < 120; ++frame)
		{
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			std::this_thread::sleep_for(std::chrono::milliseconds(16));
		}
		void* proofHandle = targetWindow->GetNativeWindowHandle();
		HWND proofWindow = proofHandle == nullptr ? nullptr : *static_cast<HWND*>(proofHandle);
		CA_LOG("[编辑器 测试] ⑩ 可见窗口模式：IsWindowVisible={} IsIconic={} 前台={} dpi={}",
		       proofWindow != nullptr && ::IsWindowVisible(proofWindow) ? 1 : 0,
		       proofWindow != nullptr && ::IsIconic(proofWindow) ? 1 : 0,
		       proofWindow != nullptr && ::GetForegroundWindow() == proofWindow ? 1 : 0,
		       proofWindow != nullptr ? WindowDpi(proofWindow) : 0u);
		if (!ReadEditorReadings(readingsPath, &readings))
		{
			fail("E_EDITOR_READINGS", "屏幕捕获前没有读数行");
		}
		if (!ParseRect(readings.Get("viewport"), viewportRect))
		{
			fail("E_EDITOR_SCREEN_PIXEL", "读数行没有合法 viewport");
		}
		// 用**最新读数**的客户区尺寸（② set-size 之后已是 900x560，不是启动时的 1280x720）。
		int currentClientWidth = 0;
		int currentClientHeight = 0;
		if (!ParseSize(readings.Get("client"), currentClientWidth, currentClientHeight) ||
			currentClientWidth <= 0 || currentClientHeight <= 0)
		{
			fail("E_EDITOR_SCREEN_PIXEL", "读数行没有合法 client 尺寸");
		}
		if (!DesktopSessionAvailable())
		{
			CA_LOG("[编辑器 测试] ⑩ 展示证明：跳过 —— 当前没有可用的 desktop 会话（OpenInputDesktop 失败）；"
			       "渲染证明（离屏捕获中心红）已通过，不静默当通过");
		}
		else
		{
			void* handlePointer = targetWindow->GetNativeWindowHandle();
			HWND hwnd = handlePointer == nullptr ? nullptr : *static_cast<HWND*>(handlePointer);
			if (hwnd == nullptr)
			{
				fail("E_EDITOR_SCREEN_PIXEL", "目标窗口 HWND 为空");
			}
			// 诊断读数：客户区 / 窗口矩形 / 客户区屏幕原点 / DPI / 最小化 / 前台。DPI 缩放时"读数里的
			// 客户区尺寸"（GLFW 窗口尺寸）与 GetClientRect 可能不同，换算比例原样打出来。
			RECT clientRect{};
			::GetClientRect(hwnd, &clientRect);
			RECT windowRect{};
			::GetWindowRect(hwnd, &windowRect);
			POINT clientOrigin{ 0, 0 };
			::ClientToScreen(hwnd, &clientOrigin);
			const int actualClientWidth = clientRect.right - clientRect.left;
			const int actualClientHeight = clientRect.bottom - clientRect.top;
			CA_LOG("[编辑器 测试] ⑩ 诊断：GetClientRect={}x{} windowRect=({},{},{},{}) clientOrigin=({},{}) "
			       "dpi={} iconic={} foreground={} 读数client={}x{} viewport=({},{},{},{})",
			       actualClientWidth, actualClientHeight, windowRect.left, windowRect.top, windowRect.right,
			       windowRect.bottom, clientOrigin.x, clientOrigin.y, WindowDpi(hwnd), ::IsIconic(hwnd) ? 1 : 0,
			       ::GetForegroundWindow() == hwnd ? 1 : 0, currentClientWidth, currentClientHeight, viewportRect.x,
			       viewportRect.y, viewportRect.w, viewportRect.h);
			if (::IsIconic(hwnd))
			{
				::ShowWindow(hwnd, SW_RESTORE);
				::Sleep(300);
			}
			::ShowWindow(hwnd, SW_SHOW);
			::SetForegroundWindow(hwnd);
			::BringWindowToTop(hwnd);
			::SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			OtherWindowHider otherWindows;
			otherWindows.HideAllExcept(hwnd);
			const double scaleX = (currentClientWidth > 0 && actualClientWidth > 0)
				? static_cast<double>(actualClientWidth) / currentClientWidth
				: 1.0;
			const double scaleY = (currentClientHeight > 0 && actualClientHeight > 0)
				? static_cast<double>(actualClientHeight) / currentClientHeight
				: 1.0;
			bool captured = false;
			unsigned char pixel[4] = { 0, 0, 0, 0 };
			std::string captureMethod = "none";
			std::string captureError;

			// 通道 0（主）：Windows.Graphics.Capture —— 按窗口抓内容，不受 flip 呈现 / 桌面变化影响。
			{
				const int wgcClientX = viewportRect.x + viewportRect.w / 2;
				const int wgcClientY = viewportRect.y + viewportRect.h / 2;
				unsigned char wgcPixel[4] = { 0, 0, 0, 0 };
				std::string wgcError;
				if (CaptureWindowPixelWgc(hwnd, wgcClientX, wgcClientY, currentClientWidth, currentClientHeight,
				                          wgcPixel, wgcError))
				{
					CA_LOG("[编辑器 测试] ⑩ WGC 窗口捕获：client=({},{}) 像素=({},{},{},{})", wgcClientX, wgcClientY,
					       wgcPixel[0], wgcPixel[1], wgcPixel[2], wgcPixel[3]);
					captured = wgcPixel[0] == 255 && wgcPixel[1] == 0 && wgcPixel[2] == 0 && wgcPixel[3] == 255;
					if (captured)
					{
						captureMethod = "windows-graphics-capture";
						CA_LOG("[编辑器 测试] ⑩ 展示证明（Windows.Graphics.Capture）：视口区域中心 = "
						       "({},{},{},{})",
						       wgcPixel[0], wgcPixel[1], wgcPixel[2], wgcPixel[3]);
					}
				}
				else
				{
					CA_LOG("[编辑器 测试] ⑩ WGC 窗口捕获失败：{}", wgcError.c_str());
				}
			}
			// 通道 0b：WGC **显示器**捕获 —— DWM 合成后的真实屏幕内容（independent-flip 也包含），
			// 窗口捕获若因 flip 拿不到内容时走这条；采样点用屏幕坐标，内部换算到显示器本地坐标。
			if (!captured)
			{
				HMONITOR monitor = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
				POINT wgcOrigin{ 0, 0 };
				if (monitor != nullptr && ::ClientToScreen(hwnd, &wgcOrigin))
				{
					const int monitorX =
						wgcOrigin.x + static_cast<int>((viewportRect.x + viewportRect.w / 2) * scaleX);
					const int monitorY =
						wgcOrigin.y + static_cast<int>((viewportRect.y + viewportRect.h / 2) * scaleY);
					unsigned char monitorPixel[4] = { 0, 0, 0, 0 };
					std::string monitorError;
					if (CaptureMonitorPixelWgc(monitor, monitorX, monitorY, monitorPixel, monitorError))
					{
						CA_LOG("[编辑器 测试] ⑩ WGC 显示器捕获：screen=({},{}) 像素=({},{},{},{})", monitorX,
						       monitorY, monitorPixel[0], monitorPixel[1], monitorPixel[2], monitorPixel[3]);
						captured = monitorPixel[0] == 255 && monitorPixel[1] == 0 && monitorPixel[2] == 0 && monitorPixel[3] == 255;
						if (captured)
						{
							captureMethod = "wgc-monitor";
							CA_LOG("[编辑器 测试] ⑩ 展示证明（WGC 显示器捕获）：视口区域中心 = ({},{},{},{})",
							       monitorPixel[0], monitorPixel[1], monitorPixel[2], monitorPixel[3]);
						}
					}
					else
					{
						CA_LOG("[编辑器 测试] ⑩ WGC 显示器捕获失败：{}", monitorError.c_str());
					}
				}
			}
			// 通道 1（诊断/备选）：屏幕 DC BitBlt —— flip 呈现下可能只抓到窗口背景（白）。
			for (int attempt = 0; attempt < 15 && !captured; ++attempt)
			{
				::Sleep(150);
				ctx.pWindowSystem->UpdateSystem();
				POINT origin{ 0, 0 };
				if (!::ClientToScreen(hwnd, &origin))
				{
					captureError = "ClientToScreen 失败";
					break;
				}
				// 每次尝试都打一组采样点（客户区坐标 + 换算后的屏幕坐标 + 抓到的像素）：一次就能看出是
				// "抓错区域"（采到面板白/背景绿）还是"渲染没上屏"（全白/全黑）。
				struct SamplePoint
				{
					char const* name;
					int clientX;
					int clientY;
				};
				const SamplePoint samples[] = {
					{ "viewport_center", viewportRect.x + viewportRect.w / 2, viewportRect.y + viewportRect.h / 2 },
					{ "viewport_quarter", viewportRect.x + viewportRect.w / 4, viewportRect.y + viewportRect.h / 2 },
					{ "viewport_3quarter", viewportRect.x + viewportRect.w * 3 / 4,
					  viewportRect.y + viewportRect.h / 2 },
					{ "client_center", currentClientWidth / 2, currentClientHeight / 2 },
				};
				for (SamplePoint const& sample : samples)
				{
					const int sampleX = origin.x + static_cast<int>(sample.clientX * scaleX);
					const int sampleY = origin.y + static_cast<int>(sample.clientY * scaleY);
					unsigned char samplePixel[4] = { 0, 0, 0, 0 };
					std::string sampleError;
					if (CaptureScreenPixel(sampleX, sampleY, samplePixel, sampleError))
					{
						CA_LOG("[编辑器 测试] ⑩ 采样 {}：client=({},{}) screen=({},{}) 像素=({},{},{},{})",
						       sample.name, sample.clientX, sample.clientY, sampleX, sampleY, samplePixel[0],
						       samplePixel[1], samplePixel[2], samplePixel[3]);
					}
					else
					{
						CA_LOG("[编辑器 测试] ⑩ 采样 {}：屏幕捕获失败：{}", sample.name, sampleError.c_str());
					}
				}
				const int centerX = origin.x + static_cast<int>((viewportRect.x + viewportRect.w / 2) * scaleX);
				const int centerY = origin.y + static_cast<int>((viewportRect.y + viewportRect.h / 2) * scaleY);
				if (CaptureScreenPixel(centerX, centerY, pixel, captureError))
				{
					captured = pixel[0] == 255 && pixel[1] == 0 && pixel[2] == 0 && pixel[3] == 255;
					if (captured)
					{
						captureMethod = "screen-dc-bitblt";
						CA_LOG("[编辑器 测试] ⑩ 展示证明：视口区域中心屏幕像素 = ({},{},{},{})（第 {} 次尝试，"
						       "screen=({},{}) scale={:.3f}x{:.3f}）",
						       pixel[0], pixel[1], pixel[2], pixel[3], attempt + 1, centerX, centerY, scaleX,
						       scaleY);
						break;
					}
				}
			}
			// BitBlt 抓不到时换 DXGI Desktop Duplication（DWM 真实合成输出，含 independent-flip 交换链）。
			// 判据仍是"视口中心是三角形红"；两条通道任一通过即成立，日志记录实际用哪条。
			//
			// 桌面复制只在**桌面内容变化**时递帧：静态桌面（甚至抖动窗口）下 AcquireNextFrame 会一直
			// WAIT_TIMEOUT。这里在抓帧期间维持一个 64×64 的 GDI 刺激窗口（右下角，交替刷红/蓝），
			// 保证同一个 duplication 会话内持续有新帧可抓；采样点坐标不变（目标窗口不动）。
			unsigned char dxgiPixel[4] = { 0, 0, 0, 0 };
			std::string dxgiError;
			if (!captured)
			{
				RECT workArea{};
				::SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
				HWND stimulusWindow = CreateCaptureStimulusWindow(64);
				if (stimulusWindow != nullptr)
				{
					::SetWindowPos(stimulusWindow, HWND_TOPMOST, workArea.right - 80, workArea.bottom - 80, 64, 64,
					               SWP_NOACTIVATE | SWP_SHOWWINDOW);
				}
				else
				{
					CA_LOG("[编辑器 测试] ⑩ 捕获刺激窗口创建失败（GetLastError={}）", ::GetLastError());
				}
				POINT origin{ 0, 0 };
				if (::ClientToScreen(hwnd, &origin))
				{
					const int dxgiX = origin.x + static_cast<int>((viewportRect.x + viewportRect.w / 2) * scaleX);
					const int dxgiY = origin.y + static_cast<int>((viewportRect.y + viewportRect.h / 2) * scaleY);
					if (CaptureDesktopPixelDxgi(dxgiX, dxgiY, stimulusWindow, dxgiPixel, dxgiError, 15, 250))
					{
						CA_LOG("[编辑器 测试] ⑩ DXGI 桌面复制：screen=({},{}) 像素=({},{},{},{})", dxgiX, dxgiY,
						       dxgiPixel[0], dxgiPixel[1], dxgiPixel[2], dxgiPixel[3]);
						captured = dxgiPixel[0] == 255 && dxgiPixel[1] == 0 && dxgiPixel[2] == 0 && dxgiPixel[3] == 255;
						if (captured)
						{
							captureMethod = "dxgi-desktop-duplication";
							CA_LOG("[编辑器 测试] ⑩ 展示证明（DXGI 桌面复制）：视口区域中心 = ({},{},{},{}) —— "
							       "屏幕 DC 的 BitBlt 抓不到 flip 呈现内容，改用桌面复制（判据不变）",
							       dxgiPixel[0], dxgiPixel[1], dxgiPixel[2], dxgiPixel[3]);
						}
					}
					else
					{
						CA_LOG("[编辑器 测试] ⑩ DXGI 桌面复制失败：{}", dxgiError.c_str());
					}
				}
				if (stimulusWindow != nullptr)
				{
					::DestroyWindow(stimulusWindow);
				}
				ctx.pWindowSystem->UpdateSystem();
			}
			// 断言时刻的整窗客户区 PNG（诊断证据；失败时人工看这张图）。
			{
				int pngWidth = 0;
				int pngHeight = 0;
				std::string pngError;
				const std::string pngPath =
					std::string("test_output/editor_screen_capture_") + ctx.backendName + "_at_assert.png";
				if (SaveClientAreaPng(hwnd, pngPath, pngWidth, pngHeight, pngError))
				{
					CA_LOG("[编辑器 测试] ⑩ 诊断 PNG（断言时刻）：{} 客户区={}x{}", pngPath.c_str(), pngWidth,
					       pngHeight);
				}
				else
				{
					CA_LOG("[编辑器 测试] ⑩ 诊断 PNG 写入失败：{}", pngError.c_str());
				}
			}
			if (captured)
			{
				CA_LOG("[编辑器 测试] ⑩ 展示证明通过：捕获通道={}", captureMethod.c_str());
			}
			::SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			otherWindows.RestoreAll();
			if (!captured)
			{
				char detail[512] = {};
				std::snprintf(detail, sizeof(detail),
				              "屏幕捕获的视口中心像素不是三角形红：BitBlt=(%u,%u,%u,%u) DXGI=(%u,%u,%u,%u) "
				              "dxgiError=%s（desktop 会话存在；诊断 PNG 见 test_output/editor_screen_capture_%s_at_assert.png）",
				              pixel[0], pixel[1], pixel[2], pixel[3], dxgiPixel[0], dxgiPixel[1], dxgiPixel[2],
				              dxgiPixel[3], dxgiError.c_str(), ctx.backendName.c_str());
				// 诊断通道：只打印，不判红（展示证明已由 backbuffer 回读承担；本机虚拟显示抓不到 flip 内容）。
				CA_LOG("[编辑器 测试] ⑩ 屏幕捕获诊断（不作断言）：{}", detail);
			}
		}
	}

	// ④ 外部关窗：C++ 侧 CloseWindow → object-invalidated 事件 → 旧编号命令 E_OBJECT_INVALIDATED、零原生调用。
	{
		targetWindow->CloseWindow();
		bool invalidated = false;
		const auto startedAt = std::chrono::steady_clock::now();
		while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count() <
			10000.0)
		{
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			std::string message;
			std::string receiveError;
			if (client.ReceiveText(message, 100, receiveError))
			{
				if (JsonIsEvent(message, "object-invalidated"))
				{
					invalidated = true;
					break;
				}
				events.push_back(message);
				continue;
			}
			if (receiveError.find("超时") == std::string::npos)
			{
				fail("E_EDITOR_INVALIDATED", "等待失效事件时连接被关闭：" + receiveError);
			}
		}
		if (!invalidated)
		{
			fail("E_EDITOR_INVALIDATED", "C++ 侧 CloseWindow 之后 10 秒内没有收到 object-invalidated");
		}
		sendCommand("{\"type\":\"command\",\"requestId\":109,\"command\":\"get-object\",\"objectId\":1}");
		std::string result;
		waitResult(109, result);
		if (!JsonHas(result, "\"ok\":false") || JsonErrorCode(result) != "E_OBJECT_INVALIDATED")
		{
			fail("E_EDITOR_INVALIDATED", "失效编号的命令不是 E_OBJECT_INVALIDATED：" + result);
		}
		pumpFrames(1);
		ReadEditorReadings(readingsPath, &readings);
		if (readings.I64("cmdRequest") != 109 || readings.I64("cmdCalls") != 0)
		{
			fail("E_EDITOR_INVALIDATED", "失效编号命令的原生调用读数不是 0：" + readings.Get("cmdCalls"));
		}
		CA_LOG("[编辑器 测试] ④ 外部关窗：object-invalidated 已广播；旧编号 → E_OBJECT_INVALIDATED、cmdCalls=0，"
		       "进程未崩");
	}

	// 收尾：先主动停服务（M11，隔离后续用例），再清理客户端与测试自己的窗口；
	// 宿主 LastError 必须仍是基线（编辑器没有把错误漏到宿主通道）。
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
	pumpFrames(1);
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	if (!LogContains(readingsPath, "已关闭（测试请求停止"))
	{
		fail("E_EDITOR_STOP", "CASCADED_EDITOR_STOP=1 之后没有服务关闭日志");
	}
	CA_LOG("[编辑器 测试] M11 服务主动停止：监听已停、客户端已断、控制器已关闭（后续用例不受影响）");
	client.Close();
	windowKeepAlive->CloseWindow();
	windowKeepAlive.reset();
	ctx.pWindowSystem->UpdateSystem();
	if (pScriptHost->LastError() != baselineError)
	{
		char detail[512] = {};
		std::snprintf(detail, sizeof(detail), "用例结束之后 LastError 变了：%s", pScriptHost->LastError());
		fail("E_EDITOR_HOST_ERROR", detail);
	}
	CA_LOG("TestEditorWindowPanel 通过：命令往返/撤销/协议错误/对象失效/线程边界/分栏同步/两层像素证据全部满足");
}

// ---- TestEditorAssetBrowser（editor-asset-browser 4.1，第 23 用例）----
//
// **独立进程用例（design D8）**：`EditorService` 是进程级一次性状态机（`Shutdown` 把状态落 4、没有
// 复位路径），而 `TestEditorWindowPanel` 收尾会用 `CASCADED_EDITOR_STOP=1` 停服务 —— 两个编辑器用例在
// 同一进程里不能共存。所以本用例**不进全量同进程顺序跑**（`--list` 仍列 23 行），只按
// `GPUBackendTester.exe --test TestEditorAssetBrowser` 独立进程跑。
//
// 覆盖（unified-content-resource-model 3.1 / 3.3；原 editor-asset-browser 4.1 判据按新模型重写）：
//   ① 第一次 list-assets：内容根（<工程根>/CAResources）里**五个源文件叶子**逐条两项（path / kind）与
//      **写死期望**一致（path 相对内容根）；条目**只有这两个字段**（出现 sizeBytes/modifiedUtc/registered/
//      children/nodeId 任一就判红）；未知扩展名落 kind=file；内容根里预置的三个产物（.dll/.shLib/.tex）
//      **一条都不出现**（产物按 kind 隐藏，不是按扩展名白名单丢）。
//   ② 刷新可见新增：向内容根写一个新源文件后再枚举，条目 +1，且广播 assets-changed(fields 只有
//      added=1/removed=0、不带 objectId)。
//   ③ 空内容根：目录存在但无文件 ⇒ ok=true 且 "assets":[]（合法空态，不是错误）。
//   ④ 失败面：根非法 / 目录不存在 / 根空串 / 门面未绑（CASCADED_EDITOR_SELFTEST=no-facade）各回
//      E_ASSET_ROOT，且**每个 requestId 都等到了 result**（10 秒内有结果 ⇒ 没有挂起）；清掉自检开关后
//      恢复 ok。
//   ⑤ 线程边界运行期归因：list-assets 执行那一帧的读数 cmdCalls 增量 = 1（只取一次 GetResourceRootPath；
//      条目不再算任何固定元数据），lastCmd=list-assets、mode=main-thread ⇒ 门面调用都在主线程命令上下文。
//
// 红态怎么构造（每条判据都能失败）：
//   · 枚举漏文件 / 种类映射错 ⇒ ① 的逐项期望不符；
//   · 产物没按 kind 隐藏 / 按扩展名白名单丢源文件 ⇒ ① 的产物隐藏与 path 基准断言红；
//   · 提供者多产固定字段 ⇒ ① 的「只有 path+kind」检测红；
//   · 不广播 assets-changed ⇒ ② 收不到事件（或字段不是 added=1/removed=0）；
//   · 空目录当错误回 ⇒ ③ 的 ok=true 断言红；
//   · 枚举异常穿出到 Host.Tick 外层 catch ⇒ ④ 等不到该 requestId 的 result（10 秒超时）并让宿主
//     LastError 变脏（收尾断言）；
//   · 门面调用不 NoteNativeCall ⇒ ⑤ 的 cmdCalls 不等于 1。
namespace
{
	// 把一个码点按 UTF-8 追加（`\uXXXX` 解码后的落盘形态；与 C# 侧写出的 UTF-8 逐字节可比）。
	void AppendUtf8CodePoint(std::string& out, unsigned int codePoint)
	{
		if (codePoint <= 0x7Fu)
		{
			out.push_back(static_cast<char>(codePoint));
		}
		else if (codePoint <= 0x7FFu)
		{
			out.push_back(static_cast<char>(0xC0u | (codePoint >> 6)));
			out.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
		}
		else if (codePoint <= 0xFFFFu)
		{
			out.push_back(static_cast<char>(0xE0u | (codePoint >> 12)));
			out.push_back(static_cast<char>(0x80u | ((codePoint >> 6) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
		}
		else
		{
			out.push_back(static_cast<char>(0xF0u | (codePoint >> 18)));
			out.push_back(static_cast<char>(0x80u | ((codePoint >> 12) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | ((codePoint >> 6) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
		}
	}

	// 读一个 4 位十六进制码元（`\uXXXX` 里的 XXXX）。
	bool ParseHex4(std::string const& text, std::size_t begin, unsigned int& out)
	{
		if (begin + 4 > text.size())
		{
			return false;
		}
		unsigned int value = 0;
		for (std::size_t offset = 0; offset < 4; ++offset)
		{
			const char hex = text[begin + offset];
			unsigned int digit;
			if (hex >= '0' && hex <= '9')
			{
				digit = static_cast<unsigned int>(hex - '0');
			}
			else if (hex >= 'a' && hex <= 'f')
			{
				digit = static_cast<unsigned int>(hex - 'a' + 10);
			}
			else if (hex >= 'A' && hex <= 'F')
			{
				digit = static_cast<unsigned int>(hex - 'A' + 10);
			}
			else
			{
				return false;
			}
			value = value * 16u + digit;
		}
		out = value;
		return true;
	}

	// 取 JSON 对象里 `"key":` 之后的值：字符串去引号并还原转义（含 `\uXXXX` —— System.Text.Json
	// 默认把非 ASCII 转成这种转义，错误文本里的中文必须解码后才与 C++ 侧的 UTF-8 字面量可比），
	// 数字 / 布尔原样，数组 / 对象给配平后的原始片段。
	// 按 key 找、不假设字段顺序（服务端是紧凑序列化，字段顺序不是协议的一部分）。
	bool JsonFieldOf(std::string const& text, char const* key, std::string& out)
	{
		const std::string needle = std::string("\"") + key + "\":";
		const std::size_t at = text.find(needle);
		if (at == std::string::npos)
		{
			return false;
		}
		std::size_t index = at + needle.size();
		if (index >= text.size())
		{
			return false;
		}
		if (text[index] == '"')
		{
			++index;
			std::string value;
			while (index < text.size())
			{
				const char ch = text[index];
				if (ch == '\\' && index + 1 < text.size())
				{
					const char next = text[index + 1];
					if (next == 'u')
					{
						unsigned int codePoint = 0;
						if (ParseHex4(text, index + 2, codePoint))
						{
							std::size_t consumed = 6;
							// 代理对（高代理 + `\uDC00`-`\uDFFF` 低代理）合成一个码点。
							if (codePoint >= 0xD800u && codePoint <= 0xDBFFu && index + 11 < text.size() &&
								text[index + 6] == '\\' && text[index + 7] == 'u')
							{
								unsigned int low = 0;
								if (ParseHex4(text, index + 8, low) && low >= 0xDC00u && low <= 0xDFFFu)
								{
									codePoint = 0x10000u + ((codePoint - 0xD800u) << 10) + (low - 0xDC00u);
									consumed = 12;
								}
							}
							AppendUtf8CodePoint(value, codePoint);
							index += consumed;
							continue;
						}
					}
					switch (next)
					{
						case 'n': value.push_back('\n'); break;
						case 'r': value.push_back('\r'); break;
						case 't': value.push_back('\t'); break;
						case 'b': value.push_back('\b'); break;
						case 'f': value.push_back('\f'); break;
						default: value.push_back(next); break; // \" \\ \/ 原样
					}
					index += 2;
					continue;
				}
				if (ch == '"')
				{
					out = value;
					return true;
				}
				value.push_back(ch);
				++index;
			}
			return false;
		}
		if (text[index] == '[' || text[index] == '{')
		{
			const char open = text[index];
			const char close = open == '[' ? ']' : '}';
			const std::size_t begin = index;
			int depth = 0;
			bool inString = false;
			for (; index < text.size(); ++index)
			{
				const char ch = text[index];
				if (inString)
				{
					if (ch == '\\')
					{
						++index;
						continue;
					}
					if (ch == '"')
					{
						inString = false;
					}
					continue;
				}
				if (ch == '"')
				{
					inString = true;
					continue;
				}
				if (ch == open)
				{
					++depth;
				}
				else if (ch == close)
				{
					--depth;
					if (depth == 0)
					{
						out = text.substr(begin, index - begin + 1);
						return true;
					}
				}
			}
			return false;
		}
		const std::size_t end = text.find_first_of(",}", index);
		if (end == std::string::npos)
		{
			return false;
		}
		out = text.substr(index, end - index);
		return true;
	}

	// 从 `"assets":[` 起把顶层条目对象逐个切出来（字符串感知的花括号配平）。
	std::vector<std::string> JsonAssetObjects(std::string const& result)
	{
		std::vector<std::string> objects;
		const std::string needle = "\"assets\":[";
		const std::size_t at = result.find(needle);
		if (at == std::string::npos)
		{
			return objects;
		}
		std::size_t index = at + needle.size();
		std::size_t begin = std::string::npos;
		int depth = 0;
		bool inString = false;
		for (; index < result.size(); ++index)
		{
			const char ch = result[index];
			if (inString)
			{
				if (ch == '\\')
				{
					++index;
					continue;
				}
				if (ch == '"')
				{
					inString = false;
				}
				continue;
			}
			if (ch == '"')
			{
				inString = true;
				continue;
			}
			if (ch == '{')
			{
				if (depth == 0)
				{
					begin = index;
				}
				++depth;
				continue;
			}
			if (ch == '}')
			{
				if (depth > 0)
				{
					--depth;
					if (depth == 0 && begin != std::string::npos)
					{
						objects.push_back(result.substr(begin, index - begin + 1));
						begin = std::string::npos;
					}
				}
				continue;
			}
			if (ch == ']' && depth == 0)
			{
				break;
			}
		}
		return objects;
	}

	// 按 path 找条目对象（条目只有 path + kind，path 同时是稳定标识）。
	bool FindAssetObject(std::vector<std::string> const& objects, std::string const& path, std::string& out)
	{
		for (std::string const& object : objects)
		{
			std::string value;
			if (JsonFieldOf(object, "path", value) && value == path)
			{
				out = object;
				return true;
			}
		}
		return false;
	}

	// 条目只允许 path + kind 两个字段（PROTOCOL.md 2.6；2026-11-25 用户裁定：没要求过的字段=幻想）。
	// 出现任何别的键就点名返回 false。
	bool JsonEntryHasOnlyPathAndKind(std::string const& entry, std::string& offender)
	{
		static char const* const kForbiddenKeys[] = { "sizeBytes", "modifiedUtc", "registered", "children",
			                                          "nodeId" };
		for (char const* key : kForbiddenKeys)
		{
			const std::string needle = std::string("\"") + key + "\":";
			if (entry.find(needle) != std::string::npos)
			{
				offender = key;
				return false;
			}
		}
		return true;
	}

	// 读数文件里"某条命令执行那一帧"的读数：按 cmdRequest=<requestId> 找。
	// 为什么要按 requestId 找而不是读最后一行：编辑器面板前端自己也会发 list-assets（连接后自动拉取 +
	// 收到 assets-changed 后重拉），它会把最后一行的 cmdRequest 覆盖掉；按 requestId 归因才稳定。
	bool ReadEditorReadingsForRequest(char const* logPath, int requestId, HostProbeReadings* out)
	{
		regression_log::FlushApplication();
		std::ifstream file(logPath);
		if (!file)
		{
			return false;
		}
		const std::string marker = " probe=editor ";
		const std::string wanted = " cmdRequest=" + std::to_string(requestId) + " ";
		bool found = false;
		std::string line;
		while (std::getline(file, line))
		{
			if (line.find("[编辑器 读数]") == std::string::npos || line.find(marker) == std::string::npos)
			{
				continue;
			}
			if (line.find(wanted) == std::string::npos)
			{
				continue;
			}
			out->found = true;
			out->values.clear();
			std::istringstream stream(line);
			std::string token;
			while (stream >> token)
			{
				const std::size_t eq = token.find('=');
				if (eq == std::string::npos)
				{
					continue;
				}
				out->values[token.substr(0, eq)] = token.substr(eq + 1);
			}
			found = true;
		}
		return found;
	}
}

void TestEditorAssetBrowser(TestContext& ctx)
{
	auto fail = [](char const* code, castl::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_ASSETBROWSER_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_ASSETBROWSER_HOST", castl::string("托管侧不可用：") + pScriptHost->LastError());
	}

	// ---- 0. 临时工程根 / 内容根 / 资源根与写死夹具（unified-content-resource-model 3.3）----
	// 枚举根不再是资源根（CAAssets），而是**内容根** `<工程根>/CAResources`：源文件按目录派生树、
	// 产物按 kind 隐藏。资源根仍在（门面 GetResourceRootPath 是"资产根不可用"的唯一判据、也是工程根的
	// 默认来源），这里给它一个空的临时目录。
	const std::filesystem::path workspace =
		cacore::CascadedTemp::Root() / ("CascadedAssetBrowser_" + ctx.backendName);
	const std::filesystem::path projectRoot = workspace / "project";
	const std::filesystem::path contentRoot = projectRoot / "CAResources";
	const std::filesystem::path resourceRoot = projectRoot / "CAAssets";
	const std::filesystem::path emptyProjectRoot = workspace / "empty-project";
	std::error_code filesystemError;
	std::filesystem::remove_all(workspace, filesystemError);
	std::filesystem::create_directories(contentRoot / "Docs", filesystemError);
	std::filesystem::create_directories(contentRoot / "Game", filesystemError);
	std::filesystem::create_directories(contentRoot / "Images", filesystemError);
	std::filesystem::create_directories(contentRoot / "Shaders", filesystemError);
	std::filesystem::create_directories(contentRoot / "Build", filesystemError);
	std::filesystem::create_directories(resourceRoot, filesystemError);
	// 空内容根：目录存在但无文件（合法空态，不是错误）。
	std::filesystem::create_directories(emptyProjectRoot / "CAResources", filesystemError);

	// 期望值全部写死在这里（不从被测物推导）：path 相对**内容根** + 种类（条目只有 path + kind 两个字段）。
	// 五个源文件叶子覆盖 .cs / .slang / .png / 未知扩展名（.txt → file）。
	struct PresetFile
	{
		char const* relative;
		char const* kind;
	};
	const PresetFile presets[] = {
		{ "Docs/Notes.txt", "file" },
		{ "Game/Extra.cs", "csharp-source" },
		{ "Game/GameEntry.cs", "csharp-source" },
		{ "Images/Foo.png", "file" },
		{ "Shaders/Foo.slang", "shader-source" },
	};
	const int presetCount = static_cast<int>(sizeof(presets) / sizeof(presets[0]));

	// 产物（放在内容根里，证明隐藏依据是 kind 而不是"不在枚举范围"）：脚本 / 着色器库 / 贴图。
	const char* const productFiles[] = { "Build/GameScripts.dll", "Build/Probe.shLib", "Build/Probe.tex" };
	const int productCount = static_cast<int>(sizeof(productFiles) / sizeof(productFiles[0]));

	{
		for (PresetFile const& preset : presets)
		{
			const std::filesystem::path fullPath = contentRoot / preset.relative;
			std::ofstream out(fullPath, std::ios::binary | std::ios::trunc);
			if (!out)
			{
				fail("E_ASSETBROWSER_FIXTURE", "写夹具文件失败：" + fullPath.string());
			}
			// 内容不参与断言（条目不再有大小/时间字段），只要求文件真实存在、能被枚举到。
			const char payload[8] = { 'f', 'i', 'x', 't', 'u', 'r', 'e', '\n' };
			out.write(payload, static_cast<std::streamsize>(sizeof(payload)));
			out.close();
		}
		for (char const* relative : productFiles)
		{
			const std::filesystem::path fullPath = contentRoot / relative;
			std::ofstream out(fullPath, std::ios::binary | std::ios::trunc);
			if (!out)
			{
				fail("E_ASSETBROWSER_FIXTURE", "写产物夹具失败：" + fullPath.string());
			}
			const char payload[6] = { 'p', 'r', 'o', 'd', 'u', 'c' };
			out.write(payload, static_cast<std::streamsize>(sizeof(payload)));
			out.close();
		}
	}

	// 资源根 = 临时目录（门面判据 + 工程根默认来源；内容根由 CASCADED_EDITOR_PROJECT_ROOT 决定）。
	ctx.pResourceManagingSystem->SetResourceRootPath(resourceRoot.generic_string());

	struct AssetBrowserEnvGuard
	{
		TestContext* context = nullptr;
		std::filesystem::path workspacePath;
		~AssetBrowserEnvGuard()
		{
			::SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);
			// imgui-asset-browser 1.1：仅后端门控与它的红态构造器必须清回未设置（残留 =off 会让
			// 依赖壳窗的用例超时；残留 =ignore-off 会在不该建壳时建壳）。
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL_SELFTEST", nullptr);
			// editor-imgui-shell：UI 门控与捕获间隔（残留会把后续用例拖进 imgui 壳模式或改捕获节奏）。
			::SetEnvironmentVariableA("CASCADED_EDITOR_UI", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
			// unified-content-resource-model：本用例要钉死工程根（内容根 = 工程根/CAResources）并关源显示
			//（源显示的 shLib 映射 / 略去标记由 TestCodeSourceDisplay 覆盖）。
			::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", nullptr);
			if (context != nullptr && context->pResourceManagingSystem != nullptr)
			{
				context->pResourceManagingSystem->SetResourceRootPath("");
			}
			std::error_code ignored;
			std::filesystem::remove_all(workspacePath, ignored);
		}
	} envGuard{ &ctx, workspace };

	// 专用端口（避开 18390/18391：既有的窗口面板用例用 18391）。
	const int port = 18392;
	::SetEnvironmentVariableA("CASCADED_EDITOR", "1");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", std::to_string(port).c_str());
	// 清掉可能从外部遗留下来的两个开关（no-runtime 会让编辑器直接禁用；STOP=1 会让服务立刻关），
	// 免得用例的失败原因指向环境而不是被测物。
	::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	// unified-content-resource-model 3.1 / 3.3：枚举根是**内容根**（工程根下的 CAResources），工程根由
	// CASCADED_EDITOR_PROJECT_ROOT 钉死到临时目录；源显示关掉 —— 本用例断言的是"内容根的源文件叶子 + 产物
	// 按 kind 隐藏"这一组固定读数，源显示的 shLib 映射 / 略去标记由 TestCodeSourceDisplay（显示 on）覆盖。
	::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", "off");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", projectRoot.string().c_str());
	const char* readingsPath = "test_output/asset_browser_readings.txt";
	std::filesystem::create_directories("test_output");
	{
		std::error_code removeError;
		std::filesystem::remove(readingsPath, removeError);
	}
	::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", readingsPath);

	// 编号 1 = 一个存活窗口（默认 IWindow 表面），编号 2 = 窗口系统；编辑器另建它唯一的目标窗口。
	auto newWindow = ctx.pWindowSystem->NewWindow(640, 480, "Asset Browser Test Host Window");
	auto windowKeepAlive = newWindow.lock();
	if (windowKeepAlive == nullptr)
	{
		fail("E_ASSETBROWSER_WINDOW", "IWindowSystem::NewWindow 返回了空弱引用");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowKeepAlive.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);

	const std::string baselineError = pScriptHost->LastError();
	auto pumpFrames = [&](int frames) {
		for (int index = 0; index < frames; ++index)
		{
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	pumpFrames(1);

	// 等编辑器进入运行态（与 TestEditorWindowPanel 同一判据：objects=1 + 两控制器就绪 + exec>0）。
	HostProbeReadings readings;
	bool ready = false;
	{
		const auto startedAt = std::chrono::steady_clock::now();
		int frames = 0;
		while (true)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 40000.0)
			{
				break;
			}
			++frames;
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			// 三分区（D9）：对象检查器 controller/nav 与底部 dock 的 dockController/dockNav 都要就绪。
			if ((frames % 5) == 0 && ReadEditorReadings(readingsPath, &readings) &&
				readings.Get("objects") == "1" && readings.I64("exec") > 0 &&
				readings.Get("controller") == "1" && readings.Get("nav") == "1" &&
				readings.Get("dockController") == "1" && readings.Get("dockNav") == "1")
			{
				ready = true;
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	}
	if (!ready)
	{
		ReadEditorReadings(readingsPath, &readings);
		char detail[768] = {};
		std::snprintf(detail, sizeof(detail),
			"编辑器 40 秒内没有进入运行态：objects=%s controller=%s nav=%s dockController=%s dockNav=%s "
			"exec=%s error=%s；LastError=%s",
			readings.Get("objects").c_str(), readings.Get("controller").c_str(), readings.Get("nav").c_str(),
			readings.Get("dockController").c_str(), readings.Get("dockNav").c_str(),
			readings.Get("exec").c_str(), readings.Get("error").c_str(), pScriptHost->LastError());
		fail("E_ASSETBROWSER_START", detail);
	}
	CA_LOG("[资产浏览器 测试] 启动读数：objects={} controller={} nav={} dockController={} dockNav={} exec={} "
	       "cmdRequest={} cmdCalls={}",
	       readings.Get("objects").c_str(), readings.Get("controller").c_str(), readings.Get("nav").c_str(),
	       readings.Get("dockController").c_str(), readings.Get("dockNav").c_str(),
	       readings.Get("exec").c_str(), readings.Get("cmdRequest").c_str(), readings.Get("cmdCalls").c_str());

	// 底部 dock 页面（assets.html）连上后也会自己发一次 list-assets（PROTOCOL.md §5：连接后自动拉取）。
	// 本用例要断言"某次枚举相对上一次快照的增删"，必须先把 dock 这一次消化掉，否则它可能替我们吃掉
	// "新增一条"这个变化。等读数文件里出现 `command=list-assets` 的入队标记（最多 5 秒）；等不到（例如
	// 静态资源缺失、页面没跑 JS）就按"快照由我们自己第一次枚举建立"继续 —— 两种情况下判据都成立。
	{
		const auto startedAt = std::chrono::steady_clock::now();
		bool seen = false;
		while (true)
		{
			if (LogContains(readingsPath, "command=list-assets"))
			{
				seen = true;
				break;
			}
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 5000.0)
			{
				break;
			}
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		pumpFrames(3);
		CA_LOG("[资产浏览器 测试] 面板前端初始 list-assets：{}", seen ? "已观察到并入队" : "5 秒内没观察到（按无面板客户端继续）");
	}

	// ---- WebSocket 会话 ----
	WsClient client;
	std::string wsError;
	if (!client.Connect(port, wsError))
	{
		fail("E_ASSETBROWSER_WS", wsError);
	}
	std::vector<std::string> events;
	auto sendText = [&](std::string const& json) {
		std::string error;
		if (!client.SendText(json, error))
		{
			fail("E_ASSETBROWSER_WS_SEND", error);
		}
	};
	auto waitResult = [&](int requestId, std::string& result) {
		if (!PumpUntilResult(pScriptHost, ctx, client, requestId, result, events, 10000))
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail),
				"requestId=%d 在 10 秒内没有收到 result（客户端会静默挂起：异常穿出了命令处理？）", requestId);
			fail("E_ASSETBROWSER_RESULT", detail);
		}
	};

	// 握手。
	{
		sendText("{\"type\":\"hello\",\"protocolVersion\":1}");
		std::string welcome;
		const auto startedAt = std::chrono::steady_clock::now();
		for (;;)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 5000.0)
			{
				fail("E_ASSETBROWSER_WELCOME", "5 秒内没有收到 welcome");
			}
			std::string message;
			std::string receiveError;
			if (client.ReceiveText(message, 100, receiveError))
			{
				welcome = message;
				break;
			}
			if (receiveError.find("超时") == std::string::npos)
			{
				fail("E_ASSETBROWSER_WS_CLOSED", "握手期间连接被关闭：" + receiveError);
			}
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
		}
		if (welcome.find("\"type\":\"welcome\"") == std::string::npos ||
			welcome.find("\"protocolVersion\":1") == std::string::npos)
		{
			fail("E_ASSETBROWSER_WELCOME", "welcome 形状不对：" + welcome);
		}
	}
	CA_LOG("[资产浏览器 测试] 握手完成：welcome 的 protocolVersion=1");

	int nextRequest = 201;
	auto requestAssets = [&](std::string& result) {
		const int requestId = nextRequest++;
		sendText("{\"type\":\"command\",\"requestId\":" + std::to_string(requestId) +
			",\"command\":\"list-assets\"}");
		waitResult(requestId, result);
		return requestId;
	};
	auto requireField = [&](std::string const& entry, char const* key, std::string const& expected) {
		std::string actual;
		if (!JsonFieldOf(entry, key, actual))
		{
			fail("E_ASSETBROWSER_FIELD", std::string("条目缺少字段 ") + key + "：" + entry);
		}
		if (actual != expected)
		{
			fail("E_ASSETBROWSER_FIELD",
				std::string("条目字段 ") + key + " = \"" + actual + "\"，期望 \"" + expected + "\"；条目：" + entry);
		}
	};

	// ---- ① 第一次枚举：五个源文件叶子逐条断言（path + kind；条目只有这两个字段）+ 产物一个都不出现 ----
	int firstRequest = 0;
	{
		std::string result;
		firstRequest = requestAssets(result);
		if (result.find("\"ok\":true") == std::string::npos)
		{
			fail("E_ASSETBROWSER_LIST", "list-assets 不是 ok：" + result);
		}
		std::vector<std::string> entries = JsonAssetObjects(result);
		if (static_cast<int>(entries.size()) != presetCount)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail), "条目数 %d ≠ 写死的源文件叶子数 %d；结果：%s",
				static_cast<int>(entries.size()), presetCount, result.c_str());
			fail("E_ASSETBROWSER_LIST", detail);
		}
		for (PresetFile const& preset : presets)
		{
			std::string entry;
			if (!FindAssetObject(entries, preset.relative, entry))
			{
				fail("E_ASSETBROWSER_LIST", std::string("结果里没有源文件 ") + preset.relative + "；结果：" + result);
			}
			requireField(entry, "path", preset.relative);
			requireField(entry, "kind", preset.kind);
			std::string offender;
			if (!JsonEntryHasOnlyPathAndKind(entry, offender))
			{
				fail("E_ASSETBROWSER_FIELDS", "条目多了没要求过的字段 \"" + offender + "\"：" + entry);
			}
			CA_LOG("[资产浏览器 测试] 源文件叶子：path={} kind={}", preset.relative, preset.kind);
		}
		// 产物按 kind 隐藏（shader-library / script / texture）：它们就在内容根里，MUST NOT 进树。
		for (char const* product : productFiles)
		{
			std::string entry;
			if (FindAssetObject(entries, product, entry))
			{
				fail("E_ASSETBROWSER_PRODUCT", std::string("产物条目没有被隐藏：") + product + "；条目：" + entry);
			}
		}
		for (std::string const& object : entries)
		{
			std::string path;
			if (JsonFieldOf(object, "path", path) &&
				(path.rfind("CAResources/", 0) == 0 || path.rfind("CAAssets/", 0) == 0))
			{
				fail("E_ASSETBROWSER_BASE", "条目 path 不是相对内容根的形式：" + object);
			}
		}
		CA_LOG("[资产浏览器 测试] ① 内容根 {} 条源文件叶子两项全对（path 相对内容根 + kind；未知扩展名 kind=file），"
		       "{} 个产物按 kind 隐藏", presetCount, productCount);
	}

	// ---- ⑤ 线程边界运行期归因：cmdCalls = 1（只取一次资源根；条目不再算注册状态）----
	{
		// 同一次 Tick 里可能同时 drain 到面板前端自己发的 list-assets —— 读数行只记"最后执行的那条
		// 命令"，那样本请求 id 那一帧就看不到。这不是产品缺陷，所以判据最多重试 3 次，直到读数文件里
		// 出现本请求 id 的那一帧（重试的枚举都是无变化枚举：快照相同，不广播事件）。
		bool found = false;
		int64_t calls = 0;
		std::string lastCmd;
		std::string mode;
		int requestId = firstRequest;
		for (int attempt = 0; attempt < 3 && !found; ++attempt)
		{
			if (attempt > 0)
			{
				std::string again;
				requestId = requestAssets(again);
			}
			HostProbeReadings byRequest;
			if (ReadEditorReadingsForRequest(readingsPath, requestId, &byRequest))
			{
				found = true;
				calls = byRequest.I64("cmdCalls");
				lastCmd = byRequest.Get("lastCmd");
				mode = byRequest.Get("mode");
			}
		}
		if (!found)
		{
			fail("E_ASSETBROWSER_CMDCALLS",
				"三次 list-assets 都没有在读数文件里留下可归因的那一帧（cmdRequest 一直被别的命令覆盖）");
		}
		const int64_t expectedCalls = 1;
		if (lastCmd != "list-assets")
		{
			fail("E_ASSETBROWSER_CMDCALLS", "读数行 lastCmd=" + lastCmd + "，期望 list-assets");
		}
		if (mode != "main-thread")
		{
			fail("E_ASSETBROWSER_CMDCALLS", "读数行 mode=" + mode + "，期望 main-thread");
		}
		if (calls != expectedCalls)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail),
				"list-assets 期间门面调用计数 %lld ≠ %lld（条目只有 path+kind，只取一次 GetResourceRootPath）",
				static_cast<long long>(calls), static_cast<long long>(expectedCalls));
			fail("E_ASSETBROWSER_CMDCALLS", detail);
		}
		CA_LOG("[资产浏览器 测试] ⑤ 线程归因：requestId={} 那一帧 cmdCalls={}（= 1），mode=main-thread", requestId,
		       static_cast<long long>(calls));
	}

	// ---- ② 刷新可见新增 + assets-changed ----
	{
		// 先做一次**无变化**枚举：把任何残留的面板拉取消化掉（无变化不广播事件），下面那次枚举就一定是
		// "第一个看到新增文件"的枚举。
		std::string settleResult;
		requestAssets(settleResult);
		if (settleResult.find("\"ok\":true") == std::string::npos)
		{
			fail("E_ASSETBROWSER_REFRESH", "无变化枚举不是 ok：" + settleResult);
		}
		if (static_cast<int>(JsonAssetObjects(settleResult).size()) != presetCount)
		{
			fail("E_ASSETBROWSER_REFRESH", "无变化枚举的条目数变了：" + settleResult);
		}

		// 新增一个源文件（写死：.slang → shader-source；条目只有 path + kind，不钉大小/时间）。
		const std::filesystem::path addedRelative = "Shaders/Bar.slang";
		{
			const std::filesystem::path fullPath = contentRoot / addedRelative;
			std::ofstream out(fullPath, std::ios::binary | std::ios::trunc);
			if (!out)
			{
				fail("E_ASSETBROWSER_REFRESH", "写新增文件失败：" + fullPath.string());
			}
			const char payload[5] = { 'a', 'd', 'd', 'e', 'd' };
			out.write(payload, static_cast<std::streamsize>(sizeof(payload)));
			out.close();
		}

		events.clear();
		std::string result;
		const int secondRequest = requestAssets(result);
		if (result.find("\"ok\":true") == std::string::npos)
		{
			fail("E_ASSETBROWSER_REFRESH", "新增文件后的 list-assets 不是 ok：" + result);
		}
		std::vector<std::string> entries = JsonAssetObjects(result);
		if (static_cast<int>(entries.size()) != presetCount + 1)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail), "新增一个文件后条目数 %d ≠ %d；结果：%s",
				static_cast<int>(entries.size()), presetCount + 1, result.c_str());
			fail("E_ASSETBROWSER_REFRESH", detail);
		}
		std::string addedEntry;
		if (!FindAssetObject(entries, addedRelative.generic_string(), addedEntry))
		{
			fail("E_ASSETBROWSER_REFRESH", "新增文件没有出现在第二次枚举里：" + result);
		}
		requireField(addedEntry, "path", addedRelative.generic_string());
		requireField(addedEntry, "kind", "shader-source");
		{
			std::string offender;
			if (!JsonEntryHasOnlyPathAndKind(addedEntry, offender))
			{
				fail("E_ASSETBROWSER_FIELDS", "新增条目多了没要求过的字段 \"" + offender + "\"：" + addedEntry);
			}
		}

		// 事件：本次枚举相对上次快照只多了一个，必须收到恰好一条 assets-changed({added:1,removed:0})，
		// 且**不带 objectId**（PROTOCOL.md 2.5）。
		int changedCount = 0;
		std::string addedField;
		std::string removedField;
		for (std::string const& event : events)
		{
			if (!JsonIsEvent(event, "assets-changed"))
			{
				continue;
			}
			++changedCount;
			if (event.find("\"objectId\"") != std::string::npos)
			{
				fail("E_ASSETBROWSER_EVENT", "assets-changed 带了 objectId（协议要求不带）：" + event);
			}
			JsonFieldOf(event, "added", addedField);
			JsonFieldOf(event, "removed", removedField);
		}
		if (changedCount != 1)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail), "第二次枚举收到 %d 条 assets-changed，期望恰好 1 条", changedCount);
			fail("E_ASSETBROWSER_EVENT", detail);
		}
		if (addedField != "1" || removedField != "0")
		{
			fail("E_ASSETBROWSER_EVENT", "assets-changed 的 fields 不是 added=1/removed=0：added=\"" + addedField +
				"\" removed=\"" + removedField + "\"");
		}
		CA_LOG("[资产浏览器 测试] ② 刷新可见新增：条目 {} → {}，assets-changed added={} removed={}（无 objectId）",
		       presetCount, presetCount + 1, addedField.c_str(), removedField.c_str());
		CA_LOG("[资产浏览器 测试] ② 第二次枚举的 requestId={}（事件绑定这次枚举，不是首次）", secondRequest);
	}

	// ---- ③ 空内容根：CAResources 存在但没有文件 ⇒ ok=true 且 "assets":[] ----
	{
		// 空态由**内容根**决定（不再靠换资源根）：把工程根指到另一个目录，它下面的 CAResources 是空目录。
		// 资源根保持不动 —— 它仍然是"资产根不可用"的判据，只是不参与内容。
		::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", emptyProjectRoot.string().c_str());
		std::string result;
		const int emptyRequest = requestAssets(result);
		(void)emptyRequest;
		if (result.find("\"ok\":true") == std::string::npos)
		{
			fail("E_ASSETBROWSER_EMPTY", "空内容根不是 ok=true：" + result);
		}
		if (result.find("\"assets\":[]") == std::string::npos)
		{
			fail("E_ASSETBROWSER_EMPTY", "空根没有回空数组 assets:[]：" + result);
		}
		if (!JsonAssetObjects(result).empty())
		{
			fail("E_ASSETBROWSER_EMPTY", "空根的条目数组不是空：" + result);
		}
		CA_LOG("[资产浏览器 测试] ③ 空根：ok=true 且 assets 为空数组（合法空态，不是错误）");
	}

	// ---- ④ 失败面：四种"根不可用"各回 E_ASSET_ROOT，且每个 requestId 都等到 result（不挂起）----
	{
		struct ErrorCase
		{
			char const* name;
			std::string rootPath;
			bool noFacade;
		};
		// 根非法：系统保留字符；目录不存在：真实路径的子目录；根空串；门面未绑：自检开关。
		const std::string illegalRoot = "C:\\<>|\\CascadedAssetBrowser";
		const std::string missingRoot = (resourceRoot / "NoSuchSubdirectory").generic_string();
		std::vector<ErrorCase> cases;
		cases.push_back({ "根非法", illegalRoot, false });
		cases.push_back({ "目录不存在", missingRoot, false });
		cases.push_back({ "根空串", std::string(), false });
		cases.push_back({ "门面未绑", resourceRoot.generic_string(), true });

		for (ErrorCase const& one : cases)
		{
			// 每个场景都先把根设成该场景的值（门面未绑那条也设回真实根：自检开关一清就要能恢复正常）。
			ctx.pResourceManagingSystem->SetResourceRootPath(one.rootPath);
			if (one.noFacade)
			{
				::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", "no-facade");
			}
			else
			{
				::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
			}
			std::string result;
			const int requestId = requestAssets(result); // 10 秒内拿不到 result ⇒ E_ASSETBROWSER_RESULT（挂起）
			if (result.find("\"ok\":false") == std::string::npos)
			{
				fail("E_ASSETBROWSER_ERROR", std::string("场景 ") + one.name + " 没有回错误结果：" + result);
			}
			if (JsonErrorCode(result) != "E_ASSET_ROOT")
			{
				fail("E_ASSETBROWSER_ERROR", std::string("场景 ") + one.name + " 的错误码是 " +
					JsonErrorCode(result) + "，期望 E_ASSET_ROOT：" + result);
			}
			std::string message;
			if (!JsonFieldOf(result, "message", message) || message.empty())
			{
				fail("E_ASSETBROWSER_ERROR", std::string("场景 ") + one.name + " 的错误文本为空：" + result);
			}
			if (message.find("资产根") == std::string::npos)
			{
				fail("E_ASSETBROWSER_ERROR", std::string("场景 ") + one.name + " 的错误文本没有点名资产根原因：" + message);
			}
			CA_LOG("[资产浏览器 测试] ④ {}：requestId={} → E_ASSET_ROOT（{}）", one.name, requestId, message.c_str());
			::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
		}
		CA_LOG("[资产浏览器 测试] ④ 失败面四条全部回 E_ASSET_ROOT 且都有 result（没有静默挂起）");
	}

	// 清掉自检开关后恢复：资源根 / 工程根都恢复成夹具，枚举重新 ok（证明"失败只由那一个原因造成"）。
	{
		::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", projectRoot.string().c_str());
		ctx.pResourceManagingSystem->SetResourceRootPath(resourceRoot.generic_string());
		std::string result;
		requestAssets(result);
		if (result.find("\"ok\":true") == std::string::npos)
		{
			fail("E_ASSETBROWSER_RECOVER", "清掉 no-facade 后 list-assets 没有恢复 ok：" + result);
		}
		if (static_cast<int>(JsonAssetObjects(result).size()) != presetCount + 1)
		{
			fail("E_ASSETBROWSER_RECOVER", "恢复后的条目数不是 " + std::to_string(presetCount + 1) + "：" + result);
		}
		CA_LOG("[资产浏览器 测试] 恢复：清掉 no-facade 后枚举重新 ok（{} 条）", presetCount + 1);
	}

	// 收尾：先主动停服务（隔离后续用例 / 保证进程干净退出），再清客户端与测试窗口；宿主 LastError 必须
	// 仍是基线（没有任何枚举异常穿到 Host.Tick 外层 catch —— 那会把 LastError 写成"Tick 抛异常…"）。
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
	pumpFrames(1);
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	if (!LogContains(readingsPath, "已关闭（测试请求停止"))
	{
		fail("E_ASSETBROWSER_STOP", "CASCADED_EDITOR_STOP=1 之后没有服务关闭日志");
	}
	client.Close();
	windowKeepAlive->CloseWindow();
	windowKeepAlive.reset();
	ctx.pWindowSystem->UpdateSystem();
	if (pScriptHost->LastError() != baselineError)
	{
		char detail[512] = {};
		std::snprintf(detail, sizeof(detail), "用例结束之后 LastError 变了（枚举异常穿到宿主？）：%s",
			pScriptHost->LastError());
		fail("E_ASSETBROWSER_HOST_ERROR", detail);
	}
	CA_LOG("TestEditorAssetBrowser 通过：① 内容根源文件叶子两项（path+kind）逐条一致 + 产物按 kind 隐藏 + "
	       "② 刷新新增与 assets-changed + ③ 空内容根空数组 + ④ 四种根不可用各 E_ASSET_ROOT 不挂起 + "
	       "⑤ 门面调用主线程归因 全部满足");
}

// ---- TestWebRenderSpike（editor-web-render-spike 2.1 / 2.2 / 2.3 / 3.1，第 24 用例）----
//
// **独立进程用例**（照 TestEditorAssetBrowser 先例）：编辑器服务是进程级一次性状态机，本用例只按
// `GPUBackendTester.exe --test TestWebRenderSpike --backend d3d12` 跑，**不进全量同进程顺序跑**
//（`--list` 仍列 24 行）。C++ 侧建不了 WebView2 控制器（只有托管侧能建），所以它只做两件事：
//   ① 用非绑定面原生助手（`IWebRenderSpikeProvider`）建 D3D12 共享纹理、渲染特征图案、读回核对，
//      并用 `OpenSharedHandle` 让第二个消费者再读一遍（2.1）；
//   ② 起编辑器服务（`CASCADED_EDITOR_SPIKE=web-render`，托管侧建全窗控制器加载 spike.html），
//      自己当 WebSocket 客户端把读回的像素推给网页，再读服务端的同源对账读数判红绿（2.3 / 3.1）。
//
// 判据（design D4）：
//   · 原生侧正控：共享句柄非空 + 第二消费者 OpenSharedHandle 读回同字节 + 背景绿/中心红/四角/帧序号位；
//   · 同源正控：网页 canvas 回传的 帧序号 + 整图哈希 + 七点采样 与原生同帧一致，且 canvas 尺寸/布局/可见性合法；
//   · 断链：6000ms 没有同帧回传 → 服务端判 `E_WEBCANVAS_NOLINE`（C++ 读读数判红）；
//   · 红态开关（`CASCADED_EDITOR_SPIKE_SELFTEST`）：skip-native-render → 原生侧正控红（`E_SPIKE_PATTERN`）；
//     hide-canvas → `E_WEBCANVAS_DISPLAY`；local-red → `E_WEBCANVAS_MISMATCH`；no-line → `E_WEBCANVAS_NOLINE`。
namespace
{
	constexpr int kSpikeTextureSize = 256;

	struct SpikeSamplePoint
	{
		char const* name;
		int x;
		int y;
	};

	// 采样点（与 D3D12WebRenderSpike.cpp 的图案版式、EditorWeb/src/spikeChannel.ts 的表逐点一致）。
	constexpr SpikeSamplePoint kSpikeSamplePoints[] = {
		{ "bg", 20, 20 },
		{ "bg2", 236, 128 },
		{ "center", 128, 128 },
		{ "corner-tl", 8, 8 },
		{ "corner-tr", 248, 8 },
		{ "corner-bl", 8, 248 },
		{ "corner-br", 248, 248 },
	};
	constexpr size_t kSpikeSamplePointCount = sizeof(kSpikeSamplePoints) / sizeof(kSpikeSamplePoints[0]);

	std::string SpikeHex8(uint32_t value)
	{
		char text[16] = {};
		std::snprintf(text, sizeof(text), "%08x", value);
		return text;
	}

	// 整图哈希：FNV-1a 32 位、逐字节（与 EditorWeb/src/spikeChannel.ts 的 fnv1a32 逐位一致）。
	uint32_t SpikeHash(std::vector<uint8_t> const& pixels)
	{
		uint32_t hash = 0x811c9dc5u;
		for (uint8_t byte : pixels)
		{
			hash ^= byte;
			hash *= 0x01000193u;
		}
		return hash;
	}

	// 标准 base64（带 `=` 填充）：262144 字节 → 349528 字符，服务端按这个定长做形状校验。
	std::string SpikeBase64(uint8_t const* data, size_t size)
	{
		static char const* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		std::string out;
		out.reserve((size + 2) / 3 * 4);
		size_t index = 0;
		while (index + 2 < size)
		{
			const uint32_t triple = (static_cast<uint32_t>(data[index]) << 16) |
				(static_cast<uint32_t>(data[index + 1]) << 8) | static_cast<uint32_t>(data[index + 2]);
			out.push_back(alphabet[(triple >> 18) & 0x3F]);
			out.push_back(alphabet[(triple >> 12) & 0x3F]);
			out.push_back(alphabet[(triple >> 6) & 0x3F]);
			out.push_back(alphabet[triple & 0x3F]);
			index += 3;
		}
		const size_t rest = size - index;
		if (rest == 1)
		{
			const uint32_t value = static_cast<uint32_t>(data[index]);
			out.push_back(alphabet[(value >> 2) & 0x3F]);
			out.push_back(alphabet[(value & 0x03) << 4]);
			out += "==";
		}
		else if (rest == 2)
		{
			const uint32_t value = (static_cast<uint32_t>(data[index]) << 8) | static_cast<uint32_t>(data[index + 1]);
			out.push_back(alphabet[(value >> 10) & 0x3F]);
			out.push_back(alphabet[(value >> 4) & 0x3F]);
			out.push_back(alphabet[(value & 0x0F) << 2]);
			out.push_back('=');
		}
		return out;
	}

	struct SpikeRgba
	{
		int r;
		int g;
		int b;
		int a;
	};

	SpikeRgba SpikeAt(std::vector<uint8_t> const& pixels, int x, int y)
	{
		const size_t offset = (static_cast<size_t>(y) * static_cast<size_t>(kSpikeTextureSize) +
			static_cast<size_t>(x)) * 4u;
		return SpikeRgba{ pixels[offset], pixels[offset + 1], pixels[offset + 2], pixels[offset + 3] };
	}

	// 帧序号位：顶边 16 位二进制，每比特 8×8，白=1 / 黑=0，从 x=32 起排（与原生渲染同一版式）。
	uint32_t SpikeDecodeFrameIndex(std::vector<uint8_t> const& pixels)
	{
		uint32_t frame = 0;
		for (int bit = 0; bit < 16; ++bit)
		{
			const SpikeRgba value = SpikeAt(pixels, 32 + bit * 8 + 4, 8);
			frame = (frame << 1) | (value.r > 128 ? 1u : 0u);
		}
		return frame;
	}

	// 原生侧正控：背景绿 + 中心红三角 + 四角红标记 + 帧序号位 == frameIndex。失败给具体点与实测值。
	bool SpikePatternOk(std::vector<uint8_t> const& pixels, uint32_t frameIndex, std::string& detail)
	{
		detail.clear();
		if (pixels.size() != static_cast<size_t>(kSpikeTextureSize) * kSpikeTextureSize * 4u)
		{
			detail = "像素字节数不符：" + std::to_string(pixels.size());
			return false;
		}
		struct Expectation
		{
			char const* name;
			int x;
			int y;
			SpikeRgba expected;
		};
		const Expectation expectations[] = {
			{ "bg", 20, 20, { 0, 255, 0, 255 } },
			{ "bg2", 236, 128, { 0, 255, 0, 255 } },
			{ "center", 128, 128, { 255, 0, 0, 255 } },
			{ "corner-tl", 8, 8, { 255, 0, 0, 255 } },
			{ "corner-tr", 248, 8, { 255, 0, 0, 255 } },
			{ "corner-bl", 8, 248, { 255, 0, 0, 255 } },
			{ "corner-br", 248, 248, { 255, 0, 0, 255 } },
		};
		for (Expectation const& expectation : expectations)
		{
			const SpikeRgba actual = SpikeAt(pixels, expectation.x, expectation.y);
			if (actual.r != expectation.expected.r || actual.g != expectation.expected.g ||
				actual.b != expectation.expected.b || actual.a != expectation.expected.a)
			{
				char text[256] = {};
				std::snprintf(text, sizeof(text), "采样点 %s (%d,%d) 实测 (%d,%d,%d,%d)，期望 (%d,%d,%d,%d)",
					expectation.name, expectation.x, expectation.y, actual.r, actual.g, actual.b, actual.a,
					expectation.expected.r, expectation.expected.g, expectation.expected.b,
					expectation.expected.a);
				detail = text;
				return false;
			}
		}
		const uint32_t decodedFrame = SpikeDecodeFrameIndex(pixels);
		if (decodedFrame != frameIndex)
		{
			detail = "纹理里的帧序号是 " + std::to_string(decodedFrame) + "，期望 " + std::to_string(frameIndex);
			return false;
		}
		return true;
	}

	// 组一帧 spike-frame（PROTOCOL.md 7.2）：原生哈希 + 七点采样 + 像素 base64。
	std::string SpikeFrameJson(uint32_t frameIndex, std::vector<uint8_t> const& pixels)
	{
		std::string json;
		json.reserve(360000);
		json += "{\"type\":\"spike-frame\",\"frame\":";
		json += std::to_string(frameIndex);
		json += ",\"width\":256,\"height\":256,\"path\":\"cpu-readback\",\"hash\":\"";
		json += SpikeHex8(SpikeHash(pixels));
		json += "\",\"pixels\":\"";
		json += SpikeBase64(pixels.data(), pixels.size());
		json += "\",\"samples\":[";
		for (size_t index = 0; index < kSpikeSamplePointCount; ++index)
		{
			const SpikeSamplePoint& point = kSpikeSamplePoints[index];
			const SpikeRgba value = SpikeAt(pixels, point.x, point.y);
			if (index != 0)
			{
				json += ",";
			}
			json += "{\"name\":\"";
			json += point.name;
			json += "\",\"r\":";
			json += std::to_string(value.r);
			json += ",\"g\":";
			json += std::to_string(value.g);
			json += ",\"b\":";
			json += std::to_string(value.b);
			json += ",\"a\":";
			json += std::to_string(value.a);
			json += "}";
		}
		json += "]}";
		return json;
	}

	std::string ReadSpikeEnv(char const* name)
	{
		char buffer[512] = {};
		const DWORD length = ::GetEnvironmentVariableA(name, buffer, sizeof(buffer));
		return length == 0 ? std::string() : std::string(buffer, length);
	}

	// 读数文件里最后一条 `spikeError=` 标记行的尾巴（带 detail，红态证据用）。
	std::string LastSpikeErrorMarker(char const* logPath)
	{
		regression_log::FlushApplication();
		std::ifstream file(logPath);
		if (!file)
		{
			return std::string();
		}
		std::string line;
		std::string found;
		while (std::getline(file, line))
		{
			const std::size_t at = line.find("spikeError=");
			if (at != std::string::npos)
			{
				found = line.substr(at);
			}
		}
		return found;
	}
}

void TestWebRenderSpike(TestContext& ctx)
{
	auto fail = [](char const* code, castl::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};

	if (!(ctx.backendName == "d3d12") && !(ctx.backendName == "vulkan"))
	{
		fail("E_SPIKE_BACKEND", "本用例只支持 --backend d3d12 或 --backend vulkan（当前 " + ctx.backendName +
			"）：共享纹理/共享图像助手是非绑定面原生代码，双后端各有一份（D3D12 / Vulkan）");
	}
	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_SPIKE_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_SPIKE_HOST", castl::string("托管侧不可用：") + pScriptHost->LastError());
	}

	// 自检开关写错模式名要明确报错，不许静默跑成绿（照 CASCADED_CSHARP_*_SELFTEST 的惯例）。
	const std::string selftest = ReadSpikeEnv("CASCADED_EDITOR_SPIKE_SELFTEST");
	if (!selftest.empty() && selftest != "skip-native-render" && selftest != "hide-canvas" &&
		selftest != "local-red" && selftest != "no-line")
	{
		fail("E_SPIKE_SELFTEST", "未知自检开关 CASCADED_EDITOR_SPIKE_SELFTEST=\"" + selftest +
			"\"（只认 skip-native-render / hide-canvas / local-red / no-line）");
	}
	const bool skipNativeRender = selftest == "skip-native-render";

	// ---- 1. 原生侧正控（2.1）----
	auto* pProvider = ctx.pModuleManager->GetInstance<graphics_backend::IWebRenderSpikeProvider>(
		CANAME("WebRenderSpike"));
	if (pProvider == nullptr)
	{
		fail("E_SPIKE_PROVIDER",
			"取不到 IWebRenderSpikeProvider 实例 \"WebRenderSpike\"（D3D12 后端没登记非绑定接口？）");
	}
	graphics_backend::IWebRenderSpikeSharedTexture* pTexture = pProvider->GetWebRenderSpikeTexture();
	if (pTexture == nullptr)
	{
		fail("E_SPIKE_PROVIDER", "GetWebRenderSpikeTexture 返回空（后端设备未初始化？）");
	}
	if (!pTexture->Create(static_cast<uint32_t>(kSpikeTextureSize), static_cast<uint32_t>(kSpikeTextureSize)))
	{
		fail("E_SPIKE_CREATE", castl::string("创建共享纹理失败：") + pTexture->LastError());
	}
	if (!pTexture->HasSharedHandle())
	{
		fail("E_SPIKE_SHARED_HANDLE", "CreateSharedHandle 之后共享句柄仍为空（HEAP_FLAG_SHARED 没生效？）");
	}

	const size_t spikeByteCount = static_cast<size_t>(kSpikeTextureSize) * kSpikeTextureSize * 4u;
	std::vector<uint8_t> pixels(spikeByteCount, 0);
	std::vector<uint8_t> openedPixels(spikeByteCount, 0);

	if (skipNativeRender)
	{
		// 红态：不启原生渲染。读回的是未渲染的纹理（D3D12 committed resource 默认清零），
		// 原生侧正控必须红 —— 这条判据在缺陷仍在（真的没渲染）时确实会失败。
		if (!pTexture->Readback(pixels.data(), pixels.size()))
		{
			fail("E_SPIKE_READBACK", castl::string("读回未渲染纹理失败：") + pTexture->LastError());
		}
		std::string patternDetail;
		if (SpikePatternOk(pixels, 1, patternDetail))
		{
			fail("E_SPIKE_PATTERN", "自检开关 skip-native-render：原生渲染未启动，特征图案判据本应失败却通过了（红态构造失效）");
		}
		fail("E_SPIKE_PATTERN", "自检开关 skip-native-render（不启原生渲染）：" + patternDetail);
	}

	if (!pTexture->RenderFrame(1))
	{
		fail("E_SPIKE_RENDER", castl::string("渲染第 1 帧失败：") + pTexture->LastError());
	}
	if (!pTexture->Readback(pixels.data(), pixels.size()))
	{
		fail("E_SPIKE_READBACK", castl::string("本设备读回失败：") + pTexture->LastError());
	}
	{
		std::string patternDetail;
		if (!SpikePatternOk(pixels, 1, patternDetail))
		{
			fail("E_SPIKE_PATTERN", patternDetail);
		}
	}
	if (!pTexture->ReadbackViaOpenedHandle(openedPixels.data(), openedPixels.size()))
	{
		fail("E_SPIKE_OPEN_SHARED_HANDLE", castl::string("第二消费者（OpenSharedHandle）读回失败：") +
			pTexture->LastError());
	}
	if (pixels != openedPixels)
	{
		fail("E_SPIKE_SECOND_CONSUMER", "第二消费者读回的字节与本设备读回不一致（同一句柄却是两份像素？）");
	}
	CA_LOG("[渲染原型 测试] 原生侧正控通过：句柄非空 + OpenSharedHandle 第二消费者读回一致 + "
	       "背景绿/中心红/四角/帧序号位匹配（frame=1 hash={}）", SpikeHex8(SpikeHash(pixels)));

	{
		// 帧序号必须真的进像素：帧 2 的整图哈希与帧 1 必须不同（否则"同帧对账"没有物理依据）。
		std::vector<uint8_t> secondFrame(spikeByteCount, 0);
		if (!pTexture->RenderFrame(2))
		{
			fail("E_SPIKE_RENDER", castl::string("渲染第 2 帧失败：") + pTexture->LastError());
		}
		if (!pTexture->Readback(secondFrame.data(), secondFrame.size()))
		{
			fail("E_SPIKE_READBACK", castl::string("第 2 帧读回失败：") + pTexture->LastError());
		}
		std::string patternDetail;
		if (!SpikePatternOk(secondFrame, 2, patternDetail))
		{
			fail("E_SPIKE_PATTERN", patternDetail);
		}
		if (SpikeHash(secondFrame) == SpikeHash(pixels))
		{
			fail("E_SPIKE_FRAME_BITS", "帧 1 与帧 2 的整图哈希相同（帧序号没有进像素）");
		}
		CA_LOG("[渲染原型 测试] 帧序号进像素：帧 1 hash={} / 帧 2 hash={}（不同）",
			SpikeHex8(SpikeHash(pixels)), SpikeHex8(SpikeHash(secondFrame)));
	}

	// ---- 2. 起编辑器服务（原型门控）+ 原型窗（2.2）----
	struct SpikeEnvGuard
	{
		~SpikeEnvGuard()
		{
			::SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL_SELFTEST", nullptr);
			// editor-imgui-shell：UI 门控与捕获间隔（残留会把后续用例拖进 imgui 壳模式或改捕获节奏）。
			::SetEnvironmentVariableA("CASCADED_EDITOR_UI", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
		}
	} envGuard;
	const int port = 18393; // 独立端口：避开 18390 / 18391 / 18392
	::SetEnvironmentVariableA("CASCADED_EDITOR", "1");
	::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE", "web-render");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", std::to_string(port).c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	const std::filesystem::path spikeWebViewData =
		cacore::CascadedTemp::Root() / "cascaded-editor-webview2-spike";
	::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", spikeWebViewData.string().c_str());
	const char* readingsPath = "test_output/web_render_spike_readings.txt";
	std::filesystem::create_directories("test_output");
	{
		std::error_code removeError;
		std::filesystem::remove(readingsPath, removeError);
	}
	::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", readingsPath);

	// 编号 1 = 一个存活窗口（默认 IWindow 表面），编号 2 = 窗口系统；原型窗由托管侧另建。
	auto newWindow = ctx.pWindowSystem->NewWindow(640, 480, "Web Render Spike Host Window");
	auto windowKeepAlive = newWindow.lock();
	if (windowKeepAlive == nullptr)
	{
		fail("E_SPIKE_WINDOW", "IWindowSystem::NewWindow 返回了空弱引用");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowKeepAlive.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);

	const std::string baselineError = pScriptHost->LastError();
	auto pumpFrames = [&](int frames) {
		for (int index = 0; index < frames; ++index)
		{
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	pumpFrames(1);

	// 等运行态：state=running + 全窗控制器 + 导航完成 + 原型页握手（spikePage=1）。
	// 40 秒上限与资产浏览器用例同一口径（环境+控制器+导航 + 页面 JS 加载）。
	HostProbeReadings readings;
	bool ready = false;
	{
		const auto startedAt = std::chrono::steady_clock::now();
		int frames = 0;
		while (true)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 40000.0)
			{
				break;
			}
			++frames;
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			if ((frames % 5) == 0 && ReadEditorReadings(readingsPath, &readings) &&
				readings.Get("state") == "running" && readings.Get("spikeController") == "1" &&
				readings.Get("spikeNav") == "1" && readings.Get("spikePage") == "1")
			{
				ready = true;
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	}
	if (!ready)
	{
		ReadEditorReadings(readingsPath, &readings);
		char detail[768] = {};
		std::snprintf(detail, sizeof(detail),
			"编辑器 40 秒内没有进入原型运行态：state=%s spikeController=%s spikeNav=%s spikePage=%s "
			"spikeNavHttp=%s error=%s；LastError=%s",
			readings.Get("state").c_str(), readings.Get("spikeController").c_str(),
			readings.Get("spikeNav").c_str(), readings.Get("spikePage").c_str(),
			readings.Get("spikeNavHttp").c_str(), readings.Get("error").c_str(), pScriptHost->LastError());
		fail("E_SPIKE_START", detail);
	}
	CA_LOG("[渲染原型 测试] 原型窗启动读数：state={} spikeController={} spikeNav={} spikePage={} "
	       "webview2Version={} port={}",
	       readings.Get("state").c_str(), readings.Get("spikeController").c_str(),
	       readings.Get("spikeNav").c_str(), readings.Get("spikePage").c_str(),
	       readings.Get("webview2Version").c_str(), port);

	// ---- 3. C++ 当 WebSocket 客户端：推帧 → 等同源对账（2.3 / 3.1）----
	WsClient client;
	std::string wsError;
	if (!client.Connect(port, wsError))
	{
		fail("E_SPIKE_WS", wsError);
	}
	{
		std::string welcome;
		if (!client.SendText("{\"type\":\"hello\",\"protocolVersion\":1}", wsError))
		{
			fail("E_SPIKE_WS_SEND", wsError);
		}
		// 收包必须与 Tick 交替：welcome 由**引擎主线程**的 DrainInbound → SendWelcome 发出，若这里一次
		// 阻塞 5 秒等收包，主线程就被钉在 recv 上、服务永远没机会回 welcome（实测：E_SPIKE_WS 接收超时，
		// 读数里 clients=1、spikePage=1）。照 TestEditorAssetBrowser 的握手写法：100ms 超时 + 推一帧。
		const auto startedAt = std::chrono::steady_clock::now();
		for (;;)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 5000.0)
			{
				fail("E_SPIKE_WS", "5 秒内没有收到 welcome（收包与 Tick 已交替，服务仍未回）");
			}
			std::string message;
			std::string receiveError;
			if (client.ReceiveText(message, 100, receiveError))
			{
				welcome = message;
				break;
			}
			if (receiveError.find("超时") == std::string::npos)
			{
				fail("E_SPIKE_WS", "握手期间连接被关闭：" + receiveError);
			}
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
		}
		if (welcome.find("\"type\":\"welcome\"") == std::string::npos)
		{
			fail("E_SPIKE_WS", "握手回包不是 welcome：" + welcome.substr(0, 160));
		}
	}

	const int frameCount = 3;
	for (int frame = 1; frame <= frameCount; ++frame)
	{
		std::vector<uint8_t> framePixels = pixels;
		if (frame > 1)
		{
			if (!pTexture->RenderFrame(static_cast<uint32_t>(frame)))
			{
				fail("E_SPIKE_RENDER", castl::string("渲染第 ") + std::to_string(frame) + " 帧失败：" +
					pTexture->LastError());
			}
			if (!pTexture->Readback(framePixels.data(), framePixels.size()))
			{
				fail("E_SPIKE_READBACK", castl::string("第 ") + std::to_string(frame) + " 帧读回失败：" +
					pTexture->LastError());
			}
			std::string patternDetail;
			if (!SpikePatternOk(framePixels, static_cast<uint32_t>(frame), patternDetail))
			{
				fail("E_SPIKE_PATTERN", patternDetail);
			}
		}
		if (!client.SendText(SpikeFrameJson(static_cast<uint32_t>(frame), framePixels), wsError))
		{
			fail("E_SPIKE_WS_SEND", wsError);
		}
		const auto startedAt = std::chrono::steady_clock::now();
		bool matched = false;
		std::string serviceError;
		while (true)
		{
			pumpFrames(1);
			if (ReadEditorReadings(readingsPath, &readings))
			{
				const std::string code = readings.Get("spikeError");
				if (!code.empty() && code != "-")
				{
					serviceError = code;
					break;
				}
				if (readings.I64("spikeMatched") >= frame)
				{
					matched = true;
					break;
				}
			}
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 15000.0)
			{
				break;
			}
		}
		if (serviceError.empty() && !matched)
		{
			ReadEditorReadings(readingsPath, &readings);
			serviceError = readings.Get("spikeError");
		}
		if (!matched)
		{
			if (!serviceError.empty() && serviceError != "-")
			{
				fail(serviceError.c_str(), castl::string("服务端同源对账判红（读数 spikeError）—— ") +
					LastSpikeErrorMarker(readingsPath));
			}
			fail("E_WEBCANVAS_NOLINE", castl::string("帧 ") + std::to_string(frame) +
				" 发出后 15 秒内既没有 spikeMatched 也没有失败码（缺回传/超时）");
		}
		CA_LOG("[渲染原型 测试] 帧 {} 同源对账通过：hash={} canvas=256x256 path=cpu-readback",
			frame, SpikeHex8(SpikeHash(framePixels)));
	}

	// 收尾读数：匹配帧数、路径字段、WebView2 版本（1.1 的运行时版本来源）。
	ReadEditorReadings(readingsPath, &readings);
	if (readings.I64("spikeMatched") < frameCount)
	{
		fail("E_SPIKE_MATCH_COUNT", "读数 spikeMatched=" + readings.Get("spikeMatched") + "，期望 ≥ " +
			std::to_string(frameCount));
	}
	if (readings.Get("spikePath") != "cpu-readback" || readings.Get("path") != "cpu-readback")
	{
		fail("E_SPIKE_PATH", "读数 spikePath=\"" + readings.Get("spikePath") + "\" / path=\"" +
			readings.Get("path") + "\"，期望都是 cpu-readback");
	}
	if (readings.Get("webview2Version").empty() || readings.Get("webview2Version") == "-")
	{
		fail("E_SPIKE_WEBVIEW2_VERSION", "读数里没有 webview2Version（CoreWebView2Environment.BrowserVersionString 没取到）");
	}

	// ---- 4. 收尾：停服务（控制器关闭先于 hostfxr_close 的关闭路径由 EditorService.Shutdown 走）----
	// 5.4 抓窗加固：三帧对账后服务会主动排一次抓窗（延迟几帧再抓）。这里先多推 10 帧，让那次
	// CapturePreviewAsync 完成并落盘，再停服务 —— 否则停服务先关控制器，抓窗永远拿不到含帧画面。
	pumpFrames(10);
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
	pumpFrames(5);
	client.Close();
	windowKeepAlive->CloseWindow();
	windowKeepAlive.reset();
	ctx.pWindowSystem->UpdateSystem();
	ReadEditorReadings(readingsPath, &readings);
	if (pScriptHost->LastError() != baselineError)
	{
		char detail[512] = {};
		std::snprintf(detail, sizeof(detail), "用例结束之后 LastError 变了（异常穿到宿主？）：%s",
			pScriptHost->LastError());
		fail("E_SPIKE_HOST_ERROR", detail);
	}
	CA_LOG("TestWebRenderSpike 通过：原生侧正控（句柄/二消费者/特征图案）+ 3 帧同源对账"
	       "（帧序号/整图哈希/七点采样/canvas 读数）+ path=cpu-readback + webview2Version={} 全部满足",
	       readings.Get("webview2Version").c_str());
}

// ---- TestCSharpScene（csharp-scene-foundation 3.2，第 19 用例）----
// C# 断言只能在真跑 C# 的台子上执行：`Test/CoreTests` 是纯 C++ 可执行文件（0 个 .cs、无 hostfxr），
// 所以序列化往返 / 失败通道 / 生命周期钩子 / 场景→图翻译全部由托管侧 `SceneProbe` 真跑，
// 打成机器可读读数行（`[托管 读数] probe=scene-idle / scene-format / scene-state`）。
// 本函数判决这些读数，并自己读回离屏捕获的像素（C# 绑定面没有 Readback，像素断言只能在 C++ 侧）。
//
// 夹具期望值在这里**另写一份**（窗口 320x240、3 个实体里 2 个带 MeshRenderer、按同一份着色器分组后
// 2 个 pass（窗口 + 同尺寸离屏）、一个 pass 里 6 个顶点、1 次呈现、背景纯蓝 / 中心纯红、
// 第一个翻译顶点 (-0.25,-0.5,0)、dt 0.125/0.25 秒）—— 与 C# 侧不共享常量表，一份改错不会两边一起绿。
//
// 红态怎么构造（每条判据都能失败）：
//   · 用反射默认序列化生成镜像 → public 字段被 STJ 漏掉 → `rtChecked`/`rtMismatch` 读数不对；
//   · Load 静默补默认值 → `trunc`/`version`/`missingId` 读数变成 `none`；
//   · Host.Tick 不传 dt → `lastDtMicros` 不为 125000 / 250000、`onUpdate` 不涨；
//   · 无活动场景时还调钩子或建图 → `scene-idle` 行里 onStart/onUpdate/renderFrames 不为 0；
//   · 坏着色器路径被静默跳过 → Tick 回值照常递增、LastError 里没有那个路径；
//   · Rotation 应用顺序错或丢失会改变第一顶点读数。
// Standalone because the last phase explicitly shuts down the script host.
// Isolated process: changing the resource root affects SerializeAll for the entire registry.
void TestGeneratedAssetCodecs(TestContext& ctx)
{
    auto host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
    if (!host || !host->IsAvailable()) throw std::runtime_error("asset codecs: host unavailable");
    auto window = ctx.pWindowSystem->NewWindow(320, 240, "Generated asset codecs").lock();
    if (!window) throw std::runtime_error("asset codecs: window unavailable");
    host->SetInterfaceInstance(1, kWindowInstanceName, window.get());
    host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
    auto root = cacore::CascadedTemp::Root() / ("generated-asset-codecs-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(root);
    // Full saves truncate once. Offset updates and later submits preserve other ranges.
    auto io = ctx.pModuleManager->GetInstance<ca_io::IOManager>();
    auto path = (root / "ranges.bin").generic_string();
    auto full = io->WriteBatch(path, ca_io::WriteMode::ReplaceContents);
    full->Write(3, "abc");
    full->SubmitAndWait();
    full->Seek(3);
    full->Write(1, "d");
    full->SubmitAndWait();
    auto update = io->WriteBatch(path);
    update->Seek(1);
    update->Write(1, "x");
    update->SubmitAndWait();
    {
        std::ifstream input(path, std::ios::binary);
        char actual[4];
        if (!input.read(actual, sizeof(actual)) || std::memcmp(actual, "axcd", sizeof(actual)) != 0 ||
            input.peek() != std::char_traits<char>::eof())
            throw std::runtime_error("asset write batch lost an unaffected range");
    }
    io->WriteBatch(path, ca_io::WriteMode::ReplaceContents)->SubmitAndWait();
    if (std::filesystem::file_size(path) != 0) throw std::runtime_error("empty replacement retained bytes");
    auto registry = ctx.pResourceManagingSystem;
    auto previous = registry->GetResourceRootPath();
    registry->SetResourceRootPath(root.generic_string());
    SetEnvironmentVariableA("CASCADED_ASSET_CODEC_TEST", "1");
    auto previousError = std::string(host->LastError());
    int status = host->Tick(0.016);
    auto error = std::string(host->LastError());
    SetEnvironmentVariableA("CASCADED_ASSET_CODEC_TEST", nullptr);
    bool complete = registry->HasResource("legacy.mesh") && std::filesystem::exists(root / "display.asset");
    for (auto path : {"display.asset", "legacy.texture", "legacy.mesh"}) registry->ReleaseResource(path);
    for (auto type : {"game.model-display", "Mesh", "Texture2D"}) registry->UnregisterFactory(type);
    registry->SetResourceRootPath(previous);
    if (status <= 0 || error != previousError || !complete)
    {
        std::snprintf(g_errorDetail, sizeof(g_errorDetail), "asset codec acceptance: Tick=%d complete=%d %s",
            status, static_cast<int>(complete), error.c_str());
        throw std::runtime_error("E_ASSET_CODEC");
    }
}

void TestScopedScriptTasks(TestContext& ctx)
{
    auto require = [](bool condition, const char* message) {
        if (!condition) throw std::runtime_error(message);
    };
    auto host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
    require(host && host->IsAvailable(), "scoped tasks: script host unavailable");
    auto window = ctx.pWindowSystem->NewWindow(320, 240, "Script task scene").lock();
    require(window != nullptr, "scoped tasks: window unavailable");
    host->SetInterfaceInstance(1, kWindowInstanceName, window.get());
    host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
    struct Event
    {
        HANDLE handle;
        explicit Event(const char* suffix)
        {
            const auto name = "CascadedScriptTask" + std::to_string(GetCurrentProcessId()) + suffix;
            handle = CreateEventA(nullptr, FALSE, FALSE, name.c_str());
            if (!handle) throw std::runtime_error("script task test event");
        }
        ~Event() { CloseHandle(handle); }
    } ready("Ready"), stopped("Stopped"), release("Release");
    struct Cleanup
    {
        ~Cleanup()
        {
            SetEnvironmentVariableA("CASCADED_SCOPED_TASK_TEST", nullptr);
            SetEnvironmentVariableA("CASCADED_TASK_PHASE", nullptr);
        }
    } cleanup;
    SetEnvironmentVariableA("CASCADED_SCOPED_TASK_TEST", "1");
    const std::string initialError = host->LastError();
    auto tick = [&](const char* phase) {
        SetEnvironmentVariableA("CASCADED_TASK_PHASE", phase);
        int status = host->Tick(0.016);
        if (status <= 0 || host->LastError() != initialError) throw std::runtime_error(host->LastError());
    };
    auto pixels = [&](bool green) {
        HostProbeReadings state;
        require(ReadHostProbeReadings("test_output/TestScopedScriptTasks.log", "script-task-scene", &state),
                "missing scene task readout");
        auto objects = ResolveProbeObjects(state);
        require(objects.captureImage.IsValid() && state.I64("rendered") == 1, "visible instance count");
        const auto& desc = objects.captureImage.GetExternalManagedTexture()->GetDescriptor();
        std::vector<uint8_t> image(static_cast<size_t>(GetImageByteSize(desc.width, desc.height, ETextureFormat::E_R8G8B8A8_UNORM)));
        ctx.pGPUBackend->WaitIdle();
        auto read = ctx.pGPUBackend->Readback(objects.captureImage, image);
        require(bool(read), "script task readback");
        read->Wait();
        auto center = (size_t(desc.height / 2) * desc.width + desc.width / 2) * 4;
        require(image[center] == (green ? 0 : 255) && image[center+1] == (green ? 255 : 0) &&
                image[center+2] == 0 && image[center+3] == 255 && image[0] == 0 &&
                image[1] == 0 && image[2] == 255, "incorrect task-prepared frame");
        CA_LOG("Script task frame center=({},{},{},{}) visible=1", image[center], image[center+1], image[center+2], image[center+3]);
    };
    for (bool green : {false, true})
    {
        tick(green ? "prepare-green" : "prepare-red");
        require(WaitForSingleObject(ready.handle, 10000) == WAIT_OBJECT_0, "no completion between frames");
        tick(green ? "apply-green" : "apply-red");
        pixels(green);
    }
    tick("fault");
    pixels(true);
    tick("stale");
    pixels(true);
    tick("shutdown");
    std::atomic<bool> returned{false};
    bool observed = false;
    std::thread observer([&] {
        observed = WaitForSingleObject(stopped.handle, 10000) == WAIT_OBJECT_0 && !returned.load();
        SetEvent(release.handle);
    });
    host->Shutdown();
    returned = true;
    observer.join();
    require(observed, "shutdown did not wait for the running callback");
}

void TestCSharpScene(TestContext& ctx)
{
	auto fail = [](char const* code, castl::string const& detail)
	{
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};
	auto requireInt = [&fail](char const* code, char const* field, int64_t actual, int64_t expected)
	{
		if (actual != expected)
		{
			char detail[384] = {};
			std::snprintf(detail, sizeof(detail), "读数 %s = %lld，期望 %lld", field,
			              static_cast<long long>(actual), static_cast<long long>(expected));
			fail(code, detail);
		}
	};
	auto requireText = [&fail](char const* code, char const* field, std::string const& actual,
	                           char const* expected)
	{
		if (actual != expected)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail), "读数 %s = \"%s\"，期望 \"%s\"", field, actual.c_str(),
			              expected);
			fail(code, detail);
		}
	};

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_SCENE_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_SCENE_HOST", castl::string("托管侧不可用：") + pScriptHost->LastError());
	}

	char const* const kLog = "test_output/TestCSharpScene.log";
	// C# 侧 SceneProbe 里另写一份同样的字符串（两边不共享）。
	char const* const kBadShaderPath = "Shaders/Test/csharp_scene_missing_shader";
	constexpr uint32_t kWidth = 320u;
	constexpr uint32_t kHeight = 240u;
	// 2 个带 MeshRenderer 的实体用同一份着色器 → 按着色器分组后只有 1 组 → 每组两个 pass
	// （窗口 + 同尺寸离屏），共 2 个 pass；顶点 = 2 个三角形 × 3 = 6。
	constexpr int64_t kPassCount = 2;
	constexpr int64_t kVertexCount = 6;

	// 宿主绑定的窗口提供**场景窗口的尺寸**：C# 侧按这个尺寸自己 NewWindow（表面带真实句柄）并建同尺寸
	// 离屏捕获目标 —— 所以这里登记一个 320x240 的窗口，像素断言按 320x240 判。
	auto newWindow = ctx.pWindowSystem->NewWindow(static_cast<int>(kWidth), static_cast<int>(kHeight), "C# Scene");
	auto windowKeepAlive = newWindow.lock();
	if (windowKeepAlive == nullptr)
	{
		fail("E_SCENE_HOST", "IWindowSystem::NewWindow 返回了空弱引用");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowKeepAlive.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);

	struct SceneEnvGuard
	{
		~SceneEnvGuard() { ::SetEnvironmentVariableA("CASCADED_CSHARP_SCENE_PROBE", nullptr); ::SetEnvironmentVariableW(L"CASCADED_TEST_TRIANGLE_SCENE", nullptr); }
	} envGuard;
	auto triangleScene = std::filesystem::path(ctx.resourcePath).parent_path() / "Samples/Mesh3D/CAResources/Triangle.scene";
	::SetEnvironmentVariableW(L"CASCADED_TEST_TRIANGLE_SCENE", triangleScene.c_str());
	::SetEnvironmentVariableA("CASCADED_CSHARP_SCENE_PROBE", "1");

	const std::string baselineError = pScriptHost->LastError();

	auto readProbe = [&](char const* probe, HostProbeReadings* out, char const* what)
	{
		if (!ReadHostProbeReadings(kLog, probe, out))
		{
			fail("E_SCENE_READINGS",
			     castl::string("托管读数行 probe=") + probe + " 没有出现在 " + kLog + "（" + what + "）");
		}
	};

	// 读一个离屏目标的背景像素（左上角 1,1）与中心像素，并把整张图写成 PNG 供人工核对。
	auto readPixels = [&](HostProbeReadings const& readings, char const* tag,
	                      std::array<uint8_t, 4>* background, std::array<uint8_t, 4>* center)
	{
		ProbeNativeObjects objects = ResolveProbeObjects(readings);
		if (objects.graph == nullptr)
		{
			fail("E_SCENE_GRAPH", "读数行里的 graphSelf 解析不出一张原生 GPUGraph（图没保留或被提前释放）");
		}
		if (!objects.captureImage.IsValid() || !objects.windowImage.IsValid())
		{
			fail("E_SCENE_TARGET", "图附件的资源引用里解析不出离屏纹理 / 窗口后台缓冲");
		}
        // One project draw per entity. The host presents the completed output separately.
        if (objects.graph->GetRenderPasses().size() != kPassCount)
            fail("E_SCENE_RENDER", "missing project draw or capture pass");
        if (!objects.graph->GetFinalizePass().m_PresentBackBuffers.empty())
            fail("E_SCENE_RENDER", "project graph presented the host window");
		// 每个 pass 的绘制：一条 POSITION + COLOR（步长 24）顶点流、每实体一批，每批绘制 3 个顶点。
		for (auto const& pass : objects.graph->GetRenderPasses())
		{
			for (auto const& batch : pass.GetDrawCallBatches())
			{
				if (batch.m_VertexInputDescs.size() != 1u)
				{
					fail("E_SCENE_STREAM", "绘制批次里的顶点流不止一个");
				}
				auto const& streamDescriptor = batch.m_VertexInputDescs.begin()->second.Get();
				const auto& attributes = streamDescriptor.attributes;
				if (attributes.size() != 2u || attributes[0].semanticName != CANAME("POSITION") ||
					attributes[0].offset != 0u || attributes[1].semanticName != CANAME("COLOR") ||
					attributes[1].offset != 12u || streamDescriptor.stride != 24u)
				{
					char detail[256] = {};
					std::snprintf(detail, sizeof(detail),
					              "顶点流不是 POSITION(0)+COLOR(12)/步长 24：属性 %zu、步长 %u", attributes.size(),
					              streamDescriptor.stride);
					fail("E_SCENE_STREAM", detail);
				}
				if (batch.m_DrawCalls.size() != 1u)
				{
					char detail[256] = {};
					std::snprintf(detail, sizeof(detail), "绘制调用 %zu 个，期望 1 个", batch.m_DrawCalls.size());
					fail("E_SCENE_DRAW", detail);
				}
				const uint32_t drawn = batch.m_DrawCalls[0].GetDrawInfo().vertexCount;
				if (pass.GetDrawCallBatches().size() != 1 || drawn != 3)
				{
					char detail[256] = {};
					std::snprintf(detail, sizeof(detail), "每个实体应绘制一批、每批 3 个顶点。实际顶点数 %u", drawn);
					fail("E_SCENE_DRAW", detail);
				}
			}
		}
		const auto& captureDesc = objects.captureImage.GetExternalManagedTexture()->GetDescriptor();
		if (captureDesc.width != kWidth || captureDesc.height != kHeight)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "离屏目标尺寸 %ux%u，期望 %ux%u", captureDesc.width,
			              captureDesc.height, kWidth, kHeight);
			fail("E_SCENE_TARGET", detail);
		}
		ctx.pGPUBackend->WaitIdle();
		std::vector<uint8_t> pixels(static_cast<size_t>(
			GetImageByteSize(captureDesc.width, captureDesc.height, ETextureFormat::E_R8G8B8A8_UNORM)));
		auto token = ctx.pGPUBackend->Readback(objects.captureImage, pixels);
		if (!token)
		{
			fail("E_SCENE_READBACK", "离屏目标的 Readback 返回空 token");
		}
		token->Wait();
		auto pixelAt = [&pixels, &captureDesc](uint32_t x, uint32_t y)
		{
			const size_t index = (static_cast<size_t>(y) * captureDesc.width + x) * 4u;
			return std::array<uint8_t, 4>{ pixels[index], pixels[index + 1], pixels[index + 2],
				                           pixels[index + 3] };
		};
		*background = pixelAt(1u, 1u);
		*center = pixelAt(captureDesc.width / 2u, captureDesc.height / 2u);
		const castl::string pngPath = castl::string("test_output/TestCSharpScene_") + ctx.backendName + "_" +
			tag + ".png";
		stbi_write_png(pngPath.c_str(), static_cast<int>(captureDesc.width),
		               static_cast<int>(captureDesc.height), 4, pixels.data(),
		               static_cast<int>(captureDesc.width * 4u));
		CA_LOG("TestCSharpScene 像素：tag={} size={}x{} bg=({},{},{},{}) center=({},{},{},{}) png={}", tag,
		       captureDesc.width, captureDesc.height, (*background)[0], (*background)[1], (*background)[2],
		       (*background)[3], (*center)[0], (*center)[1], (*center)[2], (*center)[3], pngPath.c_str());
	};

	// ================= tick 1：零行为读数 + 序列化断言 + 注册新场景 =================
	const int32_t tick1 = pScriptHost->Tick(0.125);
	if (tick1 <= 0)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "Tick(0.125) 回值 %d（探针没有执行）", tick1);
		fail("E_SCENE_TICK", detail);
	}
	if (pScriptHost->LastError() != baselineError)
	{
		char detail[512] = {};
		std::snprintf(detail, sizeof(detail), "tick1 之后 LastError 非空：%s", pScriptHost->LastError());
		fail("E_SCENE_HOST_ERROR", detail);
	}

	HostProbeReadings idle;
	readProbe("scene-idle", &idle, "tick1 注册之前的零行为读数");
	requireInt("E_SCENE_IDLE", "idle.tick", idle.I64("tick"), 1);
	requireInt("E_SCENE_IDLE", "idle.active", idle.I64("active"), 0);
	requireInt("E_SCENE_IDLE", "idle.onStart", idle.I64("onStart"), 0);
	requireInt("E_SCENE_IDLE", "idle.onUpdate", idle.I64("onUpdate"), 0);
	requireInt("E_SCENE_IDLE", "idle.renderFrames", idle.I64("renderFrames"), 0);

	HostProbeReadings format;
	readProbe("scene-format", &format, "序列化往返 / 失败通道读数");
	// 2 个实体 × 26 个字段（id / name / 三个 float3 = 9 / meshRenderer 非空 / shaderPath / color 3 /
	// 顶点 9 + 顶点长度 1）+ 场景级 2 个 = 54：C# 侧漏比一个字段，这个数就会变小。
	requireInt("E_SCENE_ROUNDTRIP", "rtChecked", format.I64("rtChecked"), 54);
	requireInt("E_SCENE_ROUNDTRIP", "rtMismatch", format.I64("rtMismatch"), 0);
	if (format.I64("file1Bytes") <= 100)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "场景文件只有 %lld 字节（空对象？）",
		              static_cast<long long>(format.I64("file1Bytes")));
		fail("E_SCENE_ROUNDTRIP", detail);
	}
	if (format.I64("diffBytes") <= 0)
	{
		fail("E_SCENE_ROUNDTRIP", "改一个 Position 分量再保存，两份文件字节完全相同（字段没真写进文件）");
	}
	requireInt("E_SCENE_ROUNDTRIP", "reloadDeltaMicros", format.I64("reloadDeltaMicros"), 500000);
	requireText("E_SCENE_TRUNC", "trunc", format.Get("trunc"), "SceneFormatException");
	requireText("E_SCENE_VERSION", "version", format.Get("version"), "SceneFormatException");
	requireText("E_SCENE_MISSING_ID", "missingId", format.Get("missingId"), "SceneFormatException");
	requireText("E_SCENE_BAD_TYPE", "badType", format.Get("badType"), "SceneFormatException");
	requireText("E_SCENE_MISSING_VERSION", "missingVersion", format.Get("missingVersion"),
	            "SceneFormatException");
	requireText("E_SCENE_SAVE_IO", "saveIo", format.Get("saveIo"), "IOException");
	requireText("E_SCENE_BAD_RES_LOAD", "badResLoad", format.Get("badResLoad"), "ok");
	requireInt("E_SCENE_BAD_RES_LOAD", "badResEntities", format.I64("badResEntities"), 1);
	requireInt("E_SCENE_KEYS", "keysTotal", format.I64("keysTotal"), 13);
	requireInt("E_SCENE_KEYS", "keysUnknown", format.I64("keysUnknown"), 0);
	// 错误消息必须点名具体问题（不是一句「出错了」）。
	if (!LogContains(kLog, "解析失败"))
	{
		fail("E_SCENE_TRUNC", "截断文件的错误消息没有点名「解析失败」");
	}
	if (!LogContains(kLog, "formatVersion 不支持"))
	{
		fail("E_SCENE_VERSION", "版本 999 的错误消息没有点名 formatVersion 不支持");
	}
	if (!LogContains(kLog, "entities[0].id"))
	{
		fail("E_SCENE_MISSING_ID", "缺 id 的错误消息没有点名 entities[0].id");
	}
	if (!LogContains(kLog, "保存场景失败"))
	{
		fail("E_SCENE_SAVE_IO", "Save 的 IO 失败消息没有点名保存失败与路径");
	}

	HostProbeReadings state1;
	readProbe("scene-state", &state1, "tick1 完成后的场景状态");
	requireInt("E_SCENE_LIFECYCLE", "state1.active", state1.I64("active"), 1);
	requireInt("E_SCENE_LIFECYCLE", "state1.onStart", state1.I64("onStart"), 1);
	requireInt("E_SCENE_LIFECYCLE", "state1.repeatDelta", state1.I64("repeatDelta"), 0);
	requireText("E_SCENE_LIFECYCLE", "state1.startScene", state1.Get("startScene"), "场景甲");
	requireInt("E_SCENE_DT", "state1.lastDtMicros", state1.I64("lastDtMicros"), 125000);
	requireInt("E_SCENE_DT", "state1.onUpdate", state1.I64("onUpdate"), 1);
	requireInt("E_SCENE_RENDER", "state1.renderFrames", state1.I64("renderFrames"), 1);
	requireInt("E_SCENE_RENDER", "state1.entities", state1.I64("entities"), 3);
	requireInt("E_SCENE_RENDER", "state1.rendered", state1.I64("rendered"), 2);
	requireInt("E_SCENE_RENDER", "state1.shaderGroups", state1.I64("shaderGroups"), 1);
	requireInt("E_SCENE_RENDER", "state1.vertices", state1.I64("vertices"), kVertexCount);
	requireInt("E_SCENE_RENDER", "state1.pass", state1.I64("pass"), kPassCount);
	requireInt("E_SCENE_RENDER", "state1.present", state1.I64("present"), 1);
	requireText("E_SCENE_RENDER", "state1.size", state1.Get("size"), "320x240");
	// Transform 真施加到顶点上：Position (0.25,0,0) + Scale 2 → 第一顶点 (-0.25*2+0.25, -0.25*2, 0)。
	// Z 轴 π/2 旋转后，第一顶点为 (.75,-.5,0)。
	requireInt("E_SCENE_TRANSFORM", "state1.v0xMicros", state1.I64("v0xMicros"), 750000);
	requireInt("E_SCENE_TRANSFORM", "state1.v0yMicros", state1.I64("v0yMicros"), -500000);
	requireInt("E_SCENE_TRANSFORM", "state1.v0zMicros", state1.I64("v0zMicros"), 0);
	const std::string freshFirstId = state1.Get("firstEntityId");
	if (freshFirstId.size() != 36)
	{
		fail("E_SCENE_IDENTITY", castl::string("实体 id 不是 36 字符的 uuid 字符串：") + freshFirstId);
	}

	// 像素证据 1：新场景（未经过磁盘）驱动渲染，中心纯红、背景纯蓝。
	{
		std::array<uint8_t, 4> background{};
		std::array<uint8_t, 4> center{};
		readPixels(state1, "fresh", &background, &center);
		const std::array<uint8_t, 4> expectedBackground{ 0, 0, 255, 255 };
		const std::array<uint8_t, 4> expectedCenter{ 255, 0, 0, 255 };
		if (background != expectedBackground || center != expectedCenter)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "像素不符：背景 (%u,%u,%u,%u)、中心 (%u,%u,%u,%u)",
			              background[0], background[1], background[2], background[3], center[0], center[1],
			              center[2], center[3]);
			fail("E_SCENE_PIXEL", detail);
		}
		CA_LOG("TestCSharpScene：新场景渲染中心纯红、背景纯蓝（pass={} present={}）", state1.I64("pass"),
		       state1.I64("present"));
	}

	// ================= tick 2：注销 → 从磁盘 Load → 注册（加载回来的场景同样渲染）=================
	const int32_t tick2 = pScriptHost->Tick(0.25);
	if (tick2 != tick1 + 1)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "Tick(0.25) 回值 %d，期望 %d（上一次 +1）", tick2, tick1 + 1);
		fail("E_SCENE_TICK", detail);
	}
	if (pScriptHost->LastError() != baselineError)
	{
		char detail[512] = {};
		std::snprintf(detail, sizeof(detail), "tick2 之后 LastError 非空：%s", pScriptHost->LastError());
		fail("E_SCENE_HOST_ERROR", detail);
	}
	HostProbeReadings state2;
	readProbe("scene-state", &state2, "tick2 完成后的场景状态（加载回来的场景）");
	requireInt("E_SCENE_RELOAD", "state2.active", state2.I64("active"), 1);
	requireInt("E_SCENE_RELOAD", "state2.onStart", state2.I64("onStart"), 2);
	requireInt("E_SCENE_LIFECYCLE", "state2.onUpdate", state2.I64("onUpdate"), 2);
	requireInt("E_SCENE_DT", "state2.lastDtMicros", state2.I64("lastDtMicros"), 250000);
	requireInt("E_SCENE_RELOAD", "state2.renderFrames", state2.I64("renderFrames"), 2);
	requireInt("E_SCENE_RELOAD", "state2.pass", state2.I64("pass"), kPassCount);
	requireInt("E_SCENE_RELOAD", "state2.rendered", state2.I64("rendered"), 2);
	requireInt("E_SCENE_RELOAD", "state2.vertices", state2.I64("vertices"), kVertexCount);
	if (state2.Get("firstEntityId") != freshFirstId)
	{
		fail("E_SCENE_IDENTITY",
		     castl::string("加载回来的实体 id 与保存前不一致：") + state2.Get("firstEntityId") + " vs " +
		         freshFirstId);
	}
	// 图是否「重建」不由 token 判（对象句柄可能被复用）：结构（2 pass / 1 呈现）由 readPixels 从
	// 原生图上核，内容（顶点与像素）由下面的读数与读回核 —— 这三样任一错都会红。
	requireInt("E_SCENE_RELOAD", "state2.graph", state2.I64("graph") != 0 ? 1 : 0, 1);
	requireInt("E_SCENE_RELOAD", "state2.capture", state2.I64("capture") != 0 ? 1 : 0, 1);
	{
		std::array<uint8_t, 4> background{};
		std::array<uint8_t, 4> center{};
		readPixels(state2, "loaded", &background, &center);
		const std::array<uint8_t, 4> expectedBackground{ 0, 0, 255, 255 };
		const std::array<uint8_t, 4> expectedCenter{ 255, 0, 0, 255 };
		if (background != expectedBackground || center != expectedCenter)
		{
			char detail[256] = {};
			std::snprintf(detail, sizeof(detail), "加载回来的场景像素不符：背景 (%u,%u,%u,%u)、中心 (%u,%u,%u,%u)",
			              background[0], background[1], background[2], background[3], center[0], center[1],
			              center[2], center[3]);
			fail("E_SCENE_PIXEL", detail);
		}
	}
	CA_LOG("TestCSharpScene：保存→清空内存→加载→注册→渲染，中心像素仍是纯红、实体 id 逐字相同");

	// ================= tick 3：坏资源名 → 渲染期明确报错（点名该着色器路径）=================
	// 判据不拿 Tick 回值去比「上一次 +1」（错误码是固定整数，可能撞上巧合同值）：
	// 这里判三件事 —— 报错文本来自 Tick 的异常路径、点名是场景渲染失败、点名了那个着色器路径；
	// 「没有假成功」再由下面 state4 的 renderFrames 不涨兜住（那一帧确实没有提交）。
	const int32_t tick3 = pScriptHost->Tick(0.5);
	const std::string badResourceError = pScriptHost->LastError();
	if (badResourceError.find("Tick 抛异常") == std::string::npos)
	{
		fail("E_SCENE_BAD_RES",
		     castl::string("坏着色器路径没有让 Tick 走异常路径（LastError = ") + badResourceError + "）");
	}
	if (badResourceError.find("Game viewport") == std::string::npos)
	{
		fail("E_SCENE_BAD_RES", castl::string("坏着色器路径的报错没有点名是场景渲染失败：") + badResourceError);
	}
	if (badResourceError.find(kBadShaderPath) == std::string::npos)
	{
		fail("E_SCENE_BAD_RES", castl::string("坏着色器路径的报错没有点名该资源：") + badResourceError);
	}
	CA_LOG("TestCSharpScene：坏资源名在渲染期被明确拒绝（Tick 回值 {}，错误文本点名 {}）", tick3,
	       kBadShaderPath);

	// ================= tick 4：注销 → Tick 回到零行为 =================
	const int32_t tick4 = pScriptHost->Tick(0.5);
	if (tick4 != tick2 + 2)
	{
		char detail[256] = {};
		std::snprintf(detail, sizeof(detail), "注销后的 Tick 回值 %d，期望 %d（恢复正常递增）", tick4,
		              tick2 + 2);
		fail("E_SCENE_UNREGISTER", detail);
	}
	HostProbeReadings state4;
	readProbe("scene-state", &state4, "tick4（注销之后）的场景状态");
	requireInt("E_SCENE_UNREGISTER", "state4.active", state4.I64("active"), 0);
	requireInt("E_SCENE_UNREGISTER", "state4.onStart", state4.I64("onStart"), 3);
	// tick3 的坏资源帧仍然调过一次 OnUpdate（design D5 的顺序：先钩子、后翻译），只是那一帧没提交成功。
	requireInt("E_SCENE_UNREGISTER", "state4.onUpdate", state4.I64("onUpdate"), 3);
	requireInt("E_SCENE_UNREGISTER", "state4.renderFrames", state4.I64("renderFrames"),
	           state2.I64("renderFrames"));
	requireInt("E_SCENE_UNREGISTER", "state4.pass", state4.I64("pass"), 0);
	requireInt("E_SCENE_UNREGISTER", "state4.present", state4.I64("present"), 1);
	CA_LOG("TestCSharpScene 通过：{} 后端序列化往返 / 失败通道 / 生命周期 / 场景渲染像素 / "
	       "坏资源名报错 / 注销零行为 全部满足",
	       ctx.backendName);
}


// ---- TestCSharpResourceFactory（csharp-reverse-interface-binding 8.1，第 20 用例）----
// 反向接口（C# 实现 C++）的消费方验收：C# 工厂/资源经生成的反向代理被 C++ 资源系统调到。
// 判据全部钉死可观测读数：写死期望表（类型名 / 字节 / 失败行为）、句柄报 1001、保活计数精确值、
// HasResource 读数、错误槽上报（不是"文件字节不变"这种空真判据）。
namespace
{
	// 记录型批：把写进来的字节留下来，并数 SubmitAndWait 次数（失败时"没写、没提交"要能断言）。
	class ReverseRecordingBatch final : public ca_io::WBatch
	{
	public:
		bool Write(uint64_t size, void const* source) override
		{
			++Writes;
			if (size > 0u && source != nullptr)
			{
				Bytes.assign(static_cast<unsigned char const*>(source),
				             static_cast<unsigned char const*>(source) + size);
			}
			return true;
		}
		void Seek(uint64_t) override {}
		void SubmitAndWait() override { ++Submits; }
		uint32_t SubmitCount() const override { return Submits; }
		castl::string const& SourcePath() const override { return Path; }

		std::vector<unsigned char> Bytes;
		int Writes = 0;
		uint32_t Submits = 0;
		castl::string Path = "reverse-probe";
	};

	// 读型批：反向 Deserialize 被排除，任何 Read/Submit 都算"进了实现"。
	class ReverseRecordingReader final : public ca_io::IOBatch
	{
	public:
		bool Read(uint64_t, void*) override { ++Reads; return false; }
		void Seek(uint64_t) override {}
		void SubmitAndWait() override { ++Submits; }
		uint32_t SubmitCount() const override { return Submits; }
		castl::string const& SourcePath() const override { return Path; }

		int Reads = 0;
		uint32_t Submits = 0;
		castl::string Path = "reverse-probe-read";
	};

	// C++ 原生工厂对照（钉死期望表的一半）：资源字节 {0x11,0x22,0x33}，类型名 "CppProbe"。
	class NativeProbeResource final : public resource_management::IResource
	{
	public:
		void Serialize(ca_io::WBatch* writer) override
		{
			static unsigned char const kBytes[] = { 0x11, 0x22, 0x33 };
			writer->Write(sizeof(kBytes), kBytes);
			writer->SubmitAndWait();
		}
		void Deserialize(ca_io::IOBatch*) override {}
	};

	class NativeProbeFactory final : public resource_management::IResourceFactory
	{
	public:
		castl::string GetResourceType() const override { return "CppProbe"; }
		resource_management::IResource* Create() override { return new NativeProbeResource(); }
	};

	class ThrowingNativeFactory final : public resource_management::IResourceFactory
	{
	public:
		castl::string GetResourceType() const override { return "CppThrowProbe"; }
		resource_management::IResource* Create() override
		{
			throw resource_management::resource_creation_error("C++ 原生工厂 Create 故意抛出");
		}
	};

	// 读数文件最后一条 `key=value`（阶段机每阶段追加；同名键以最后一次为准）。
	std::string ReadProbeValue(std::filesystem::path const& path, char const* key)
	{
		std::ifstream in(path);
		std::string line;
		std::string value;
		const std::string prefix = std::string(key) + "=";
		while (std::getline(in, line))
		{
			if (!line.empty() && line.back() == '\r')
			{
				line.pop_back();
			}
			if (line.rfind(prefix, 0) == 0)
			{
				value = line.substr(prefix.size());
			}
		}
		return value;
	}

	// 取一张反向函数表：先用 size=0 探长度，再按长度拷出来（表版本用登记表头里的常量）。
	// 返回的指针指向 `storage`，只在本用例内有效。
	template <typename Table>
	Table* FetchReverseTable(cs_script::IScriptHost* host, uint32_t interfaceId,
	                         std::vector<unsigned char>& storage)
	{
		const uint32_t size = host->GetInterfaceApiForTest(interfaceId, nullptr,
		                                                   kBindingInterfaceTableVersion, 0u, nullptr, nullptr);
		if (size == 0u)
		{
			return nullptr;
		}
		storage.assign(size, 0u);
		const uint32_t written = host->GetInterfaceApiForTest(interfaceId, nullptr,
		                                                      kBindingInterfaceTableVersion, size,
		                                                      storage.data(), nullptr);
		if (written != size)
		{
			return nullptr;
		}
		return reinterpret_cast<Table*>(storage.data());
	}
}

void TestCSharpResourceFactory(TestContext& ctx)
{
	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		throw std::runtime_error("IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		throw std::runtime_error(std::string("托管侧不可用：") + pScriptHost->LastError());
	}
	if (ctx.pResourceManagingSystem == nullptr)
	{
		throw std::runtime_error("取不到 ResourceManagingSystem（资源模块没加载成功）");
	}

	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s", detail.c_str());
		CA_LOG("[TestCSharpResourceFactory 失败] {}", detail);
		throw std::runtime_error(code);
	};

	// ---- 探针门控 + 读数文件（守卫负责清理）----
	std::filesystem::path const readings =
		cacore::CascadedTemp::Root() / "cascaded_reverse_resource_probe.txt";
	std::error_code removeError;
	std::filesystem::remove(readings, removeError);
	struct ReverseProbeEnvGuard
	{
		~ReverseProbeEnvGuard()
		{
			::SetEnvironmentVariableA("CASCADED_CSHARP_RESOURCE_PROBE", nullptr);
			::SetEnvironmentVariableA("CASCADED_CSHARP_RESOURCE_PHASE", nullptr);
			::SetEnvironmentVariableA("CASCADED_CSHARP_RESOURCE_READINGS", nullptr);
		}
	} envGuard;
	::SetEnvironmentVariableA("CASCADED_CSHARP_RESOURCE_PROBE", "1");
	::SetEnvironmentVariableA("CASCADED_CSHARP_RESOURCE_READINGS", readings.string().c_str());
	::SetEnvironmentVariableA("CASCADED_CSHARP_RESOURCE_PHASE", "");

	// 全量跑时前面的用例可能留下宿主错误文本；只把本用例新增的错误算失败。
	const std::string baselineError = pScriptHost->LastError();
	auto tick = [&](char const* phase) {
		::SetEnvironmentVariableA("CASCADED_CSHARP_RESOURCE_PHASE", phase);
		pScriptHost->Tick(0.016);
		const std::string hostError = pScriptHost->LastError();
		if (hostError != baselineError)
		{
			fail("E_REVERSE_HOST", std::string("阶段 ") + phase + " 之后宿主 LastError 非空：" + hostError +
				"（读数：" + ReadProbeValue(readings, "probe_error") + "）");
		}
	};
	auto read = [&](char const* key) { return ReadProbeValue(readings, key); };
	auto readU64 = [&](char const* key) -> uint64_t { return std::strtoull(read(key).c_str(), nullptr, 10); };
	auto readInt = [&](char const* key) -> int64_t { return std::strtoll(read(key).c_str(), nullptr, 10); };

	// ---- 反向函数表：**必须用 CSharpHost 那一份**（表里的函数指针）----
	// 句柄表是生成在头里的 inline + 函数级 static ⇒ EXE 与 DLL 各一份。tester 自己 include 的产物
	// 解析到的是 tester.exe 的表，用它会查不到 CSharpHost.dll 创建的句柄（实测：handle=1 但
	// TakeOwnership 返回空）。所以 resolve / release / keepalive 全部走 `GetInterfaceApiForTest`
	// 拿到的表里的函数指针 —— 那才是创建句柄的那个模块。
	std::vector<unsigned char> factoryTableStorage;
	std::vector<unsigned char> resourceTableStorage;
	auto* factoryTable = FetchReverseTable<resource_management__IResourceFactoryApi_v2>(
		pScriptHost, kBindingInterfaceIdresource_management__IResourceFactory, factoryTableStorage);
	auto* resourceTable = FetchReverseTable<resource_management__IResourceApi_v2>(
		pScriptHost, kBindingInterfaceIdresource_management__IResource, resourceTableStorage);
	if (factoryTable == nullptr || resourceTable == nullptr)
	{
		fail("E_REVERSE_TABLE", std::string("取不到反向函数表（") +
			(factoryTable == nullptr ? "IResourceFactory " : "") +
			(resourceTable == nullptr ? "IResource" : "") + "）；登记表 / kBindingPolicies 缺行？");
	}
	if (factoryTable->abi_version != 2u || resourceTable->abi_version != 2u)
	{
		fail("E_REVERSE_TABLE_ABI", "反向函数表的 abi_version 不是 2");
	}

	auto requireKeepAlive = [&](char const* what, bool factory, uint64_t handle,
	                            uint64_t expected) {
		const uint64_t actual = factory ? factoryTable->ReverseKeepAliveCount(handle)
		                                : resourceTable->ReverseKeepAliveCount(handle);
		if (actual != expected)
		{
			fail("E_REVERSE_KEEPALIVE",
			     std::string(what) + "：保活计数是 " + std::to_string(actual) + "，期望 " +
			         std::to_string(expected));
		}
	};

	// ---- ① C# 工厂经 CreateImpl 注册（句柄注册 + 借用指针 + 释放回调）----
	tick("create-factory");
	const std::string factoryType = read("factory_type");
	if (factoryType != "CSharpProbe")
	{
		fail("E_REVERSE_FACTORY_TYPE", "C# 工厂的类型名是 \"" + factoryType + "\"，写死期望 \"CSharpProbe\"");
	}
	const uint64_t factoryHandle = readU64("factory_handle");
	if (factoryHandle == 0u)
	{
		fail("E_REVERSE_FACTORY_HANDLE", "C# CreateImpl 没有返回强句柄（读数 factory_handle=0）");
	}
	if (readU64("factory_keepalive") != 1u)
	{
		fail("E_REVERSE_FACTORY_KEEPALIVE", "工厂注册后保活计数应为 1，实际读数 " + read("factory_keepalive"));
	}
	// 用**创建模块的表**解析句柄：拿到的借用指针就是 CSharpHost 里那个代理。
	resource_management::IResourceFactory* factoryPtr = static_cast<resource_management::IResourceFactory*>(
		factoryTable->ResolveImpl(factoryHandle));
	if (factoryPtr == nullptr)
	{
		fail("E_REVERSE_FACTORY_RESOLVE", "ResolveImpl(句柄) 返回空（句柄查不到代理）");
	}
	ctx.pResourceManagingSystem->RegisterFactory("CSharpProbe", factoryHandle, factoryPtr,
	                                             factoryTable->ReleaseImpl);
	if (!ctx.pResourceManagingSystem->HasFactory("CSharpProbe"))
	{
		fail("E_REVERSE_FACTORY_REGISTER", "RegisterFactory(句柄) 之后 HasFactory 仍是 false");
	}
	resource_management::IResourceFactory* csharpFactory =
		ctx.pResourceManagingSystem->GetFactory("CSharpProbe");
	if (csharpFactory == nullptr || csharpFactory != factoryPtr)
	{
		fail("E_REVERSE_FACTORY_GET", "GetFactory(\"CSharpProbe\") 没有返回同一份工厂（借用指针不符）");
	}
	// 单一所有者不变：强引用仍在创建模块的句柄表里（注册表只持借用指针 + 释放能力），
	// 所以句柄必须**仍可解析到同一个代理**（不是"取走强引用后降级成借用"那条同模块路径）。
	if (factoryTable->ResolveImpl(factoryHandle) != static_cast<void*>(factoryPtr))
	{
		fail("E_REVERSE_FACTORY_HANDLE_KIND", "注册之后同一个句柄解析不到同一个工厂代理");
	}

	// ---- ② 按类型名运行时构造 C# 资源（Create → shared_ptr → RegisterResource，不 Deserialize）----
	const std::string csharpResourcePath = "ReverseProbe/CSharp.res";
	auto csharpResource = ctx.pResourceManagingSystem->CreateResource("CSharpProbe", csharpResourcePath);
	if (!csharpResource)
	{
		fail("E_REVERSE_CREATE", "CreateResource 返回空");
	}
	if (!ctx.pResourceManagingSystem->HasResource(csharpResourcePath))
	{
		fail("E_REVERSE_REGISTER", "CreateResource 之后 HasResource 仍是 false");
	}
	if (ctx.pResourceManagingSystem->GetResource(csharpResourcePath).get() != csharpResource.get())
	{
		fail("E_REVERSE_SAME_INSTANCE", "按路径取回的不是同一个实例");
	}
	tick("after-create");
	const uint64_t resourceHandle = readU64("resource_handle");
	if (resourceHandle == 0u)
	{
		fail("E_REVERSE_RESOURCE_HANDLE", "C# 资源的借用句柄是 0（CreateProxy 没发句柄）");
	}
	requireKeepAlive("资源注册后", false, resourceHandle, 1u);

	// ---- ③ 写路径往返：钉死 {0xDE,0xAD,0xBE,0xEF}，长度 4，copy 返 4 ----
	{
		ReverseRecordingBatch batch;
		csharpResource->Serialize(&batch);
		std::vector<unsigned char> const expected = { 0xDE, 0xAD, 0xBE, 0xEF };
		if (batch.Bytes != expected)
		{
			fail("E_REVERSE_SERIALIZE_BYTES", "写进批的字节不是写死期望 {DE,AD,BE,EF}");
		}
		if (batch.Bytes.size() != 4u)
		{
			fail("E_REVERSE_SERIALIZE_LEN", "写进批的字节数是 " + std::to_string(batch.Bytes.size()) +
				"，期望 4");
		}
		if (batch.Submits != 1u)
		{
			fail("E_REVERSE_SERIALIZE_SUBMIT", "写完之后 SubmitAndWait 次数是 " +
				std::to_string(batch.Submits) + "，期望 1");
		}
	}
	// 反向读被排除：代理抛 1013，且一个字节都不读。
	{
		ReverseRecordingReader reader;
		bool threw = false;
		try
		{
			csharpResource->Deserialize(&reader);
		}
		catch (cascaded_reverse::ReverseBindingError const& error)
		{
			threw = error.Code() == 1013;
			if (!threw)
			{
				// 诊断：跨模块抛过来的对象若布局不一致，`Code()` 会读到错误偏移；`what()` 走虚函数不受
				// 布局影响，所以把两者一起打出来，判"是不是同一个异常"。
				fail("E_REVERSE_DESERIALIZE_CODE", std::string("Deserialize 抛的错误码是 ") +
					std::to_string(error.Code()) + "，what=\"" + error.what() +
					"\"，sizeof=" + std::to_string(sizeof(cascaded_reverse::ReverseBindingError)) +
					"，期望 1013");
			}
		}
		catch (std::exception const& other)
		{
			fail("E_REVERSE_DESERIALIZE_TYPE",
			     std::string("Deserialize 抛的不是 ReverseBindingError：") + other.what());
		}
		if (!threw)
		{
			fail("E_REVERSE_DESERIALIZE", "反向 Deserialize 没有抛 ReverseBindingError");
		}
		if (reader.Reads != 0 || reader.Submits != 0)
		{
			fail("E_REVERSE_DESERIALIZE_IO", "反向 Deserialize 动了批（Reads/Submits 非 0）");
		}
	}

	// ---- ④ Serialize 失败：C# 抛异常 → len 哨兵 → 代理中止（不写不提交）→ 下一次调用上报 1012 ----
	tick("make-serialize-throw");
	const int64_t serializeCallsBeforeFailure = readInt("serialize_calls");
	{
		ReverseRecordingBatch batch;
		csharpResource->Serialize(&batch);   // 第一次：C# 抛异常，代理只落槽、中止
		if (!batch.Bytes.empty() || batch.Submits != 0u)
		{
			fail("E_REVERSE_FAIL_WROTE", "Serialize 失败却写了批（字节数 " +
				std::to_string(batch.Bytes.size()) + "、提交 " + std::to_string(batch.Submits) + "）");
		}
		bool threw = false;
		ReverseRecordingBatch secondCall;
		try
		{
			csharpResource->Serialize(&secondCall);
		}
		catch (cascaded_reverse::ReverseBindingError const& error)
		{
			const std::string text = error.what();
			threw = error.Code() == 1012 && text.find("反向接口") != std::string::npos &&
				text.find("反向资源 Serialize 故意抛出的异常") != std::string::npos;
			if (!threw)
			{
				fail("E_REVERSE_FAIL_REPORT", "下一次调用没有按契约上报（码 " +
					std::to_string(error.Code()) + "，文本 " + text + "）");
			}
		}
		if (!threw)
		{
			fail("E_REVERSE_FAIL_SILENT", "Serialize 失败之后的下一次调用没有抛异常（静默继续）");
		}
	}
	tick("after-throw");
	if (readInt("serialize_calls") != serializeCallsBeforeFailure + 1)
	{
		fail("E_REVERSE_FAIL_CALLS", "C# 覆写调用数不符：失败前 " +
			std::to_string(serializeCallsBeforeFailure) + "，现在是 " + read("serialize_calls") +
			"（期望只多 1 次 —— 中止后的那次调用不许再进 C#）");
	}

	// ---- ⑤ 非注册线程：1005 落槽 + 中止 + C# 覆写 0 次；下次注册线程调用上报 1005 ----
	{
		ReverseRecordingBatch crossThreadBatch;
		std::thread crossThread([&]() { csharpResource->Serialize(&crossThreadBatch); });
		crossThread.join();
		if (!crossThreadBatch.Bytes.empty() || crossThreadBatch.Submits != 0u)
		{
			fail("E_REVERSE_THREAD_WROTE", "非注册线程调用却写了批");
		}
		bool threw = false;
		ReverseRecordingBatch secondCall;
		try
		{
			csharpResource->Serialize(&secondCall);
		}
		catch (cascaded_reverse::ReverseBindingError const& error)
		{
			threw = error.Code() == 1005;
			if (!threw)
			{
				fail("E_REVERSE_THREAD_CODE", "非注册线程之后上报的错误码是 " +
					std::to_string(error.Code()) + "，期望 1005");
			}
		}
		if (!threw)
		{
			fail("E_REVERSE_THREAD_SILENT", "非注册线程调用被静默吞掉（下一次调用没有抛 1005）");
		}
	}
	tick("report-counters-thread");
	if (readInt("serialize_calls") != serializeCallsBeforeFailure + 1)
	{
		fail("E_REVERSE_THREAD_CALLS", "非注册线程竟然进了 C# 覆写（serialize_calls 涨了）");
	}

	// ---- ⑥ Create 失败：抛异常、不注册空、第二次重新调 Create（计数 2）----
	tick("create-failing-factories");
	const uint64_t throwingHandle = readU64("throwing_factory_handle");
	const uint64_t nullHandle = readU64("null_factory_handle");
	if (throwingHandle == 0u || nullHandle == 0u)
	{
		fail("E_REVERSE_FAIL_FACTORY_HANDLE", "失败场景的工厂句柄是 0");
	}
	auto resolveFactory = [&](uint64_t handle) {
		return static_cast<resource_management::IResourceFactory*>(factoryTable->ResolveImpl(handle));
	};
	if (resolveFactory(throwingHandle) == nullptr || resolveFactory(nullHandle) == nullptr)
	{
		fail("E_REVERSE_FAIL_FACTORY_RESOLVE", "失败场景的工厂句柄解析不到代理");
	}
	ctx.pResourceManagingSystem->RegisterFactory("CSharpThrowProbe", throwingHandle,
	                                             resolveFactory(throwingHandle),
	                                             factoryTable->ReleaseImpl);
	ctx.pResourceManagingSystem->RegisterFactory("CSharpNullProbe", nullHandle,
	                                             resolveFactory(nullHandle),
	                                             factoryTable->ReleaseImpl);
	for (int attempt = 1; attempt <= 2; ++attempt)
	{
		const std::string path = "ReverseProbe/Throwing_" + std::to_string(attempt) + ".res";
		bool threw = false;
		try
		{
			ctx.pResourceManagingSystem->CreateResource("CSharpThrowProbe", path);
		}
		catch (resource_management::resource_creation_error const& error)
		{
			threw = std::string(error.what()).find("反向资源 Serialize") == std::string::npos &&
				std::string(error.what()).find("反向工厂 Create 故意抛出的异常") != std::string::npos;
		}
		if (!threw)
		{
			fail("E_REVERSE_CREATE_FAIL_THROW",
			     "第 " + std::to_string(attempt) + " 次 Create 失败没有抛含原始文本的异常");
		}
		if (ctx.pResourceManagingSystem->HasResource(path))
		{
			fail("E_REVERSE_CREATE_FAIL_REGISTER", "Create 失败却把空资源注册进了资源表（路径 " + path + "）");
		}
	}
	{
		const std::string path = "ReverseProbe/Null.res";
		bool threw = false;
		try
		{
			ctx.pResourceManagingSystem->CreateResource("CSharpNullProbe", path);
		}
		catch (resource_management::resource_creation_error const&)
		{
			threw = true;
		}
		if (!threw || ctx.pResourceManagingSystem->HasResource(path))
		{
			fail("E_REVERSE_CREATE_NULL", "Create 返回 null 的场景没有抛异常，或注册了空资源");
		}
	}
	tick("report-counters-create");
	if (readInt("throwing_create_count") != 2)
	{
		fail("E_REVERSE_CREATE_COUNT", "Create 抛异常的工厂被调了 " + read("throwing_create_count") +
			" 次，期望 2（第二次 Load 必须重新调 Create）");
	}
	if (readInt("null_create_count") != 1)
	{
		fail("E_REVERSE_CREATE_NULL_COUNT", "Create 返回 null 的工厂调用次数是 " +
			read("null_create_count") + "，期望 1");
	}
	// 未注册类型：明确报错，不静默返回空。
	{
		bool threw = false;
		try
		{
			ctx.pResourceManagingSystem->CreateResource("NoSuchFactoryType", "ReverseProbe/None.res");
		}
		catch (resource_management::resource_creation_error const& error)
		{
			threw = std::string(error.what()).find("未注册") != std::string::npos;
		}
		if (!threw)
		{
			fail("E_REVERSE_CREATE_UNREGISTERED", "未注册的类型没有明确报错");
		}
	}

	// ---- ⑦ C++ 原生工厂对照（钉死期望表逐项核）----
	{
		auto nativeFactory = castl::shared_ptr<resource_management::IResourceFactory>(
			new NativeProbeFactory(), [](resource_management::IResourceFactory* released) { delete released; });
		ctx.pResourceManagingSystem->RegisterFactory("CppProbe", nativeFactory);
		auto nativeResource = ctx.pResourceManagingSystem->CreateResource("CppProbe", "ReverseProbe/Cpp.res");
		if (!nativeResource)
		{
			fail("E_REVERSE_CPP_CREATE", "C++ 原生工厂 Create 返回空");
		}
		ReverseRecordingBatch batch;
		nativeResource->Serialize(&batch);
		std::vector<unsigned char> const expected = { 0x11, 0x22, 0x33 };
		if (batch.Bytes != expected)
		{
			fail("E_REVERSE_CPP_BYTES", "C++ 原生资源的字节与写死期望 {11,22,33} 不符");
		}
		if (nativeFactory->GetResourceType() != "CppProbe" ||
			csharpFactory->GetResourceType() != "CSharpProbe")
		{
			fail("E_REVERSE_COMPARE_TYPE", "C++/C# 工厂的 GetResourceType 与写死期望不符");
		}
		// 失败行为两边都抛异常（C++ 原生直接抛；C# 经桥转码）。
		auto throwingNative = castl::shared_ptr<resource_management::IResourceFactory>(
			new ThrowingNativeFactory(), [](resource_management::IResourceFactory* released) { delete released; });
		ctx.pResourceManagingSystem->RegisterFactory("CppThrowProbe", throwingNative);
		bool cppThrew = false;
		try
		{
			ctx.pResourceManagingSystem->CreateResource("CppThrowProbe", "ReverseProbe/CppThrow.res");
		}
		catch (resource_management::resource_creation_error const&)
		{
			cppThrew = true;
		}
		if (!cppThrew)
		{
			fail("E_REVERSE_CPP_THROW", "C++ 原生工厂 Create 抛异常没有被转成 resource_creation_error");
		}
	}

	// ---- ⑧ 寿命两档：C# Dispose 只掉借用一份（句柄 1001 + 按路径同一实例 + 计数不归零）----
	tick("dispose-resource");
	if (readInt("dispose_code") != 0)
	{
		fail("E_REVERSE_DISPOSE_CODE", "C# 第一次 Dispose 返回 " + read("dispose_code") + "，期望 0");
	}
	if (readInt("dispose_again_code") != 1001)
	{
		fail("E_REVERSE_DISPOSE_AGAIN", "C# 第二次 Dispose 返回 " + read("dispose_again_code") +
			"，期望 1001（double-free 守卫）");
	}
	if (readU64("resource_keepalive_after_dispose") != 1u)
	{
		fail("E_REVERSE_DISPOSE_KEEPALIVE", "Dispose 之后保活计数是 " +
			read("resource_keepalive_after_dispose") + "，期望仍是 1（注册表还持有）");
	}
	requireKeepAlive("C# Dispose 之后（注册表仍持）", false, resourceHandle, 1u);
	if (ctx.pResourceManagingSystem->GetResource(csharpResourcePath).get() != csharpResource.get())
	{
		fail("E_REVERSE_DISPOSE_INSTANCE", "C# Dispose 之后按路径取回的不是同一个实例");
	}
	// 注册表释放 → 代理析构 → releaseUser → 托管 GCHandle.Free → 计数归零。
	csharpResource.reset();
	if (!ctx.pResourceManagingSystem->ReleaseResource(csharpResourcePath))
	{
		fail("E_REVERSE_RELEASE_RESOURCE", "ReleaseResource 返回 false");
	}
	tick("report-resource-keepalive");
	requireKeepAlive("注册表释放之后", false, resourceHandle, 0u);

	// ---- ⑨ 工厂替换（supersede）：旧 C# 工厂在替换时释放 → 保活归零 ----
	// 注册表持的是借用指针，所以"替换"就是注册表调 release(旧句柄) → CSharpHost 里代理析构 →
	// releaseUser → GCHandle.Free。tester 自己不再持有任何拷贝（GetFactory 返回借用指针）。
	{
		auto replacement = castl::shared_ptr<resource_management::IResourceFactory>(
			new NativeProbeFactory(), [](resource_management::IResourceFactory* released) { delete released; });
		ctx.pResourceManagingSystem->RegisterFactory("CSharpProbe", replacement);
		requireKeepAlive("工厂被替换之后（旧 C# 工厂）", true, factoryHandle, 0u);
	}
	tick("dispose-factory");
	// 工厂已经被替换（注册表放掉了唯一强引用 → 代理析构 → 句柄已按代际失效）：两次 Dispose 都必须是
	// 1001 —— 这正是"句柄失效可观测"的另一面；0 只可能出现在"注册表还持有时主动 Dispose"那条路，
	// 而那条路之后每帧都可能再调工厂，Free 掉托管对象会变成悬空，本用例不走。
	if (readInt("factory_dispose_code") != 1001 || readInt("factory_dispose_again_code") != 1001)
	{
		fail("E_REVERSE_FACTORY_DISPOSE", "工厂被替换之后 Dispose 两次的返回码是 " +
			read("factory_dispose_code") + " / " + read("factory_dispose_again_code") +
			"，期望 1001 / 1001（句柄已失效且幂等）");
	}

	// ---- ⑩ 计数清零与收尾：注册表里的东西都放掉，下一用例从干净状态开始 ----
	{
		bool erased = ctx.pResourceManagingSystem->UnregisterFactory("CSharpProbe");
		erased = ctx.pResourceManagingSystem->UnregisterFactory("CppProbe") || erased;
		erased = ctx.pResourceManagingSystem->UnregisterFactory("CSharpThrowProbe") || erased;
		erased = ctx.pResourceManagingSystem->UnregisterFactory("CSharpNullProbe") || erased;
		erased = ctx.pResourceManagingSystem->UnregisterFactory("CppThrowProbe") || erased;
		if (!erased)
		{
			fail("E_REVERSE_CLEANUP", "一个工厂都没注销成功（注册表状态不对劲）");
		}
	}
	ctx.pResourceManagingSystem->ReleaseResource("ReverseProbe/Cpp.res");
	CA_LOG("TestCSharpResourceFactory 通过：C# 工厂注册（句柄）→ Create 造 C# 资源 → 写路径往返 "
	       "{DE,AD,BE,EF}（长度 4）→ Deserialize 拒（1013）→ Serialize 失败上报（1012）→ 非注册线程拒"
	       "（1005）→ Create 失败不注册空（HasResource=false、计数 2）→ C++ 原生工厂对照 → 寿命两档"
	       "（Dispose 1001 + 同一实例 + 计数 1→0）");
}

// ---- TestCSharpImporter（resource-importer-refactor 4.2，第 21 用例）----
// 导入器（**拉取式**）的消费方验收：C# 实现 `ResourceImporter` + `ResourceImporterProductions`，
// 管线 `ScanSourceDirectory` 逐条拉取产出 → 包 `shared_ptr(ptr, delete)` → 先 `ReleaseResource`
// 再 `RegisterResource`（重导入替换）→ `SerializeAll` 无条件落盘；外加**导入器级字节对拍**：
// 着色器导入器产出的 `ShaderLibrary` 序列化字节与改动前（2026-11-22 20:02 的 tester 运行）逐字节相同。
//
// 侧别（design D8）：C# 资源的 `Deserialize` 是 `CA_BIND_SKIP`（代理抛 1013），所以这里只验
// "写 + 注册 + GetResource 同一实例"；**加载回读只对 C++ 对照资源**（ContrastResource 手写
// Deserialize，走 `GetOrLoadResource` 真读盘）。
//
// 红态怎么构造：让管线回到 `get_or_create` 式注册（重导入留旧库）、把 `SerializeAll` 挪回早退之后、
// 让 C# 的 `NextResource` 不交新对象、或让导入器自己调注册表 —— 对应断言各自会变红。
namespace
{
	// C++ 对照资源：Serialize 写 4 字节 int32、Deserialize 读回来（手写，不经 CodeGen）。
	class ContrastResource final : public resource_management::IResource
	{
	public:
		static constexpr int32_t kValue = 20261122;
		int32_t Value = 0;

		void Serialize(ca_io::WBatch* writer) override
		{
			writer->Write(sizeof(Value), &Value);
			writer->SubmitAndWait();
		}
		void Deserialize(ca_io::IOBatch* reader) override
		{
			// 读是**排队**的（`IOBatchImpl::Read` 只把目的地指针追加进批，字节在 `SubmitAndWait` 里
			// 才落地 —— 流式来源问不到剩余长度，生成代码也是直接读进成员）。所以这里必须**读进成员**、
			// 提交之后再判失败：读进局部变量再赋值会拿到提交前的初始值（实测读回 0）。
			Value = 0;
			if (!reader->Read(sizeof(Value), &Value))
			{
				Value = 0;
				throw ca_io::io_error("ContrastResource 反序列化读失败（对照资源应当读得回来）");
			}
			reader->SubmitAndWait();
		}
	};

	class ContrastProductions final : public resource_management::ResourceImporterProductions
	{
	public:
		explicit ContrastProductions(resource_management::IResource* resource) : m_Resource(resource) {}
		bool HasNext() override { return m_Resource != nullptr; }
		castl::string NextPath() override { return kContrastPath; }
		resource_management::IResource* NextResource() override
		{
			resource_management::IResource* produced = m_Resource;
			m_Resource = nullptr;
			return produced;
		}

		static constexpr char const* kContrastPath = "CSharpProbe/Contrast.res";

	private:
		resource_management::IResource* m_Resource = nullptr;
	};

	// C++ 对照导入器：**声明自己的源根**（一个不存在的目录），用来验"源目录不存在也不早退"：
	// 管线的早退修就是"不管源在不在，产出照样注册、SerializeAll 照样跑"。
	class ContrastImporter final : public resource_management::ResourceImporter
	{
	public:
		castl::string GetTags() const override { return "Cpp;Contrast"; }
		castl::string GetSourceDirectory() const override { return "<declared-source-does-not-exist>"; }
		castl::string GetDestDirectory() const override { return castl::string(); }
		resource_management::ResourceImporterProductions* Produce() override
		{
			auto* resource = new ContrastResource();
			resource->Value = ContrastResource::kValue;
			return new ContrastProductions(resource);
		}
	};

	// 通用测试工程的 15 个模块。网格示例的两个模块只在显式选择样例时导入。
	constexpr char const* kVulkanShaderLibrarySha256 =
		"0f83c8a6bc1c003d48374a92269275336a0327cb4d84eab91a3e7ea63e0ea26b";
	constexpr char const* kD3D12ShaderLibrarySha256 =
		"82469d12393a73f16f7aaadaca12b44908f9cbc77ba861bb81d8e9a47823b647";

	bool ReadWholeFileBytes(std::filesystem::path const& path, std::vector<unsigned char>* bytes)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in)
		{
			return false;
		}
		bytes->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
		return true;
	}

	// 文件内容的 SHA-256（十六进制小写）：与 `cahash::sha256_hash::result_type::toString()` 同口径。
	std::string HashFileHex(std::filesystem::path const& path)
	{
		std::vector<unsigned char> bytes;
		if (!ReadWholeFileBytes(path, &bytes) || bytes.empty())
		{
			return std::string();
		}
		cahash::sha256_hash::result_type const digest =
			cahash::getHash<cahash::sha256_hash>(bytes.data(), bytes.size());
		return digest.toString();
	}
}

void TestCSharpImporter(TestContext& ctx)
{
	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		throw std::runtime_error("IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		throw std::runtime_error(std::string("托管侧不可用：") + pScriptHost->LastError());
	}
	if (ctx.pResourceManagingSystem == nullptr)
	{
		throw std::runtime_error("取不到 ResourceManagingSystem（资源模块没加载成功）");
	}
	if (ctx.pImportingSystem == nullptr)
	{
		throw std::runtime_error("取不到 ResourceImportingSystem（资源模块没加载成功）");
	}

	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s", detail.c_str());
		CA_LOG("[TestCSharpImporter 失败] {}", detail);
		throw std::runtime_error(code);
	};

	// ---- ⓪ 导入器级字节对拍（着色器导入器；本后端）----
	// 启动时那一次 ScanSourceDirectory 已经把着色器库序列化到 `<assetPath>/<后端>ShaderLibrary.shLib`。
	{
		const bool vulkan = ctx.backendName == "vulkan";
		const std::filesystem::path shaderLibraryPath =
			std::filesystem::path(ctx.assetPath.c_str()) /
			(vulkan ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
		const std::string actual = HashFileHex(shaderLibraryPath);
		const std::string expected = vulkan ? kVulkanShaderLibrarySha256 : kD3D12ShaderLibrarySha256;
		if (actual.empty())
		{
			fail("E_IMPORTER_SHLIB_MISSING",
			     "着色器库文件不存在或为空：" + shaderLibraryPath.string() +
			         "（导入器没有产出 / 没有落盘）");
		}
		if (actual != expected)
		{
			fail("E_IMPORTER_SHLIB_BYTES",
			     "导入器产出的 ShaderLibrary 序列化字节与改动前不一致：实际 " + actual + "，期望 " +
			         expected + "（文件 " + shaderLibraryPath.string() + "）");
		}
		CA_LOG("导入器级字节对拍通过（{}）：{} = {}（与改动前逐字节相同）", ctx.backendName,
		       shaderLibraryPath.filename().string(), actual);
	}

	// ---- 探针门控 + 读数文件（守卫负责清理）----
	const std::filesystem::path readings =
		cacore::CascadedTemp::Root() / "cascaded_csharp_importer_probe.txt";
	std::error_code removeError;
	std::filesystem::remove(readings, removeError);
	struct ImporterProbeEnvGuard
	{
		~ImporterProbeEnvGuard()
		{
			::SetEnvironmentVariableA("CASCADED_CSHARP_IMPORTER_PROBE", nullptr);
			::SetEnvironmentVariableA("CASCADED_CSHARP_IMPORTER_PHASE", nullptr);
			::SetEnvironmentVariableA("CASCADED_CSHARP_IMPORTER_READINGS", nullptr);
			::SetEnvironmentVariableA("CASCADED_CSHARP_IMPORTER_SOURCE", nullptr);
		}
	} envGuard;
	::SetEnvironmentVariableA("CASCADED_CSHARP_IMPORTER_PROBE", "1");
	::SetEnvironmentVariableA("CASCADED_CSHARP_IMPORTER_READINGS", readings.string().c_str());
	::SetEnvironmentVariableA("CASCADED_CSHARP_IMPORTER_PHASE", "");
	::SetEnvironmentVariableA("CASCADED_CSHARP_IMPORTER_SOURCE", ctx.resourcePath.c_str());

	const std::string baselineError = pScriptHost->LastError();
	auto tick = [&](char const* phase) {
		::SetEnvironmentVariableA("CASCADED_CSHARP_IMPORTER_PHASE", phase);
		pScriptHost->Tick(0.016);
		const std::string hostError = pScriptHost->LastError();
		if (hostError != baselineError)
		{
			fail("E_IMPORTER_HOST", std::string("阶段 ") + phase + " 之后宿主 LastError 非空：" +
				hostError + "（读数：" + ReadProbeValue(readings, "probe_error") + "）");
		}
	};
	auto read = [&](char const* key) { return ReadProbeValue(readings, key); };
	auto readU64 = [&](char const* key) -> uint64_t { return std::strtoull(read(key).c_str(), nullptr, 10); };
	auto readInt = [&](char const* key) -> int64_t { return std::strtoll(read(key).c_str(), nullptr, 10); };

	// ---- 反向函数表：**必须用 CSharpHost 那一份**（句柄表是 EXE/DLL 各一份）----
	std::vector<unsigned char> importerTableStorage;
	std::vector<unsigned char> productionsTableStorage;
	std::vector<unsigned char> resourceTableStorage;
	auto* importerTable = FetchReverseTable<resource_management__ResourceImporterApi_v2>(
		pScriptHost, kBindingInterfaceIdresource_management__ResourceImporter, importerTableStorage);
	auto* productionsTable = FetchReverseTable<resource_management__ResourceImporterProductionsApi_v2>(
		pScriptHost, kBindingInterfaceIdresource_management__ResourceImporterProductions,
		productionsTableStorage);
	auto* resourceTable = FetchReverseTable<resource_management__IResourceApi_v2>(
		pScriptHost, kBindingInterfaceIdresource_management__IResource, resourceTableStorage);
	if (importerTable == nullptr || productionsTable == nullptr || resourceTable == nullptr)
	{
		fail("E_IMPORTER_TABLE", std::string("取不到反向函数表（") +
			(importerTable == nullptr ? "ResourceImporter " : "") +
			(productionsTable == nullptr ? "ResourceImporterProductions " : "") +
			(resourceTable == nullptr ? "IResource " : "") + "）；登记表 / kBindingPolicies 缺行？");
	}
	if (importerTable->abi_version != 2u || productionsTable->abi_version != 2u ||
		resourceTable->abi_version != 2u)
	{
		fail("E_IMPORTER_TABLE_ABI", "反向函数表的 abi_version 不是 2");
	}
	auto requireKeepAlive = [&](char const* what, uint64_t handle, uint64_t expected) {
		const uint64_t actual = resourceTable->ReverseKeepAliveCount(handle);
		if (actual != expected)
		{
			fail("E_IMPORTER_KEEPALIVE", std::string(what) + "：保活计数是 " +
				std::to_string(actual) + "，期望 " + std::to_string(expected));
		}
	};

	// ---- ① C# 导入器经 CreateImpl 注册（强句柄 → ResolveImpl 借用指针 → AddImporter）----
	tick("create-importer");
	const uint64_t importerHandle = readU64("importer_handle");
	if (importerHandle == 0u)
	{
		fail("E_IMPORTER_HANDLE", "C# 导入器 CreateImpl 没有返回强句柄（读数 importer_handle=0）");
	}
	if (read("importer_tags") != "CSharp;Probe")
	{
		fail("E_IMPORTER_TAGS", "C# 导入器的 GetTags 是 \"" + read("importer_tags") +
			"\"，写死期望 \"CSharp;Probe\"");
	}
	if (read("importer_base_type") != "ResourceImporterBase")
	{
		fail("E_IMPORTER_BASE", "C# 导入器的反向基类名是 \"" + read("importer_base_type") +
			"\"，期望 \"ResourceImporterBase\"");
	}
	if (readU64("importer_keepalive") != 1u)
	{
		fail("E_IMPORTER_KEEPALIVE_CREATE", "导入器注册后保活计数应为 1，实际读数 " +
			read("importer_keepalive"));
	}
	resource_management::ResourceImporter* csharpImporter =
		static_cast<resource_management::ResourceImporter*>(importerTable->ResolveImpl(importerHandle));
	if (csharpImporter == nullptr)
	{
		fail("E_IMPORTER_RESOLVE", "ResolveImpl(导入器句柄) 返回空（句柄查不到代理）");
	}
	// 导入器列表在测试返回后仍持有这些指针：对照导入器放函数级 static（进程寿命），
	// C# 导入器的强句柄在 CSharpHost 的句柄表里（本用例不释放它）。
	static ContrastImporter s_contrastImporter;
	ctx.pImportingSystem->AddImporter(csharpImporter);
	ctx.pImportingSystem->AddImporter(&s_contrastImporter);

	// ---- ② 第一次扫描：同一导入器实例产两条（非 1:1）----
	const std::string pathA = "CSharpProbe/Imported_A.res";
	const std::string pathB = "CSharpProbe/Imported_B.res";
	ctx.pImportingSystem->ScanSourceDirectory(ctx.resourcePath);
	tick("after-first-scan");
	if (readInt("produce_count") != 1)
	{
		fail("E_IMPORTER_PRODUCE_COUNT", "第一次扫描后导入器的 Produce 调用次数是 " +
			read("produce_count") + "，期望 1");
	}
	// 迭代器在扫描结束后必须已析构：C# 那边的保活计数归 0（代理析构 → releaseUser → GCHandle.Free）。
	if (readU64("round1_productions_keepalive") != 0u)
	{
		fail("E_IMPORTER_PRODUCTIONS_LIFETIME", "第一次扫描结束后产出迭代器的保活计数是 " +
			read("round1_productions_keepalive") + "，期望 0（迭代器应由管线析构）");
	}
	if (!ctx.pResourceManagingSystem->HasResource(pathA) ||
		!ctx.pResourceManagingSystem->HasResource(pathB))
	{
		fail("E_IMPORTER_REGISTER", "同一导入器产出的两条路径没有都注册（HasResource 有假）");
	}
	auto firstA = ctx.pResourceManagingSystem->GetResource(pathA);
	auto firstB = ctx.pResourceManagingSystem->GetResource(pathB);
	if (!firstA || !firstB)
	{
		fail("E_IMPORTER_GET", "两条产出按路径取回有空的");
	}
	if (firstA.get() == firstB.get())
	{
		fail("E_IMPORTER_ONE_RESOURCE", "两条路径取回的是同一个对象（不是真正的非 1:1）");
	}
	const uint64_t round1HandleA = readU64("round1_handle_a");
	const uint64_t round1HandleB = readU64("round1_handle_b");
	if (round1HandleA == 0u || round1HandleB == 0u)
	{
		fail("E_IMPORTER_RESOURCE_HANDLE", "C# 资源没有借用句柄（CreateProxy 没发句柄）");
	}
	requireKeepAlive("第一条 C# 资源注册后", round1HandleA, 1u);
	requireKeepAlive("第二条 C# 资源注册后", round1HandleB, 1u);
	// 写路径：C++ 侧调 Serialize 收字节（不验回读 —— C# 资源的 Deserialize 是 1013）。
	{
		ReverseRecordingBatch batchA;
		firstA->Serialize(&batchA);
		std::vector<unsigned char> const expectedA = { 0xC5, 0x01 };
		if (batchA.Bytes != expectedA)
		{
			fail("E_IMPORTER_BYTES_A", "第一条 C# 资源的写字节不是写死期望 {C5,01}");
		}
		ReverseRecordingBatch batchB;
		firstB->Serialize(&batchB);
		std::vector<unsigned char> const expectedB = { 0xC5, 0x02 };
		if (batchB.Bytes != expectedB)
		{
			fail("E_IMPORTER_BYTES_B", "第二条 C# 资源的写字节不是写死期望 {C5,02}");
		}
	}
	// 落盘：SerializeAll 已经把两条 C# 资源写进资源根（导入器不写盘，管线写的）。
	{
		auto requireFileBytes = [&](std::string const& relative, std::vector<unsigned char> const& expected) {
			std::vector<unsigned char> actual;
			const std::filesystem::path file = std::filesystem::path(ctx.assetPath.c_str()) / relative;
			if (!ReadWholeFileBytes(file, &actual))
			{
				fail("E_IMPORTER_FILE_MISSING", "产出没有落盘：" + file.string());
			}
			if (actual != expected)
			{
				fail("E_IMPORTER_FILE_BYTES", "落盘字节与写死期望不符：" + file.string());
			}
		};
		requireFileBytes(pathA, { 0xC5, 0x01 });
		requireFileBytes(pathB, { 0xC5, 0x02 });
	}
	// C++ 对照资源也在这一轮注册并落盘（它声明的源根不存在 —— 源目录不存在不影响落盘）。
	if (!ctx.pResourceManagingSystem->HasResource(ContrastProductions::kContrastPath))
	{
		fail("E_IMPORTER_CONTRAST_REGISTER", "C++ 对照导入器的产出没有注册");
	}
	if (!std::filesystem::exists(std::filesystem::path(ctx.assetPath.c_str()) /
	                             ContrastProductions::kContrastPath))
	{
		fail("E_IMPORTER_CONTRAST_FILE", "C++ 对照导入器的产出没有落盘");
	}

	// ---- ③ 第二次扫描（传入一个**不存在**的源目录）：不早退、仍有产出、且重导入替换 ----
	// 记下第一轮的裸地址（只用来做"第二轮不是同一对象"的比较），再**放掉本地 shared_ptr**：
	// 注册表是唯一强所有者 —— 本地再持一份会让旧代理活到用例结束，重导入替换的"旧对象被释放 /
	// 保活归 0"两条判据就永远看不到 0。
	resource_management::IResource* const firstARaw = firstA.get();
	resource_management::IResource* const firstBRaw = firstB.get();
	firstA.reset();
	firstB.reset();
	{
		const std::filesystem::path missingRoot =
			std::filesystem::path(ctx.assetPath.c_str()) / "__no_such_source_directory__";
		ctx.pImportingSystem->ScanSourceDirectory(missingRoot.string());
	}
	tick("after-second-scan");
	if (readInt("produce_count") != 2)
	{
		fail("E_IMPORTER_PRODUCE_COUNT_2", "第二次扫描后导入器的 Produce 调用次数是 " +
			read("produce_count") + "，期望 2（早退会让它仍是 1）");
	}
	if (readInt("round2_is_new_a") != 1 || readInt("round2_is_new_b") != 1)
	{
		fail("E_IMPORTER_NEW_OBJECTS", "第二次扫描交出的不是新对象（C# 侧 ReferenceEquals 判同）");
	}
	auto secondA = ctx.pResourceManagingSystem->GetResource(pathA);
	auto secondB = ctx.pResourceManagingSystem->GetResource(pathB);
	if (!secondA || !secondB)
	{
		fail("E_IMPORTER_REGISTER_2", "重导入之后按路径取回有空的");
	}
	if (secondA.get() == firstARaw || secondB.get() == firstBRaw)
	{
		fail("E_IMPORTER_REPLACE", "重导入替换没有生效：消费者还拿到旧对象（get_or_create 式静默留旧）");
	}
	const uint64_t round2HandleA = readU64("round2_handle_a");
	const uint64_t round2HandleB = readU64("round2_handle_b");
	if (round2HandleA == 0u || round2HandleB == 0u || round2HandleA == round1HandleA)
	{
		fail("E_IMPORTER_RESOURCE_HANDLE_2", "第二条 C# 资源的借用句柄不对（0 或复用了旧句柄）");
	}
	requireKeepAlive("重导入之后的第一条 C# 资源", round2HandleA, 1u);
	// 旧代理在替换时被放掉：判据是**旧借用句柄按代际失效**（两个旧句柄都必须 1001）。
	// 这里 MUST NOT 用"旧句柄的保活计数 == 0"当判据：`ReverseKeepAliveCount` 只按句柄里的**槽位下标**
	// 查表（代际只用来判失效），旧槽位可能已被第二轮的新代理复用 —— 实测旧 A 读到 1（槽位被 B2 复用）、
	// 旧 B 读到 0。`ReleaseImpl(旧句柄) == 1001` 靠代际判定，槽位复用也成立；若旧代理还活着，
	// 同一句柄的 ReleaseImpl 会真的把它退役并返回 0 ⇒ 断言变红。
	if (resourceTable->ReleaseImpl(round1HandleA) != 1001 ||
		resourceTable->ReleaseImpl(round1HandleB) != 1001)
	{
		fail("E_IMPORTER_OLD_RELEASE",
		     "旧资源句柄没有按代际失效（重复释放应 1001；旧代理可能没被替换释放）");
	}
	// 源目录不存在也落盘：两次扫描之后 C++ 对照资源仍在注册、文件仍在。
	if (!ctx.pResourceManagingSystem->HasResource(ContrastProductions::kContrastPath))
	{
		fail("E_IMPORTER_CONTRAST_2", "第二次扫描（源目录不存在）之后 C++ 对照资源被丢掉了");
	}
	if (!std::filesystem::exists(std::filesystem::path(ctx.assetPath.c_str()) /
	                             ContrastProductions::kContrastPath))
	{
		fail("E_IMPORTER_CONTRAST_FILE_2", "第二次扫描（源目录不存在）之后对照资源没有落盘");
	}

	// ---- ④ C++ 对照往返（加载回读只对 C++ 资源）：释放 → GetOrLoadResource 真读盘 ----
	{
		if (!ctx.pResourceManagingSystem->ReleaseResource(ContrastProductions::kContrastPath))
		{
			fail("E_IMPORTER_CONTRAST_RELEASE", "ReleaseResource(对照资源) 返回 false");
		}
		cacore::PathHash const key{ castl::string(ContrastProductions::kContrastPath) };
		auto loaded = ctx.pResourceManagingSystem->GetOrLoadResource<ContrastResource>(key);
		if (!loaded)
		{
			fail("E_IMPORTER_CONTRAST_LOAD", "C++ 对照资源加载回读返回空");
		}
		if (loaded->Value != ContrastResource::kValue)
		{
			fail("E_IMPORTER_CONTRAST_VALUE", "C++ 对照资源读回来的值是 " +
				std::to_string(loaded->Value) + "，期望 " + std::to_string(ContrastResource::kValue));
		}
		ctx.pResourceManagingSystem->ReleaseResource(ContrastProductions::kContrastPath);
	}

	// ---- ⑤ C# 资源的寿命与侧别：ReleaseResource → 保活 1→0；重复释放 1001；Deserialize 抛 1013 ----
	tick("report-serialize");
	if (readInt("round2_serialize_a") < 1)
	{
		fail("E_IMPORTER_SERIALIZE", "第二次扫描没有写过 C# 资源（Serialize 计数 " +
			read("round2_serialize_a") + "，期望至少 1 —— SerializeAll 无条件落盘）");
	}
	{
		ReverseRecordingReader reader;
		bool threw = false;
		try
		{
			secondA->Deserialize(&reader);
		}
		catch (cascaded_reverse::ReverseBindingError const& error)
		{
			threw = error.Code() == 1013;
		}
		if (!threw)
		{
			fail("E_IMPORTER_DESERIALIZE", "C# 资源的 Deserialize 没有抛 1013（反向读被排除这条不成立）");
		}
		if (reader.Reads != 0 || reader.Submits != 0)
		{
			fail("E_IMPORTER_DESERIALIZE_IO", "C# 资源的 Deserialize 动了批（Reads/Submits 非 0）");
		}
	}
	// 放掉本地两份强引用：注册表才是唯一强所有者 —— 本地再持一份，下面"保活 1→0"就看不到 0。
	secondA.reset();
	secondB.reset();
	if (!ctx.pResourceManagingSystem->ReleaseResource(pathA))
	{
		fail("E_IMPORTER_RELEASE", "ReleaseResource(第一条 C# 资源) 返回 false");
	}
	requireKeepAlive("第一条 C# 资源释放之后", round2HandleA, 0u);
	if (resourceTable->ReleaseImpl(round2HandleA) != 1001)
	{
		fail("E_IMPORTER_RELEASE_AGAIN", "释放之后同一句柄重复释放没有返回 1001");
	}
	if (ctx.pResourceManagingSystem->HasResource(pathA))
	{
		fail("E_IMPORTER_RELEASE_HAS", "ReleaseResource 之后 HasResource 仍为真");
	}
	ctx.pResourceManagingSystem->ReleaseResource(pathB);
	CA_LOG("TestCSharpImporter 通过：导入器级字节对拍（{}，与改动前逐字节相同）→ C# 导入器经 "
	       "CreateImpl 注册 → 同一实例产两条（非 1:1、GetResource 同一实例）→ 写字节 C5 01 / C5 02 "
	       "与落盘一致 → 源目录不存在不早退、第二次扫描重导入替换（新对象 + 旧句柄 1001）→ "
	       "C++ 对照资源加载回读成功、C# 资源 Deserialize 抛 1013 → ReleaseResource 后保活 1→0",
	       ctx.backendName);
}

// ---- TestCSharpAssets（csharp-resource-asset-foundation 2.2 / 4.2）----
// C# 经宿主门面自助完成「注册工厂 → 新建 → 填数据 → 落盘 → 自读加载 → 替换」；C++ 侧读盘做
// 逐字节对照（期望值写死，不从被测物推导）、读读数文件断言句柄/往返/替换，并断言失败面
// （C# 侧异常类型 + Code + 文本），最后在原生段直检门面（错误通道而不是异常）。
void TestCSharpAssets(TestContext& ctx)
{
	auto fail = [](char const* code, castl::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_ASSET_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_ASSET_HOST", castl::string("托管侧不可用：") + pScriptHost->LastError());
	}

	// 门面实例 + 门面函数表（错误通道读数用）：实例从 IScriptHost 登记表取，函数表必须取 CSharpHost
	// 那一份 —— 句柄表与错误槽的 static 在 EXE / DLL 各一份，查 tester 自己那份等于查不到。
	auto* registry = static_cast<cs_script::IResourceRegistry*>(
		pScriptHost->GetInterfaceInstance(kBindingInterfaceIdcs_script__IResourceRegistry, nullptr));
	if (registry == nullptr)
	{
		fail("E_ASSET_FACADE", "GetInterfaceInstance 取不到资源注册表门面实例（1.3 登记点没有执行？）");
	}
	std::vector<unsigned char> facadeStorage;
	auto* facadeTable = FetchReverseTable<cs_script__IResourceRegistryApi_v2>(
		pScriptHost, kBindingInterfaceIdcs_script__IResourceRegistry, facadeStorage);
	if (facadeTable == nullptr)
	{
		fail("E_ASSET_FACADE", "取不到门面函数表（编号 13）");
	}

	// 1.3 正向判据：编号 13 可问大小、可写入、实例非空且等于登记表读数。
	{
		const uint32_t size = pScriptHost->GetInterfaceApiForTest(
			kBindingInterfaceIdcs_script__IResourceRegistry, nullptr, kBindingInterfaceTableVersion, 0u, nullptr,
			nullptr);
		if (size == 0u)
		{
			fail("E_ASSET_FACADE", "GetInterfaceApiForTest(13) 返 0（kBindingPolicies 缺行？）");
		}
		std::vector<unsigned char> storage(size, 0u);
		void* instance = nullptr;
		const uint32_t written = pScriptHost->GetInterfaceApiForTest(
			kBindingInterfaceIdcs_script__IResourceRegistry, nullptr, kBindingInterfaceTableVersion, size,
			storage.data(), &instance);
		if (written != size || instance == nullptr || instance != registry)
		{
			fail("E_ASSET_FACADE", "门面函数表写入/实例读数不符（written / size / instance）");
		}
	}

	// 资源根：统一临时根下的子目录（用例自建、收尾清；按后端名分开，避免两后端并行时互相清目录）。
	std::filesystem::path root = cacore::CascadedTemp::Root() /
		("CascadedAssetProbe_" + ctx.backendName);
	std::error_code filesystemError;
	std::filesystem::remove_all(root, filesystemError);
	std::filesystem::create_directories(root, filesystemError);
	ctx.pResourceManagingSystem->SetResourceRootPath(root.generic_string());
	const std::filesystem::path readingsPath = root / "readings.txt";
	std::filesystem::remove(readingsPath, filesystemError);

	struct AssetEnvGuard
	{
		TestContext* context = nullptr;
		std::filesystem::path rootPath;
		~AssetEnvGuard()
		{
			::SetEnvironmentVariableA("CASCADED_CSHARP_ASSET_PROBE", nullptr);
			::SetEnvironmentVariableA("CASCADED_CSHARP_ASSET_PHASE", nullptr);
			::SetEnvironmentVariableA("CASCADED_CSHARP_ASSET_READINGS", nullptr);
			if (context != nullptr && context->pResourceManagingSystem != nullptr)
			{
				context->pResourceManagingSystem->SetResourceRootPath("");
			}
			std::error_code ignored;
			std::filesystem::remove_all(rootPath, ignored);
		}
	} envGuard{ &ctx, root };
	::SetEnvironmentVariableA("CASCADED_CSHARP_ASSET_PROBE", "1");
	::SetEnvironmentVariableA("CASCADED_CSHARP_ASSET_READINGS", readingsPath.string().c_str());

	const std::string baselineError = pScriptHost->LastError();
	auto tick = [&](char const* phase) {
		::SetEnvironmentVariableA("CASCADED_CSHARP_ASSET_PHASE", phase);
		pScriptHost->Tick(0.016);
		const std::string hostError = pScriptHost->LastError();
		if (hostError != baselineError)
		{
			char detail[512] = {};
			std::snprintf(detail, sizeof(detail), "阶段 %s 之后宿主 LastError 非空：%s（读数：%s）", phase,
			              hostError.c_str(), ReadProbeValue(readingsPath, "probe_error").c_str());
			fail("E_ASSET_HOST_ERROR", detail);
		}
	};
	auto read = [&](char const* key) { return ReadProbeValue(readingsPath, key); };
	auto parseU64 = [&](char const* key) -> uint64_t {
		return std::strtoull(read(key).c_str(), nullptr, 10);
	};
	auto require = [&](char const* key, std::string const& expected) {
		const std::string actual = read(key);
		if (actual != expected)
		{
			fail("E_ASSET_READING", std::string(key) + " = \"" + actual + "\"，期望 \"" + expected + "\"");
		}
	};
	auto requireContains = [&](char const* key, std::string const& needle) {
		const std::string actual = read(key);
		if (actual.find(needle) == std::string::npos)
		{
			fail("E_ASSET_READING", std::string(key) + " = \"" + actual + "\"，没有包含 \"" + needle + "\"");
		}
	};
	auto hexOf = [](std::vector<uint8_t> const& bytes) {
		static char const digits[] = "0123456789ABCDEF";
		std::string text;
		text.reserve(bytes.size() * 2u);
		for (uint8_t value : bytes)
		{
			text.push_back(digits[value >> 4]);
			text.push_back(digits[value & 0x0Fu]);
		}
		return text;
	};
	auto appendU32 = [](std::vector<uint8_t>& bytes, uint32_t value) {
		bytes.push_back(static_cast<uint8_t>(value & 0xFFu));
		bytes.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
		bytes.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
		bytes.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
	};
	auto appendU64 = [&](std::vector<uint8_t>& bytes, uint64_t value) {
		appendU32(bytes, static_cast<uint32_t>(value & 0xFFFFFFFFu));
		appendU32(bytes, static_cast<uint32_t>(value >> 32));
	};
	auto appendFloat = [&](std::vector<uint8_t>& bytes, float value) {
		uint32_t bits = 0u;
		std::memcpy(&bits, &value, sizeof(bits));
		appendU32(bytes, bits);
	};

	// ---- C++ 侧写死期望（与 C# 探针各写一份，不共享常量表）----
	constexpr uint32_t kTextureWidth = 2u;
	constexpr uint32_t kTextureHeight = 2u;
	constexpr uint32_t kTextureFormat = 6u;
	constexpr uint32_t kMeshVertexCount = 3u;
	constexpr uint32_t kMeshIndexCount = 3u;
	const std::array<float, 18> kMeshVertices = {
		-0.25f, -0.25f, 0.25f, 1.0f, 0.0f, 0.0f,
		 0.25f, -0.25f, 0.25f, 1.0f, 0.0f, 0.0f,
		 0.00f,  0.50f, 0.50f, 1.0f, 0.0f, 0.0f,
	};

	std::vector<uint8_t> expectedVertexBytes;
	for (float value : kMeshVertices)
	{
		appendFloat(expectedVertexBytes, value);
	}
	std::vector<uint8_t> expectedIndexBytes;
	appendU32(expectedIndexBytes, 0u);
	appendU32(expectedIndexBytes, 1u);
	appendU32(expectedIndexBytes, 2u);

	std::vector<uint8_t> expectedTextureBytes = { 'C', 'A', 'T', 'X' };
	appendU32(expectedTextureBytes, 1u);
	appendU32(expectedTextureBytes, kTextureWidth);
	appendU32(expectedTextureBytes, kTextureHeight);
	appendU32(expectedTextureBytes, kTextureFormat);
	appendU64(expectedTextureBytes, 16u);
	for (uint32_t texel = 0; texel < kTextureWidth * kTextureHeight; ++texel)
	{
		expectedTextureBytes.push_back(255u);
		expectedTextureBytes.push_back(255u);
		expectedTextureBytes.push_back(0u);
		expectedTextureBytes.push_back(255u);
	}
	std::vector<uint8_t> expectedGreenBytes = { 'C', 'A', 'T', 'X' };
	appendU32(expectedGreenBytes, 1u);
	appendU32(expectedGreenBytes, kTextureWidth);
	appendU32(expectedGreenBytes, kTextureHeight);
	appendU32(expectedGreenBytes, kTextureFormat);
	appendU64(expectedGreenBytes, 16u);
	for (uint32_t texel = 0; texel < kTextureWidth * kTextureHeight; ++texel)
	{
		expectedGreenBytes.push_back(0u);
		expectedGreenBytes.push_back(255u);
		expectedGreenBytes.push_back(0u);
		expectedGreenBytes.push_back(255u);
	}
	std::vector<uint8_t> expectedMeshBytes = { 'C', 'A', 'M', 'H' };
	appendU32(expectedMeshBytes, 1u);
	appendU32(expectedMeshBytes, kMeshVertexCount);
	appendU32(expectedMeshBytes, kMeshIndexCount);
	appendU64(expectedMeshBytes, expectedVertexBytes.size());
	appendU64(expectedMeshBytes, expectedIndexBytes.size());
	expectedMeshBytes.insert(expectedMeshBytes.end(), expectedVertexBytes.begin(), expectedVertexBytes.end());
	expectedMeshBytes.insert(expectedMeshBytes.end(), expectedIndexBytes.begin(), expectedIndexBytes.end());

	auto readFileBytes = [](std::filesystem::path const& path) {
		std::ifstream stream(path, std::ios::binary);
		return std::vector<uint8_t>((std::istreambuf_iterator<char>(stream)),
		                            std::istreambuf_iterator<char>());
	};

	CA_LOG("TestCSharpAssets 夹具期望：纹理 {}x{} 格式 {}、像素 16 字节；网格 {} 顶点 / {} 索引",
	       kTextureWidth, kTextureHeight, kTextureFormat, kMeshVertexCount, kMeshIndexCount);

	// ---- 阶段 1：C# 注册工厂（门面 RegisterFactory）----
	tick("register-factories");
	require("facade_instance", "1");
	require("facade_size", std::to_string(facadeStorage.size()));
	require("has_texture_factory", "1");
	require("has_mesh_factory", "1");
	require("texture_factory_type", "Texture2D");
	require("pending_count", "0");
	if (read("facade_root") != root.generic_string())
	{
		fail("E_ASSET_ROOT", "门面 GetResourceRootPath = \"" + read("facade_root") + "\"，期望 \"" +
		                         root.generic_string() + "\"");
	}
	const uint64_t meshFactoryHandle = parseU64("mesh_factory_handle");
	if (meshFactoryHandle == 0u)
	{
		fail("E_ASSET_FACTORY", "C# 的 Mesh 工厂句柄是 0（CreateImpl 没发句柄）");
	}

	// ---- 阶段 2：新建 + 填数据 + 落盘；C++ 读盘逐字节对照 ----
	tick("create-and-save");
	require("saved", "1");
	require("pending_count", "0");
	require("texture_width", "2");
	require("texture_height", "2");
	require("texture_format", "6");
	require("texture_pixel_len", "16");
	require("mesh_vertex_count", "3");
	require("mesh_index_count", "3");
	require("mesh_vertex_len", "72");
	require("mesh_index_len", "12");
	if (parseU64("texture_handle") == 0u || parseU64("mesh_handle") == 0u)
	{
		fail("E_ASSET_HANDLE", "新建资源的借用句柄是 0（反向代理没有发句柄）");
	}
	{
		const std::vector<uint8_t> textureBytes = readFileBytes(root / "Assets" / "Probe.tex");
		if (textureBytes != expectedTextureBytes)
		{
			fail("E_ASSET_TEXTURE_BYTES", "落盘贴图字节与写死期望不符：实际 " + hexOf(textureBytes) +
			                                  "，期望 " + hexOf(expectedTextureBytes));
		}
		const std::vector<uint8_t> meshBytes = readFileBytes(root / "Assets" / "Probe.mesh");
		if (meshBytes != expectedMeshBytes)
		{
			fail("E_ASSET_MESH_BYTES", "落盘网格字节与写死期望不符：实际 " + hexOf(meshBytes) + "，期望 " +
			                               hexOf(expectedMeshBytes));
		}
		CA_LOG("TestCSharpAssets 落盘对照：贴图 {} 字节、网格 {} 字节（魔数/版本/元数据/载荷逐字节相同）",
		       textureBytes.size(), meshBytes.size());
	}

	// ---- 阶段 3：释放 + 自读加载（往返一致）----
	tick("release-and-load");
	require("release_texture", "1");
	require("release_mesh", "1");
	require("has_texture_after_release", "0");
	require("has_mesh_after_release", "0");
	require("load_width", "2");
	require("load_height", "2");
	require("load_format", "6");
	require("load_vertex_count", "3");
	require("load_index_count", "3");
	require("load_pixels_hex", hexOf(expectedTextureBytes).substr(56));
	require("load_vertex_hex", hexOf(expectedVertexBytes));
	require("load_index_hex", hexOf(expectedIndexBytes));
	require("pending_count", "0");
	{
		const uint64_t loadedTextureHandle = parseU64("load_texture_handle");
		const uint64_t loadedMeshHandle = parseU64("load_mesh_handle");
		if (loadedTextureHandle == 0u || loadedMeshHandle == 0u)
		{
			fail("E_ASSET_HANDLE", "加载回来的资源借用句柄是 0");
		}
	}

	// ---- 阶段 4：同路径替换（第二次数据不同）→ 旧借用句柄按代际失效 1001 ----
	tick("replace");
	require("replace_has_resource", "1");
	require("replace_loaded_pixels_hex", hexOf(expectedGreenBytes).substr(56));
	require("pending_count", "0");
	const uint64_t oldTextureHandle = parseU64("replace_old_handle");
	if (oldTextureHandle == 0u)
	{
		fail("E_ASSET_REPLACE", "替换前的旧借用句柄是 0");
	}
	{
		std::vector<unsigned char> resourceStorage;
		auto* resourceTable = FetchReverseTable<resource_management__IResourceApi_v2>(
			pScriptHost, kBindingInterfaceIdresource_management__IResource, resourceStorage);
		if (resourceTable == nullptr)
		{
			fail("E_ASSET_REVERSE_TABLE", "取不到 IResource 反向函数表");
		}
		const int32_t retired = resourceTable->ReleaseImpl(oldTextureHandle);
		if (retired != 1001)
		{
			fail("E_ASSET_REPLACE_RETIRE", "替换后旧借用句柄 ReleaseImpl 返回 " + std::to_string(retired) +
			                                   "，期望 1001（旧代理应已析构）");
		}
	}

	// ---- 阶段 5：失败面（C# 侧异常类型 + Code + 文本）----
	tick("failure");
	require("bad_handle_type", "IResourceRegistryException");
	require("bad_handle_code", "1001");
	requireContains("bad_handle_text", "句柄无效");
	require("released_handle_type", "IResourceRegistryException");
	require("released_handle_code", "1001");
	requireContains("released_handle_text", "句柄无效");
	require("unregistered_type", "IResourceRegistryException");
	require("unregistered_code", "1014");
	requireContains("unregistered_text", "NoSuchAssetType");
	require("same_path_type", "IResourceRegistryException");
	require("same_path_code", "1014");
	requireContains("same_path_text", "路径已存在");
	require("same_path_has_resource", "1");
	require("same_path_old_alive", "1");
	require("same_path_vertex_hex", hexOf(expectedVertexBytes));
	require("corrupt_type", "AssetFormatException");
	requireContains("corrupt_text", "ProbeBroken.tex");
	requireContains("corrupt_text", "formatVersion");
	require("corrupt_has_resource", "1");
	require("corrupt_old_alive", "1");
	{
		const std::string corruptHex = read("corrupt_file_hex");
		if (corruptHex.rfind("4341545802000000", 0) != 0)
		{
			fail("E_ASSET_CORRUPT_FILE", "损坏文件的头部不是 CATX + 版本 2：" + corruptHex.substr(0, 16));
		}
	}
	require("truncated_type", "AssetFormatException");
	requireContains("truncated_text", "ProbeTruncated.tex");
	requireContains("truncated_text", "越界");
	require("truncated_has_resource", "1");
	require("truncated_old_alive", "1");
	require("truncated_file_len", "36");
	require("missing_type", "AssetFormatException");
	requireContains("missing_text", "ProbeMissing.tex");
	require("missing_has_resource", "1");
	require("missing_old_alive", "1");
	require("missing_file_exists", "0");
	require("serialize_first_threw", "0");
	require("serialize_after_hex", "5A5A5A5A");
	require("serialize_texture_exists", "1");
	require("serialize_second_type", "IResourceRegistryException");
	require("serialize_second_code", "1014");
	requireContains("serialize_second_text", "1012");
	requireContains("serialize_second_text", "资产序列化故意抛出的异常");
	require("pending_count", "0");

	// ---- 阶段 6：渲染消费（4.3）----
	// Texture2D 的像素字节 → 既有正向绑定 CreateGPUTexture（糖层 CreateTexture）→ 纹理三角形；
	// Mesh 的顶点/索引字节 → 图内缓冲绑定（AllocBuffer + ScheduleData）→ 索引绘制（AddIndexedTrianglePass）。
	// 两张图各自一个离屏捕获目标；C++ 侧按读数里的图对象地址取附件、读回中心与背景像素。
	tick("render");
	require("capture_width", "320");
	require("capture_height", "240");
	require("pending_count", "0");
	// 诊断（只读日志，不改行为）：确认顶点/索引缓冲句柄是否登记在本图的 GraphResourceManager 里。
	// 既有纹理/三角形探针在同样的糖层调用下能画出来，若这里 descriptorFound=0，根因就是句柄解析。
	{
		auto dumpGraph = [&](char const* tag, uint64_t graphSelf) {
			auto* graph = reinterpret_cast<graphics_backend::GPUGraph*>(static_cast<uintptr_t>(graphSelf));
			if (graph == nullptr)
			{
				CA_LOG("TestCSharpAssets 诊断 {}：graph=null", tag);
				return;
			}
			auto const& passes = graph->GetRenderPasses();
			CA_LOG("TestCSharpAssets 诊断 {}：passes={} bufferHandles={}", tag, passes.size(),
			       graph->GetBufferManager().GetHandleNameToDesc().size());
			for (auto const& pass : passes)
			{
				auto const& batches = pass.GetDrawCallBatches();
				CA_LOG("TestCSharpAssets 诊断 {}：attachments={} batches={}", tag, pass.GetAttachments().size(),
				       batches.size());
				for (auto const& batch : batches)
				{
					CA_LOG("TestCSharpAssets 诊断 {}：streams={} draws={}", tag, batch.m_VertexInputDescs.size(),
					       batch.m_DrawCalls.size());
					for (auto const& streamPair : batch.m_VertexInputDescs)
					{
						auto const& slotDesc = streamPair.second.Get();
						CA_LOG("TestCSharpAssets 诊断 {}：stream={} stride={} attrs={}", tag,
						       streamPair.first.Get(), slotDesc.stride, slotDesc.attributes.size());
					}
					for (auto const& draw : batch.m_DrawCalls)
					{
						auto const& info = draw.GetDrawInfo();
						CA_LOG("TestCSharpAssets 诊断 {}：draw indexed={} indexCount={} vertexCount={} buffers={}",
						       tag, info.drawIndexed ? 1 : 0, info.indexCount, info.vertexCount,
						       draw.GetVertexBuffers().size());
						for (auto const& bufferPair : draw.GetVertexBuffers())
						{
							auto const& handle = bufferPair.second;
							auto const* descriptor = graph->GetBufferManager().GetDescriptor(handle.GetKey());
							CA_LOG("TestCSharpAssets 诊断 {}：buffer={} kind={} valid={} descriptorFound={}", tag,
							       bufferPair.first.Get(), static_cast<int>(handle.GetType()),
							       handle.IsValid() ? 1 : 0, descriptor != nullptr ? 1 : 0);
						}
						if (info.drawIndexed)
						{
							auto const& indexData = draw.GetIndexBuffer();
							auto const* indexDescriptor =
								graph->GetBufferManager().GetDescriptor(indexData.indexBufferHandle.GetKey());
							CA_LOG("TestCSharpAssets 诊断 {}：index kind={} valid={} type={} descriptorFound={}", tag,
							       static_cast<int>(indexData.indexBufferHandle.GetType()),
							       indexData.indexBufferHandle.IsValid() ? 1 : 0,
							       static_cast<int>(indexData.indexBufferType),
							       indexDescriptor != nullptr ? 1 : 0);
						}
					}
				}
			}
		};
		dumpGraph("texture", parseU64("graph_tex_self"));
		dumpGraph("mesh", parseU64("graph_mesh_self"));
	}
	{
		constexpr uint32_t kRenderWidth = 320u;
		constexpr uint32_t kRenderHeight = 240u;
		const std::array<uint8_t, 4> expectedBackground{ 0u, 0u, 255u, 255u };
		const std::array<uint8_t, 4> expectedTextureCenter{ 0u, 255u, 0u, 255u };
		const std::array<uint8_t, 4> expectedMeshCenter{ 255u, 0u, 0u, 255u };
		auto readPixels = [&](uint64_t graphSelf, std::array<uint8_t, 4>& background,
		                      std::array<uint8_t, 4>& center) -> bool {
			auto* graph = reinterpret_cast<graphics_backend::GPUGraph*>(static_cast<uintptr_t>(graphSelf));
			if (graph == nullptr)
			{
				return false;
			}
			graphics_backend::ImageHandle capture;
			for (auto const& pass : graph->GetRenderPasses())
			{
				for (auto const& attachment : pass.GetAttachments())
				{
					if (attachment.GetType() == graphics_backend::ImageHandle::ImageType::External &&
					    !capture.IsValid())
					{
						capture = attachment;
					}
				}
			}
			if (!capture.IsValid())
			{
				return false;
			}
			std::vector<uint8_t> pixels(static_cast<size_t>(
				GetImageByteSize(kRenderWidth, kRenderHeight, ETextureFormat::E_R8G8B8A8_UNORM)));
			auto token = ctx.pGPUBackend->Readback(capture, pixels);
			if (!token)
			{
				return false;
			}
			token->Wait();
			auto pixelAt = [&pixels](uint32_t x, uint32_t y) {
				const size_t index = (static_cast<size_t>(y) * kRenderWidth + x) * 4u;
				return std::array<uint8_t, 4>{ pixels[index], pixels[index + 1], pixels[index + 2],
					                          pixels[index + 3] };
			};
			background = pixelAt(1u, 1u);
			center = pixelAt(kRenderWidth / 2u, kRenderHeight / 2u);
			return true;
		};
		std::array<uint8_t, 4> textureBackground{};
		std::array<uint8_t, 4> textureCenter{};
		std::array<uint8_t, 4> meshBackground{};
		std::array<uint8_t, 4> meshCenter{};
		if (!readPixels(parseU64("graph_tex_self"), textureBackground, textureCenter))
		{
			fail("E_ASSET_RENDER_TEXTURE", "纹理三角形：图句柄解析不出离屏捕获目标，或 Readback 返回空");
		}
		if (!readPixels(parseU64("graph_mesh_self"), meshBackground, meshCenter))
		{
			fail("E_ASSET_RENDER_MESH", "网格索引绘制：图句柄解析不出离屏捕获目标，或 Readback 返回空");
		}
		auto pixelText = [](std::array<uint8_t, 4> const& value) {
			return "(" + std::to_string(value[0]) + "," + std::to_string(value[1]) + "," +
			       std::to_string(value[2]) + "," + std::to_string(value[3]) + ")";
		};
		if (textureBackground != expectedBackground || textureCenter != expectedTextureCenter)
		{
			fail("E_ASSET_RENDER_TEXTURE", "纹理三角形像素：背景 " + pixelText(textureBackground) + "、中心 " +
			                                   pixelText(textureCenter) + "，期望背景 " +
			                                   pixelText(expectedBackground) + "、中心 " +
			                                   pixelText(expectedTextureCenter));
		}
		if (meshBackground != expectedBackground || meshCenter != expectedMeshCenter)
		{
			fail("E_ASSET_RENDER_MESH", "网格绘制像素：背景 " + pixelText(meshBackground) + "、中心 " +
			                                pixelText(meshCenter) + "，期望背景 " +
			                                pixelText(expectedBackground) + "、中心 " +
			                                pixelText(expectedMeshCenter));
		}
		CA_LOG("TestCSharpAssets 渲染像素：纹理三角形 bg={} center={}；网格索引绘制 bg={} center={}",
		       pixelText(textureBackground), pixelText(textureCenter), pixelText(meshBackground),
		       pixelText(meshCenter));
	}

	// ---- 原生直检门面（2.2，不经 C#；断言错误通道，不向外抛）----
	auto lastCode = [&]() -> int32_t { return facadeTable->LastErrorCode(registry); };
	auto lastText = [&]() {
		char buffer[512] = {};
		facadeTable->LastErrorText(registry, buffer, sizeof(buffer));
		return std::string(buffer);
	};

	registry->RegisterFactory("NativeBadHandle", 0u);
	if (lastCode() != 1001 || lastText().find("句柄无效") == std::string::npos)
	{
		fail("E_ASSET_NATIVE_BAD_HANDLE", "原生直检坏句柄：code=" + std::to_string(lastCode()) +
		                                      "，文本 \"" + lastText() + "\"（期望 1001 + 句柄无效）");
	}

	if (!registry->UnregisterFactory("Mesh"))
	{
		fail("E_ASSET_NATIVE_UNREGISTER", "UnregisterFactory(\"Mesh\") 返回 false（C# 注册的工厂没找到？）");
	}
	if (registry->HasFactory("Mesh"))
	{
		fail("E_ASSET_NATIVE_UNREGISTER", "UnregisterFactory 之后 HasFactory 仍为 true");
	}
	registry->RegisterFactory("Mesh", meshFactoryHandle);
	if (lastCode() != 1001)
	{
		fail("E_ASSET_NATIVE_RELEASED", "已释放工厂句柄注册返回 " + std::to_string(lastCode()) +
		                                    "，期望 1001");
	}

	registry->CreateResource("NativeNoSuchType", "Assets/native-missing.res");
	if (lastCode() != 1014 || lastText().find("NativeNoSuchType") == std::string::npos)
	{
		fail("E_ASSET_NATIVE_UNREGISTERED", "原生直检未注册类型：code=" + std::to_string(lastCode()) +
		                                        "，文本 \"" + lastText() + "\"（期望 1014 + 类型名）");
	}

	registry->CreateResource("Mesh", "Assets/Probe.mesh");
	if (lastCode() != 1014 || lastText().find("路径已存在") == std::string::npos)
	{
		fail("E_ASSET_NATIVE_SAME_PATH", "原生直检同路径：code=" + std::to_string(lastCode()) + "，文本 \"" +
		                                     lastText() + "\"（期望 1014 + 路径已存在）");
	}
	if (!registry->HasResource("Assets/Probe.mesh"))
	{
		fail("E_ASSET_NATIVE_SAME_PATH", "同路径拒绝之后旧条目不见了（注册表被 get_or_create 换掉）");
	}
	if (registry->HasResource("Assets/definitely-missing.asset"))
	{
		fail("E_ASSET_NATIVE_EMPTY", "空路径 HasResource 返回 true");
	}

	{
		const castl::string facadePath = registry->GetResourceFullPath("a/b.tex");
		const castl::string directPath = ctx.pResourceManagingSystem->GetResourceFullPath("a/b.tex");
		if (facadePath != directPath)
		{
			fail("E_ASSET_NATIVE_FULLPATH", "门面 GetResourceFullPath = \"" + facadePath + "\" 与 C++ 直调 \"" +
			                                    directPath + "\" 不一致");
		}
	}

	{
		std::vector<unsigned char> factoryStorage;
		auto* factoryTable = FetchReverseTable<resource_management__IResourceFactoryApi_v2>(
			pScriptHost, kBindingInterfaceIdresource_management__IResourceFactory, factoryStorage);
		if (factoryTable == nullptr)
		{
			fail("E_ASSET_REVERSE_TABLE", "取不到 IResourceFactory 反向函数表");
		}
		const int32_t retired = factoryTable->ReleaseImpl(meshFactoryHandle);
		if (retired != 1001)
		{
			fail("E_ASSET_NATIVE_RELEASED", "注销后旧工厂句柄 ReleaseImpl 返回 " + std::to_string(retired) +
			                                    "，期望 1001");
		}
	}

	// 收尾：释放用例造出来的资源与工厂，避免把 C# 代理跨用例留在全局注册表里。
	for (char const* path : { "Assets/Probe.tex", "Assets/Probe.mesh", "Assets/ProbeBroken.tex",
	                          "Assets/ProbeTruncated.tex", "Assets/ProbeMissing.tex",
	                          "Assets/ProbeThrowing.res" })
	{
		ctx.pResourceManagingSystem->ReleaseResource(path);
	}
	ctx.pResourceManagingSystem->UnregisterFactory("Texture2D");
	ctx.pResourceManagingSystem->UnregisterFactory("ThrowingAsset");

	CA_LOG("TestCSharpAssets 通过：{} 后端；门面注册两工厂 → 新建填数据 → 落盘逐字节对照（贴图 {} / "
	       "网格 {} 字节）→ 释放自读加载往返一致 → 同路径替换（旧句柄 1001）→ 失败面（坏句柄 1001 / "
	       "未注册 1014 / 同路径 1014 / 损坏版本 AssetFormatException + 旧条目在 / 截短文件 "
	       "AssetFormatException + 旧条目在 / 缺失文件 AssetFormatException + 旧条目在 / Serialize 两段式 "
	       "原位字节 + 二次 1014 带 1012 原文）→ 原生直检门面六条",
	       ctx.backendName, expectedTextureBytes.size(), expectedMeshBytes.size());
}

// ---- TestSourceImporters（source-importers-png-obj 3.1，第 25 用例）----
//
// **独立进程用例**（与 TestEditorAssetBrowser 同一理由：编辑器服务是进程级一次性状态机；本用例还要
// 换资源根、改注册表）：`GPUBackendTester.exe --test TestSourceImporters --backend vulkan`。
// 进 `--list`，**不进**全量同进程顺序跑（全量是 Main.cpp 硬编码的那 22 条）。
//
// 覆盖（tasks 1.1 / 1.2 / 2.1 / 2.2 / 2.3 / 3.1）：
//   ⓪ 门控关零行为：读数文件一行活动都没有 + 临时资源根一个新文件都没有。
//   ① 门控开测试驱动接入：C# 造两个导入器强句柄 → C++ ResolveImpl → AddImporter → ScanSourceDirectory；
//      五滤波 PNG（其中一个 IDAT 被拆成 3 块，验"全部 IDAT 拼一条 zlib 流"）+ RGB（补 alpha=255）+
//      含四边面的立方体 OBJ（6 个四边面 → 12 个三角、含一个未被引用顶点）→ 临时根**镜像路径**落盘；
//      C++ 读 ② 文件裸字节 == 写死预期序列化字节（CATX 头 28 + 像素 / CAMH 头 32 + 顶点与索引）；
//      不用 Texture2D.Parse / Mesh.Parse —— 它们是 internal，C++ 调不到（design D6 修订）；HasResource 真。
//   ② 资产浏览器 list-assets：写死 path / kind=texture|mesh 条目（条目只有两字段）。
//   ③ 重导入：第二轮是新对象（第一轮句柄 ReleaseImpl == 1001）+ 落盘字节 == 写死预期。
//   ④ 源变动重建：改源 PNG/OBJ 内容重扫 → ② 产物 == 新源对应字节，且与改前不同。
//   ⑤ 红态：坏 PNG（签名/截断/CRC32/adler32/灰度/灰度+alpha/调色板/16 位/Adam7）与坏 OBJ
//      （索引越界/缺顶点引用/空网格/坐标缺分量）→ C# 读数点名 AssetFormatException（管线边界把它
//      变形为 1012，C++ 直接 catch 不到 AssetFormatException）；临时根文件字节不变（不落盘垃圾资产）。
//   ⑥ 真实 CAAssets 全程字节不变（临时根隔离，防着色器空库覆盖真实 shLib）。
//
// 红态怎么构造（每条判据都能失败）：删掉逐块 CRC32 → CRC 夹具变成"能 inflate 就接受"；只拼第一个
// IDAT → 多 IDAT 夹具像素不全；不查 adler32 → adler 夹具变绿；不实现扇形三角化 → 立方体的 12 个
// 三角与写死索引对不上；索引按 0 基 → 越界夹具与立方体字节同时红；源变动后不重导 → ④ 落盘字节还是
// 旧值；不广播 / 不枚举 ② 根 → ② 的 list-assets 条目缺失。
namespace
{
	// 标准 CRC-32（IEEE 802.3，PNG 块 CRC 用的那一条）。
	uint32_t SourceImporterCrc32(unsigned char const* data, size_t length)
	{
		static uint32_t table[256];
		static bool ready = false;
		if (!ready)
		{
			for (uint32_t index = 0; index < 256u; ++index)
			{
				uint32_t value = index;
				for (int bit = 0; bit < 8; ++bit)
				{
					value = (value & 1u) != 0u ? (0xEDB88320u ^ (value >> 1)) : (value >> 1);
				}
				table[index] = value;
			}
			ready = true;
		}
		uint32_t crc = 0xFFFFFFFFu;
		for (size_t index = 0; index < length; ++index)
		{
			crc = (crc >> 8) ^ table[(crc ^ data[index]) & 0xFFu];
		}
		return crc ^ 0xFFFFFFFFu;
	}

	void AppendPngBe32(std::vector<unsigned char>& out, uint32_t value)
	{
		out.push_back(static_cast<unsigned char>((value >> 24) & 0xFFu));
		out.push_back(static_cast<unsigned char>((value >> 16) & 0xFFu));
		out.push_back(static_cast<unsigned char>((value >> 8) & 0xFFu));
		out.push_back(static_cast<unsigned char>(value & 0xFFu));
	}

	// 追加一个完整的 PNG 块（长度 + 类型 + 数据 + CRC）；data 可以是 nullptr（length 为 0 时）。
	void AppendPngChunk(std::vector<unsigned char>& out, char const* type, unsigned char const* data, size_t length)
	{
		AppendPngBe32(out, static_cast<uint32_t>(length));
		const size_t typeOffset = out.size();
		for (int index = 0; index < 4; ++index)
		{
			out.push_back(static_cast<unsigned char>(type[index]));
		}
		if (length != 0)
		{
			out.insert(out.end(), data, data + length);
		}
		const uint32_t crc = SourceImporterCrc32(out.data() + typeOffset, length + 4u);
		AppendPngBe32(out, crc);
	}

	struct PngChunkSpan
	{
		std::string type;
		size_t chunkOffset = 0;
		size_t dataOffset = 0;
		size_t length = 0;
	};

	bool WalkPngChunks(std::vector<unsigned char> const& bytes, std::vector<PngChunkSpan>& chunks, std::string& error)
	{
		static unsigned char const signature[8] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
		chunks.clear();
		if (bytes.size() < 8 || std::memcmp(bytes.data(), signature, 8) != 0)
		{
			error = "PNG 签名不符";
			return false;
		}
		size_t offset = 8;
		while (offset + 8 <= bytes.size())
		{
			const uint32_t length = (static_cast<uint32_t>(bytes[offset]) << 24) |
				(static_cast<uint32_t>(bytes[offset + 1]) << 16) |
				(static_cast<uint32_t>(bytes[offset + 2]) << 8) |
				static_cast<uint32_t>(bytes[offset + 3]);
			PngChunkSpan chunk;
			chunk.chunkOffset = offset;
			chunk.dataOffset = offset + 8;
			chunk.length = length;
			chunk.type.assign(reinterpret_cast<char const*>(bytes.data() + offset + 4), 4);
			if (chunk.dataOffset + length + 4 > bytes.size())
			{
				error = "块 " + chunk.type + " 越界";
				return false;
			}
			chunks.push_back(chunk);
			offset = chunk.dataOffset + length + 4;
			if (chunk.type == "IEND")
			{
				return true;
			}
		}
		error = "没走到 IEND";
		return false;
	}

	// 把全部 IDAT 段拼起来再按 pieces 份重新切成连续的 IDAT 块（多 IDAT 夹具：块界任意，解码必须拼）。
	std::vector<unsigned char> SplitPngIdatChunks(std::vector<unsigned char> const& source, int pieces)
	{
		std::vector<PngChunkSpan> chunks;
		std::string error;
		if (!WalkPngChunks(source, chunks, error) || pieces < 1)
		{
			return {};
		}
		std::vector<unsigned char> idat;
		for (PngChunkSpan const& chunk : chunks)
		{
			if (chunk.type == "IDAT")
			{
				idat.insert(idat.end(), source.begin() + static_cast<std::ptrdiff_t>(chunk.dataOffset),
					source.begin() + static_cast<std::ptrdiff_t>(chunk.dataOffset + chunk.length));
			}
		}
		if (idat.size() < static_cast<size_t>(pieces))
		{
			return {};
		}
		std::vector<unsigned char> out(source.begin(), source.begin() + 8);
		bool wroteIdat = false;
		for (PngChunkSpan const& chunk : chunks)
		{
			if (chunk.type == "IDAT")
			{
				if (wroteIdat)
				{
					continue;
				}
				wroteIdat = true;
				for (int piece = 0; piece < pieces; ++piece)
				{
					const size_t begin = idat.size() * static_cast<size_t>(piece) / static_cast<size_t>(pieces);
					const size_t end = idat.size() * static_cast<size_t>(piece + 1) / static_cast<size_t>(pieces);
					AppendPngChunk(out, "IDAT", idat.data() + begin, end - begin);
				}
				continue;
			}
			AppendPngChunk(out, chunk.type.c_str(), chunk.length == 0 ? nullptr : source.data() + chunk.dataOffset,
				chunk.length);
		}
		return out;
	}

	// 破坏 IDAT 内容但不修 CRC：解码器必须在 inflate 之前就用 CRC32 拒掉。
	std::vector<unsigned char> CorruptPngChunkCrc(std::vector<unsigned char> source, std::string& error)
	{
		std::vector<PngChunkSpan> chunks;
		if (!WalkPngChunks(source, chunks, error))
		{
			return {};
		}
		for (PngChunkSpan const& chunk : chunks)
		{
			if (chunk.type == "IDAT" && chunk.length > 2)
			{
				source[chunk.dataOffset + chunk.length / 2] ^= 0xFF;
				return source;
			}
		}
		error = "没有可破坏的 IDAT";
		return {};
	}

	// 破坏 zlib 流最后 4 字节（adler32）并**重算该块 CRC**：只有 adler32 判据能拒它。
	std::vector<unsigned char> CorruptPngAdlerKeepingCrc(std::vector<unsigned char> source, std::string& error)
	{
		std::vector<PngChunkSpan> chunks;
		if (!WalkPngChunks(source, chunks, error))
		{
			return {};
		}
		for (size_t index = chunks.size(); index > 0; --index)
		{
			PngChunkSpan const& chunk = chunks[index - 1];
			if (chunk.type != "IDAT" || chunk.length == 0)
			{
				continue;
			}
			// zlib 流的最后一个字节就是 adler32 的最低字节（这条流只有一块 IDAT）。
			source[chunk.dataOffset + chunk.length - 1] ^= 0xFF;
			const uint32_t crc = SourceImporterCrc32(source.data() + chunk.chunkOffset + 4,
				static_cast<size_t>(chunk.length) + 4u);
			for (int byte = 0; byte < 4; ++byte)
			{
				source[chunk.dataOffset + chunk.length + static_cast<size_t>(byte)] =
					static_cast<unsigned char>((crc >> (24 - 8 * byte)) & 0xFFu);
			}
			return source;
		}
		error = "没有可破坏的 IDAT";
		return {};
	}

	// 只带签名 + IHDR + IEND 的 PNG：用来构造"不支持的位深 / 颜色类型 / 隔行"（解码器在读 IHDR 时就拒）。
	std::vector<unsigned char> BuildPngHeaderOnly(int width, int height, int bitDepth, int colorType, int interlace)
	{
		static unsigned char const signature[8] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
		std::vector<unsigned char> out(signature, signature + 8);
		unsigned char header[13] = {};
		header[0] = static_cast<unsigned char>((static_cast<uint32_t>(width) >> 24) & 0xFFu);
		header[1] = static_cast<unsigned char>((static_cast<uint32_t>(width) >> 16) & 0xFFu);
		header[2] = static_cast<unsigned char>((static_cast<uint32_t>(width) >> 8) & 0xFFu);
		header[3] = static_cast<unsigned char>(static_cast<uint32_t>(width) & 0xFFu);
		header[4] = static_cast<unsigned char>((static_cast<uint32_t>(height) >> 24) & 0xFFu);
		header[5] = static_cast<unsigned char>((static_cast<uint32_t>(height) >> 16) & 0xFFu);
		header[6] = static_cast<unsigned char>((static_cast<uint32_t>(height) >> 8) & 0xFFu);
		header[7] = static_cast<unsigned char>(static_cast<uint32_t>(height) & 0xFFu);
		header[8] = static_cast<unsigned char>(bitDepth);
		header[9] = static_cast<unsigned char>(colorType);
		header[10] = 0; // 压缩方法
		header[11] = 0; // 滤波方法
		header[12] = static_cast<unsigned char>(interlace);
		AppendPngChunk(out, "IHDR", header, sizeof(header));
		AppendPngChunk(out, "IEND", nullptr, 0);
		return out;
	}

	// ---- 写死的 ② 序列化字节（CATX / CAMH 头与数据都按格式逐字段拼）----
	void AppendLe32(std::vector<unsigned char>& out, uint32_t value)
	{
		for (int byte = 0; byte < 4; ++byte)
		{
			out.push_back(static_cast<unsigned char>((value >> (8 * byte)) & 0xFFu));
		}
	}

	void AppendLe64(std::vector<unsigned char>& out, uint64_t value)
	{
		for (int byte = 0; byte < 8; ++byte)
		{
			out.push_back(static_cast<unsigned char>((value >> (8 * byte)) & 0xFFu));
		}
	}

	void AppendLeFloat(std::vector<unsigned char>& out, float value)
	{
		uint32_t bits = 0;
		static_assert(sizeof(bits) == sizeof(value), "float 必须是 4 字节");
		std::memcpy(&bits, &value, sizeof(bits));
		AppendLe32(out, bits);
	}

	std::vector<unsigned char> ExpandRgbToRgba(std::vector<unsigned char> const& rgb)
	{
		std::vector<unsigned char> rgba;
		rgba.reserve(rgb.size() / 3 * 4);
		for (size_t index = 0; index + 2 < rgb.size(); index += 3)
		{
			rgba.push_back(rgb[index]);
			rgba.push_back(rgb[index + 1]);
			rgba.push_back(rgb[index + 2]);
			rgba.push_back(255); // RGB 源补 alpha = 255（design D2）
		}
		return rgba;
	}

	// CATX：magic + formatVersion 1 + 宽 + 高 + 格式 6 + 像素长度 + 像素（头部 28 字节）。
	std::vector<unsigned char> ExpectedTextureBytes(std::vector<unsigned char> const& rgba, int width, int height)
	{
		static unsigned char const magic[4] = { 'C', 'A', 'T', 'X' };
		std::vector<unsigned char> out(magic, magic + 4);
		AppendLe32(out, 1u);
		AppendLe32(out, static_cast<uint32_t>(width));
		AppendLe32(out, static_cast<uint32_t>(height));
		AppendLe32(out, 6u); // E_R8G8B8A8_UNORM
		AppendLe64(out, static_cast<uint64_t>(rgba.size()));
		out.insert(out.end(), rgba.begin(), rgba.end());
		return out;
	}

	// CAMH：magic + formatVersion 1 + 顶点数 + 索引数 + 顶点字节长度 + 索引字节长度 + 两段载荷（头 32 字节）；
	// 顶点 = 位置 float3 偏移 0 + 颜色 float3 偏移 12，步长 24（与 Mesh 三个常量一致），颜色写死白色。
	std::vector<unsigned char> ExpectedMeshBytes(std::vector<float> const& positions,
	                                             std::vector<uint32_t> const& indices)
	{
		static unsigned char const magic[4] = { 'C', 'A', 'M', 'H' };
		const int vertexCount = static_cast<int>(positions.size() / 3);
		std::vector<unsigned char> vertexData;
		vertexData.reserve(static_cast<size_t>(vertexCount) * 24u);
		for (int vertex = 0; vertex < vertexCount; ++vertex)
		{
			const size_t at = static_cast<size_t>(vertex) * 3;
			AppendLeFloat(vertexData, positions[at]);
			AppendLeFloat(vertexData, positions[at + 1]);
			AppendLeFloat(vertexData, positions[at + 2]);
			AppendLeFloat(vertexData, 1.0f);
			AppendLeFloat(vertexData, 1.0f);
			AppendLeFloat(vertexData, 1.0f);
		}
		std::vector<unsigned char> indexData;
		indexData.reserve(indices.size() * 4u);
		for (uint32_t index : indices)
		{
			AppendLe32(indexData, index);
		}
		std::vector<unsigned char> out(magic, magic + 4);
		AppendLe32(out, 1u);
		AppendLe32(out, static_cast<uint32_t>(vertexCount));
		AppendLe32(out, static_cast<uint32_t>(indices.size()));
		AppendLe64(out, static_cast<uint64_t>(vertexData.size()));
		AppendLe64(out, static_cast<uint64_t>(indexData.size()));
		out.insert(out.end(), vertexData.begin(), vertexData.end());
		out.insert(out.end(), indexData.begin(), indexData.end());
		return out;
	}

	bool WriteWholeFileBytes(std::filesystem::path const& path, std::vector<unsigned char> const& bytes)
	{
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		if (!out)
		{
			return false;
		}
		if (!bytes.empty())
		{
			out.write(reinterpret_cast<char const*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		}
		return static_cast<bool>(out);
	}

	// 宽字符 → UTF-8：抓窗路径可能含中文（例如 evidence/3.2-截图.png），环境变量与文件系统都按 Wide 走，
	// 只有日志需要 UTF-8 文本（`CA_LOG` 的编码是 UTF-8）。
	std::string WideToUtf8(std::wstring const& text)
	{
		if (text.empty())
		{
			return std::string();
		}
		const int needed = ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
		                                         nullptr, 0, nullptr, nullptr);
		if (needed <= 0)
		{
			return std::string();
		}
		std::string out(static_cast<size_t>(needed), '\0');
		::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), needed,
		                      nullptr, nullptr);
		return out;
	}

	// 目录快照：相对路径（正斜杠）→ 文件裸字节。用于"临时根零落盘 / 字节不变"与"真实 CAAssets 不变"。
	using FileByteSnapshot = std::map<std::string, std::vector<unsigned char>>;

	bool SnapshotFiles(std::filesystem::path const& root, FileByteSnapshot& out)
	{
		out.clear();
		std::error_code error;
		if (!std::filesystem::exists(root, error))
		{
			return true;
		}
		for (std::filesystem::recursive_directory_iterator it(root, error), end; it != end; it.increment(error))
		{
			if (error)
			{
				return false;
			}
			if (!it->is_regular_file())
			{
				continue;
			}
			std::vector<unsigned char> bytes;
			if (!ReadWholeFileBytes(it->path(), &bytes))
			{
				return false;
			}
			out[std::filesystem::relative(it->path(), root).generic_string()] = bytes;
		}
		return true;
	}
}

static HWND FindInputTestGameWindow()
{
	HWND gameWindow{};
	EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM result) -> BOOL {
		wchar_t title[64]{};
		GetWindowTextW(w, title, 64);
		if (wcscmp(title, L"C# 场景窗口") != 0) return TRUE;
		*reinterpret_cast<HWND*>(result) = w;
		return FALSE;
	}, reinterpret_cast<LPARAM>(&gameWindow));
	return gameWindow;
}

static void SendInputTestW(HWND gameWindow, UINT message, bool repeat = false)
{
	LPARAM code = 1 | (0x11 << 16);
	if (repeat) code |= LPARAM(1) << 30;
	if (message == WM_KEYUP) code |= LPARAM(3) << 30;
	SendMessageW(gameWindow, message, 'W', code);
}

// The 2D fixture has its own assembly and shader root. No scene is created.
void TestProjectRenderPipelines(TestContext& ctx)
{
    struct ProbeSettings {
        ~ProbeSettings() {
            SetEnvironmentVariableA("CASCADED_PIPELINE_PROBE", nullptr);
            SetEnvironmentVariableA("CASCADED_VIEWPORT_ACTION", nullptr);
            SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", nullptr);
        }
    } settings;
    SetEnvironmentVariableA("CASCADED_PIPELINE_PROBE", "1");
    auto* host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
    if (!host || !host->IsAvailable()) throw std::runtime_error("Missing game host");
    if (!ctx.quiet)
    {
        auto window = ctx.pWindowSystem->NewWindow(160, 120, "Viewport test host").lock();
        if (!window) throw std::runtime_error("Missing window test host");
        host->SetInterfaceInstance(1, kWindowInstanceName, window.get());
        host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
        host->Tick(.016);
        HostProbeReadings state;
        if (!ReadHostProbeReadings("test_output/TestProjectRenderPipelines.log", "project-output", &state))
            throw std::runtime_error("Missing game window output");
        auto target = ResolveProbeObjects(state).windowImage;
        if (!target.IsValid()) throw std::runtime_error("Game did not get a window target");
        auto const desc = target.GetWindowHandle()->GetBackbufferDescriptor();
        for (auto action : {"draw", "partial", "skip", "draw"})
        {
            SetEnvironmentVariableA("CASCADED_VIEWPORT_ACTION", action);
            std::vector<uint8_t> pixels(size_t(desc.width)*desc.height*4);
            auto read = ctx.pGPUBackend->Readback(target, pixels);
            if (!read) throw std::runtime_error("Game backbuffer readback failed");
            host->Tick(.016);
            read->Wait();
            size_t center = ((desc.height/2)*size_t(desc.width)+desc.width/2)*4;
            auto format = desc.format;
            bool bgra = format == ETextureFormat::E_B8G8R8A8_UNORM;
            auto blue = pixels[center+(bgra ? 0 : 2)];
            if (blue != (std::string_view(action) == "draw" ? 255 : 0) ||
                pixels[center + 1] != 0 || pixels[center+(bgra ? 2 : 0)] != 0 || pixels[center+3] != 255)
                throw std::runtime_error(std::string(action) + ": unexpected game window pixel " + std::to_string(pixels[center]) + "," + std::to_string(pixels[center+1]) + "," + std::to_string(pixels[center+2]) + "," + std::to_string(pixels[center+3]));
        }
        return;
    }
    int frames = 0;
    struct Frame { char const* size; char const* action; bool drawn; };
    for (auto [size, action, drawn] : { Frame{"64x64",nullptr,true}, Frame{"0x0",nullptr,false},
        Frame{"96x48","stale",false}, Frame{"96x48",nullptr,true}, Frame{"96x48","partial",false},
        Frame{"96x48","skip",false}, Frame{"96x48",nullptr,true} })
    {
        SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", size);
        SetEnvironmentVariableA("CASCADED_VIEWPORT_ACTION", action);
        host->Tick(.016);
        HostProbeReadings state;
        if (!ReadHostProbeReadings("test_output/TestProjectRenderPipelines.log", "project-output", &state) ||
            state.I64("active") != 0) throw std::runtime_error("Expected a viewport without an active scene");
        if (size[0] == '0')
        {
            if (state.I64("renderFrames") != frames) throw std::runtime_error("Zero size invoked pipeline");
            continue;
        }
        if (drawn) ++frames;
        if (state.I64("renderFrames") != frames || state.Get("size") != size)
            throw std::runtime_error("Missing resized 2D output");
        auto* tex = reinterpret_cast<graphics_backend::GPUTexture*>(static_cast<uintptr_t>(state.U64("captureSelf")));
        if (!tex) throw std::runtime_error("Missing viewport texture");
        auto image = ImageHandle(castl::shared_ptr<GPUTexture>(tex, [](GPUTexture*) {}));
        auto desc = tex->GetDescriptor();
        std::vector<uint8_t> pixels(size_t(desc.width) * desc.height * 4);
        auto read = ctx.pGPUBackend->Readback(image, pixels);
        if (!read) throw std::runtime_error("Viewport readback failed");
        read->Wait();
        auto pixel = [&](size_t x, size_t y, std::array<uint8_t,4> expected) {
            return std::equal(expected.begin(), expected.end(), pixels.begin() + (y*desc.width+x)*4);
        };
        if (!drawn)
        {
            if (!pixel(desc.width/2, desc.height/2, {0,0,0,255}) || !pixel(2,2,{0,0,0,255}))
                throw std::runtime_error("Old or partial output escaped the failed viewport frame");
            if (std::string_view(action) == "stale" &&
                !LogContains("test_output/TestProjectRenderPipelines.log", "Expired viewport rejected"))
                throw std::runtime_error("Stale graph/attachment rejection was not observed");
            continue;
        }
        if (!pixel(desc.width/2, desc.height/2, {0,0,255,255}) || !pixel(2,2,{0,255,0,255}))
            throw std::runtime_error("2D viewport did not sample this frame's intermediate color");
    }
}

// Independent process: the importer and resource root belong to this fixture.
void TestReferencedSceneMeshes(TestContext& ctx)
{
    auto check = [](bool ok, std::string const& message) {
        if (!ok) {
            std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s", message.c_str());
            throw std::runtime_error(message);
        }
    };
    auto* host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
    check(host && host->IsAvailable(), "scene mesh host unavailable");
    castl::shared_ptr<IWindow> window;
    if (!ctx.quiet)
    {
        window = ctx.pWindowSystem->NewWindow(320, 240, "Referenced scene mesh").lock();
        check(bool(window), "scene mesh window unavailable");
        host->SetInterfaceInstance(1, kWindowInstanceName, window.get());
        host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
    }
    auto base = cacore::CascadedTemp::Root() / ("scene-mesh-" + std::to_string(GetCurrentProcessId()) +
                                                "-" + std::to_string(GetTickCount64()));
    auto src = base / "src";
    auto root = base / "assets";
    auto readings = base / "import.txt";
    std::filesystem::create_directories(src / "Models");
    std::filesystem::create_directories(root);
    bool firstOnly = GetEnvironmentVariableA("CASCADED_MESH_FIRST_FACE_ONLY", nullptr, 0) != 0;
    {
        std::ofstream obj(src / "Models/Diamond.obj");
        obj << "v 0 0.6 0\nv 0.8 0 0\nv 0 -0.6 0\nv -0.8 0 0\nf 4 3 1\n";
        if (!firstOnly) obj << "f 3 2 1\n";
        check(bool(obj), "write OBJ fixture");
    }
    auto registry = ctx.pResourceManagingSystem;
    auto originalRoot = registry->GetResourceRootPath();
    struct Restore {
        TestContext& ctx;
        castl::string root;
        ~Restore() {
            ctx.pResourceManagingSystem->SetResourceRootPath(root);
            for (auto name : {"CASCADED_SOURCE_IMPORTERS", "CASCADED_SOURCE_IMPORTERS_PHASE",
                              "CASCADED_SOURCE_IMPORTERS_READINGS", "CASCADED_SOURCE_IMPORTERS_DIR",
                              "CASCADED_SCENE_MESH_PHASE", "CASCADED_TEST_SCENE_SIZE"})
                SetEnvironmentVariableA(name, nullptr);
        }
    } restore{ctx, originalRoot};
    const std::string shaderKey = std::string(ctx.backendName.c_str()) == "d3d12"
        ? "D3D12ShaderLibrary.shLib" : "VulkanShaderLibrary.shLib";
    auto shader = registry->GetResource(shaderKey);
    check(bool(shader), "missing original shader library");
    registry->SetResourceRootPath(root.generic_string());
    SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS", "1");
    SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_PHASE", "create-importers");
    SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_READINGS", readings.generic_string().c_str());
    SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_DIR", src.generic_string().c_str());
    int expectedTick = host->Tick(.016);
    auto handle = std::strtoull(ReadProbeValue(readings, "obj_importer_handle").c_str(), nullptr, 10);
    std::vector<unsigned char> storage;
    auto table = FetchReverseTable<resource_management__ResourceImporterApi_v2>(
        host, kBindingInterfaceIdresource_management__ResourceImporter, storage);
    auto importer = handle && table ? static_cast<resource_management::ResourceImporter*>(table->ResolveImpl(handle)) : nullptr;
    check(importer != nullptr, "resolve OBJ importer");
    ctx.pImportingSystem->AddImporter(importer);
    ctx.pImportingSystem->ScanSourceDirectory(src.generic_string());
    registry->ReleaseResource(shaderKey);
    registry->RegisterResource(shaderKey, shader);
    const std::string key = "Models/Diamond.mesh";
    std::vector<unsigned char> disk;
    check(registry->HasResource(key) && ReadWholeFileBytes(root / key, &disk) && disk.size() >= 32,
          "import did not persist CAMH");
    auto tick = [&](char const* phase) {
        SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", phase);
        ++expectedTick;
        return host->Tick(.016);
    };
    auto state = [&]() {
        HostProbeReadings value;
        check(ReadHostProbeReadings("test_output/TestReferencedSceneMeshes.log", "referenced-mesh", &value),
              std::string("missing mesh probe: ") + host->LastError());
        return value;
    };
    auto frame = [&](char const* phase) {
        int rc = tick(phase);
        auto value = state();
        check(rc == expectedTick && value.I64("rendered") == 3 && value.I64("meshReads") == 1, std::string("render: ") + host->LastError());
        auto objects = ResolveProbeObjects(value);
        if (ctx.quiet)
            check(objects.graph && objects.graph->GetFinalizePass().m_PresentBackBuffers.empty() &&
                  !objects.windowImage.IsValid() && ctx.pWindowSystem->GetWindowCount() == 0,
                  "offscreen scene created a window or queued a present");
        auto image = objects.captureImage;
        check(image.IsValid(), "invalid capture");
        auto desc = image.GetExternalManagedTexture()->GetDescriptor();
        std::vector<uint8_t> pixels(size_t(desc.width) * desc.height * 4);
        auto token = ctx.pGPUBackend->Readback(image, pixels);
        check(bool(token), "mesh readback");
        token->Wait();
        auto sample = [&](double x, std::array<uint8_t,4> color, char const* label) {
            auto offset = ((desc.height / 2) * size_t(desc.width) + size_t((x+1)*.5*desc.width))*4;
            check(std::equal(color.begin(), color.end(), pixels.begin() + offset), std::string("wrong pixel: ") + label);
        };
        sample(.2, {255,0,0,255}, "right instance first face");
        sample(.6, {255,0,0,255}, "right instance second face");
        sample(-.66, {0,255,0,255}, "left instance first face");
        sample(-.34, {0,255,0,255}, "left instance second face");
        sample(.95, {0,0,255,255}, "background");
        return value;
    };
    auto fresh = frame("create");
    tick("close");
    auto opened = frame("open");
    std::string id = opened.Get("firstEntityId");
    check(!id.empty() && fresh.Get("firstEntityId") == id, "entity identity after reload");

    // A root without the original product proves that a later frame uses the activation's cached mesh.
    auto empty = base / "missing";
    std::filesystem::create_directory(empty);
    std::filesystem::create_directory(empty / "Levels");
    std::filesystem::copy_file(root / "Levels/runtime.scene", empty / "Levels/runtime.scene");
    registry->SetResourceRootPath(empty.generic_string());
    auto cached = frame("cached");
    auto expectError = [&](char const* phase, std::string const& resource, std::string const& cause) {
        tick(phase);
        std::string error = host->LastError();
        check(error.find("SceneRenderException") != error.npos && error.find(id) != error.npos &&
              error.find(resource) != error.npos && error.find(cause) != error.npos, "wrong diagnostic: " + error);
    };
    tick("close");
    expectError("open", key, "读取文件失败");
    registry->SetResourceRootPath(root.generic_string());
    auto broken = disk;
    broken[0] = 'T';
    check(WriteWholeFileBytes(root / "type.mesh", broken), "write wrong type");
    expectError("type.mesh", "type.mesh", "CAMH");
    broken = disk;
    broken.pop_back();
    check(WriteWholeFileBytes(root / "short.mesh", broken), "write truncated file");
    expectError("short.mesh", "short.mesh", "载荷");
    broken = disk;
    broken.back() = 255;
    check(WriteWholeFileBytes(root / "index.mesh", broken), "write invalid index");
    expectError("index.mesh", "index.mesh", "vertex range");
    auto repaired = frame(key.c_str());
    check(repaired.I64("renderFrames") == cached.I64("renderFrames") + 1, "failed frame submitted");
    tick("close");
    using Pixel = std::array<uint8_t, 4>;
    const Pixel red{255, 0, 0, 255}, green{0, 255, 0, 255}, blue{0, 0, 255, 255};
    struct Sample { float x, y; Pixel rgba; };
    auto cameraFrame = [&](char const* phase, std::initializer_list<Sample> samples) {
        int rc = tick(phase);
        check(rc == expectedTick, std::string(phase) + ": " + host->LastError());
        auto value = state();
        check(value.I64("geometryUploads") == 1 && value.I64("meshReads") == 1, "shared CAMH was uploaded twice");
        auto objects = ResolveProbeObjects(value);
        check(objects.captureImage.IsValid(), "missing current camera target");
        auto desc = objects.captureImage.GetExternalManagedTexture()->GetDescriptor();
        std::vector<uint8_t> pixels(size_t(desc.width) * desc.height * 4);
        auto read = ctx.pGPUBackend->Readback(objects.captureImage, pixels);
        check(bool(read), "camera readback"); read->Wait();
        auto png = std::string("test_output/scene-") + phase + "-" + ctx.backendName.c_str() + ".png";
        check(stbi_write_png(png.c_str(), desc.width, desc.height, 4, pixels.data(), desc.width * 4) != 0, png);
        for (auto sample : samples) {
            int x = int(desc.width * .5f + sample.x * desc.height * .5f);
            int y = int((1 - sample.y) * desc.height * .5f);
            size_t offset = (size_t(y) * desc.width + x) * 4;
            check(std::equal(sample.rgba.begin(), sample.rgba.end(), pixels.begin() + offset),
                std::string(phase) + " pixel " + std::to_string(x) + "," + std::to_string(y) +
                " got " + std::to_string(pixels[offset]) + "," + std::to_string(pixels[offset+1]) +
                "," + std::to_string(pixels[offset+2]));
        }
    };
    for (auto phase : {"camera", "reverse"})
        cameraFrame(phase, {{0,.1f,red},{-.55f,.1f,red},{.48f,.1f,green},{0,.7f,blue},{0,-.7f,blue}});
    if (ctx.quiet) {
        SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", "240x240");
        cameraFrame("cached", {{-.55f,.1f,red},{.48f,.1f,green},{0,.7f,blue}});
        auto square = state();
        check(square.Get("size") == "240x240", "square capture size");
        SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", "0x0");
        int zeroTick = tick("cached");
        check(zeroTick == expectedTick && state().I64("renderFrames") == square.I64("renderFrames"), "submitted zero-size view");
        SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", "480x240");
        cameraFrame("cached", {{-.55f,.1f,red},{.48f,.1f,green},{1.25f,.1f,blue}});
        check(state().Get("size") == "480x240", "wide capture size");
        SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", nullptr);
    }
    cameraFrame("rotate", {{-.55f,.1f,blue},{-.2f,.45f,red},{.48f,.1f,green}});
    cameraFrame("moveNear", {{0,.1f,green},{-.2f,.45f,blue}});
    cameraFrame("restoreNear", {{0,.1f,red}});
    cameraFrame("moveCamera", {{-.7f,.45f,red},{.25f,.1f,green},{.48f,.1f,blue}});
    cameraFrame("backCamera", {{-.4f,.2f,green},{.15f,.05f,green},{.4f,.8f,blue}});
    tick("missingBlock");
    check(std::string(host->LastError()).find("sceneParams") != std::string::npos &&
          std::string(host->LastError()).find("foreground") != std::string::npos, host->LastError());
    cameraFrame("empty", {{-.4f,.2f,blue},{0,.1f,blue},{.48f,.1f,blue}});
    cameraFrame("reactivate", {{-.2f,.1f,blue},{.2f,.1f,blue}});
    tick("close");
    if (!ctx.quiet)
    {
        tick("input.begin");
        HWND game = FindInputTestGameWindow();
        check(game != nullptr, "standalone input window missing");
        // Earlier rendering phases have not pumped desktop activation messages.
        // Establish and verify the actual focus before testing a held physical key.
        ctx.pWindowSystem->UpdateSystem();
        SetActiveWindow(game);
        SetFocus(game);
        ctx.pWindowSystem->UpdateSystem();
        check(GetFocus() == game, "standalone input window did not acquire focus");
        auto observe = [&](char const* expected) {
            ctx.pWindowSystem->UpdateSystem();
            tick("input.observe");
            tick("input.observe");
            char value[32]{};
            GetEnvironmentVariableA("CASCADED_INPUT_OBSERVED", value, sizeof(value));
            check(std::string(value) == expected, std::string("standalone input ") + value + " expected " + expected);
        };
        SendInputTestW(game, WM_KEYDOWN);
        SendInputTestW(game, WM_KEYUP);
        observe("1,1,0");
        SendInputTestW(game, WM_KEYDOWN);
        observe("2,1,1");
        SendInputTestW(game, WM_KEYDOWN, true);
        observe("2,1,1");
        for (char const* phase : {"input.leave", "input.empty", "input.enter", "input.resumed"})
        {
            ctx.pWindowSystem->UpdateSystem();
            int rc = tick(phase);
            check(rc == expectedTick, std::string(phase) + ": " + host->LastError());
            check(FindInputTestGameWindow() == game && GetFocus() == game, "changing scene replaced the input target");
        }
        char transition[16]{};
        GetEnvironmentVariableA("CASCADED_INPUT_TRANSITION", transition, sizeof(transition));
        check(std::string(transition) == "matched", "missing cross-scene input observations");
        SendInputTestW(game, WM_KEYUP);
        observe("2,2,0");
        for (int n = 0; n < 200; ++n) {
            char value[16]{};
            GetEnvironmentVariableA("CASCADED_INPUT_WORKER", value, sizeof(value));
            if (std::string(value) == "matched") break;
            check(n < 199, "standalone worker failed to retain the older input snapshot");
            tick("input.observe");
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        tick("close");
    }
    CA_LOG("Referenced scene meshes and v3 camera views passed");
}

void TestSourceImporters(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s", detail.c_str());
		CA_LOG("[TestSourceImporters 失败] {}", detail);
		throw std::runtime_error(code);
	};

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_SRCIMPORT_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_SRCIMPORT_HOST", std::string("托管侧不可用：") + pScriptHost->LastError());
	}
	if (ctx.pResourceManagingSystem == nullptr)
	{
		fail("E_SRCIMPORT_RESOURCE", "取不到 ResourceManagingSystem（资源模块没加载成功）");
	}
	if (ctx.pImportingSystem == nullptr)
	{
		fail("E_SRCIMPORT_RESOURCE", "取不到 ResourceImportingSystem（ScanSourceDirectory 属它，不是 ResourceManagingSystem）");
	}

	// ---- ⓪ 工作区、真实资产快照与写死夹具 ----
	// unified-content-resource-model 3.3：源目录搬进**临时工程根的内容根**（<工程根>/CAResources），
	// 这样资产浏览器（枚举根 = 内容根）看到的正是这些源文件；② 产物仍落临时资源根（workspace/root）。
	const std::string backend(ctx.backendName.c_str());
	const std::filesystem::path workspace =
		cacore::CascadedTemp::Root() / ("CascadedSourceImporters_" + backend);
	const std::filesystem::path projectRoot = workspace / "project";
	const std::filesystem::path root = workspace / "root";
	const std::filesystem::path sourceRoot = projectRoot / "CAResources";
	const std::filesystem::path readings = workspace / "readings.txt";
	std::error_code filesystemError;
	std::filesystem::remove_all(workspace, filesystemError);
	std::filesystem::create_directories(root, filesystemError);
	std::filesystem::create_directories(sourceRoot / "Images" / "A", filesystemError);
	std::filesystem::create_directories(sourceRoot / "Models", filesystemError);

	// 内容根里额外放两个**产物**（.tex / .mesh）：资产浏览器按 kind 隐藏它们 —— 判据不是"它们不在枚举范围"。
	if (!WriteWholeFileBytes(sourceRoot / "Images" / "A" / "Probe.tex", std::vector<unsigned char>(24, 't')) ||
		!WriteWholeFileBytes(sourceRoot / "Models" / "Probe.mesh", std::vector<unsigned char>(24, 'm')))
	{
		fail("E_SRCIMPORT_FIXTURE", "写内容根里的产物夹具失败（Probe.tex / Probe.mesh）");
	}

	FileByteSnapshot realAssetsBefore;
	if (!SnapshotFiles(std::filesystem::path(ctx.assetPath.c_str()), realAssetsBefore))
	{
		fail("E_SRCIMPORT_SNAPSHOT", "读真实 CAAssets 快照失败（临时根隔离判据没有基线）");
	}

	// 写死的夹具像素：4×4 RGBA8，第 i 个字节 = i + 1；改源版本 = 255 - i；RGB 版本第 i 个字节 = 3i + 1。
	std::vector<unsigned char> fixturePixels(64);
	std::vector<unsigned char> changedPixels(64);
	for (int index = 0; index < 64; ++index)
	{
		fixturePixels[static_cast<size_t>(index)] = static_cast<unsigned char>(index + 1);
		changedPixels[static_cast<size_t>(index)] = static_cast<unsigned char>(255 - index);
	}
	std::vector<unsigned char> rgbPixels(48);
	for (int index = 0; index < 48; ++index)
	{
		rgbPixels[static_cast<size_t>(index)] = static_cast<unsigned char>(index * 3 + 1);
	}

	auto writePng = [](std::filesystem::path const& path, int width, int height, int comp,
	                   std::vector<unsigned char> const& pixels, int filter) -> bool {
		stbi_write_force_png_filter = filter;
		const int written = stbi_write_png(path.generic_string().c_str(), width, height, comp, pixels.data(),
			width * comp);
		stbi_write_force_png_filter = -1; // 进程内全局变量：用完立刻还原，别影响别的用例
		return written != 0;
	};

	// 五滤波各一张（filter 0..4）；filter 0 那张随后把 IDAT 拆成 3 块，顺带覆盖"多 IDAT 拼接"。
	if (!writePng(sourceRoot / "Images" / "A" / "Test.png", 4, 4, 4, fixturePixels, 0) ||
		!writePng(sourceRoot / "Images" / "A" / "Test1.png", 4, 4, 4, fixturePixels, 1) ||
		!writePng(sourceRoot / "Images" / "A" / "Test2.png", 4, 4, 4, fixturePixels, 2) ||
		!writePng(sourceRoot / "Images" / "A" / "Test3.png", 4, 4, 4, fixturePixels, 3) ||
		!writePng(sourceRoot / "Images" / "A" / "Test4.png", 4, 4, 4, fixturePixels, 4) ||
		!writePng(sourceRoot / "Images" / "A" / "Rgb.png", 4, 4, 3, rgbPixels, 0))
	{
		fail("E_SRCIMPORT_FIXTURE", "写 PNG 夹具失败（stbi_write_png 返回 0）");
	}
	{
		std::vector<unsigned char> bytes;
		if (!ReadWholeFileBytes(sourceRoot / "Images" / "A" / "Test.png", &bytes))
		{
			fail("E_SRCIMPORT_FIXTURE", "读回 Images/A/Test.png 失败");
		}
		const std::vector<unsigned char> split = SplitPngIdatChunks(bytes, 3);
		if (split.empty() || !WriteWholeFileBytes(sourceRoot / "Images" / "A" / "Test.png", split))
		{
			fail("E_SRCIMPORT_FIXTURE", "把 Images/A/Test.png 的 IDAT 拆成 3 块失败（多 IDAT 夹具没造出来）");
		}
	}

	// 立方体：8 个顶点 + 6 个四边面（扇形三角化 → 12 个三角 = 36 个索引）+ 1 个未被引用的顶点（保留）。
	const std::vector<float> cubePositions = {
		0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f,
		0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f,
		2.0f, 2.0f, 2.0f,
	};
	const std::vector<uint32_t> cubeIndices = {
		0, 1, 2, 0, 2, 3,
		4, 7, 6, 4, 6, 5,
		0, 4, 5, 0, 5, 1,
		1, 5, 6, 1, 6, 2,
		2, 6, 7, 2, 7, 3,
		0, 4, 7, 0, 7, 3,
	};
	auto buildObj = [&](float lastX, float lastY, float lastZ) {
		std::ostringstream text;
		text << "# source-importers-png-obj 夹具：立方体 6 个四边面（扇形三角化成 12 个三角）+ 一个未引用顶点\n";
		for (int vertex = 0; vertex < 8; ++vertex)
		{
			text << "v " << cubePositions[static_cast<size_t>(vertex) * 3] << " "
			     << cubePositions[static_cast<size_t>(vertex) * 3 + 1] << " "
			     << cubePositions[static_cast<size_t>(vertex) * 3 + 2] << "\n";
		}
		text << "v " << lastX << " " << lastY << " " << lastZ << "\n";
		text << "f 1 2 3 4\n";
		text << "f 5 8 7 6\n";
		text << "f 1 5 6 2\n";
		text << "f 2 6 7 3\n";
		text << "f 3 7 8 4\n";
		// 负索引按 OBJ 语义相对**当前**顶点数：这里已经写了 9 个顶点（8 个立方体 + 1 个未引用），
		// 所以 -9 = 第 1 个（索引 0）、-5 = 第 5 个（4）、-2 = 第 8 个（7）、-6 = 第 4 个（3），
		// 与前面 `f 1 5 6 2` 等正面用的是同一组角，期望三角化结果仍是 (0,4,7)/(0,7,3)。
		text << "f -9 -5 -2 -6\n";
		const std::string textBytes = text.str();
		return std::vector<unsigned char>(textBytes.begin(), textBytes.end());
	};
	if (!WriteWholeFileBytes(sourceRoot / "Models" / "B.obj", buildObj(2.0f, 2.0f, 2.0f)))
	{
		fail("E_SRCIMPORT_FIXTURE", "写 Models/B.obj 失败");
	}

	struct TextureCase
	{
		std::string relativeSource;
		std::string relativeAsset;
		std::vector<unsigned char> expected;
	};
	// 顺序 = 源相对路径的序数排序（导入器按它枚举，NextPath 顺序逐字可核）。
	std::vector<TextureCase> textureCases = {
		{ "Images/A/Rgb.png", "Images/A/Rgb.tex", ExpectedTextureBytes(ExpandRgbToRgba(rgbPixels), 4, 4) },
		{ "Images/A/Test.png", "Images/A/Test.tex", ExpectedTextureBytes(fixturePixels, 4, 4) },
		{ "Images/A/Test1.png", "Images/A/Test1.tex", ExpectedTextureBytes(fixturePixels, 4, 4) },
		{ "Images/A/Test2.png", "Images/A/Test2.tex", ExpectedTextureBytes(fixturePixels, 4, 4) },
		{ "Images/A/Test3.png", "Images/A/Test3.tex", ExpectedTextureBytes(fixturePixels, 4, 4) },
		{ "Images/A/Test4.png", "Images/A/Test4.tex", ExpectedTextureBytes(fixturePixels, 4, 4) },
	};
	const std::string meshPath = "Models/B.mesh";
	const std::vector<unsigned char> meshExpected = ExpectedMeshBytes(cubePositions, cubeIndices);
	// 文件大小写死：4×4 RGBA8 的 CATX = 28 + 64 = 92；9 顶点 / 36 索引的 CAMH = 32 + 216 + 144 = 392。
	if (textureCases[0].expected.size() != 92u || meshExpected.size() != 392u)
	{
		fail("E_SRCIMPORT_FIXTURE", "写死预期字节的长度不对（CATX 应当 92、CAMH 应当 392）");
	}

	struct SourceImporterEnvGuard
	{
		TestContext* context = nullptr;
		std::filesystem::path workspacePath;
		~SourceImporterEnvGuard()
		{
			::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS", nullptr);
			::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_PHASE", nullptr);
			::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_READINGS", nullptr);
			::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_DIR", nullptr);
			::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_CAPTURE", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL_SELFTEST", nullptr);
			// editor-imgui-shell：UI 门控与捕获间隔（残留会把后续用例拖进 imgui 壳模式或改捕获节奏）。
			::SetEnvironmentVariableA("CASCADED_EDITOR_UI", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE_SELFTEST", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE_CAPTURE", nullptr);
			if (context != nullptr && context->pResourceManagingSystem != nullptr)
			{
				context->pResourceManagingSystem->SetResourceRootPath("");
			}
			std::error_code ignored;
			std::filesystem::remove_all(workspacePath, ignored);
		}
	} envGuard{ &ctx, workspace };

	::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS", nullptr); // 门控关：先验零行为
	::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_PHASE", "");
	::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_READINGS", readings.generic_string().c_str());
	::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_DIR", sourceRoot.generic_string().c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR", nullptr); // 外部遗留开关不许偷偷把编辑器拉起来
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	std::filesystem::remove(readings, filesystemError);
	ctx.pResourceManagingSystem->SetResourceRootPath(root.generic_string());
	const std::string baselineError = pScriptHost->LastError();

	auto pumpPhase = [&](char const* phase) {
		::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_PHASE", phase);
		pScriptHost->Tick(0.016);
		ctx.pWindowSystem->UpdateSystem();
		const std::string hostError = pScriptHost->LastError();
		if (hostError != baselineError)
		{
			fail("E_SRCIMPORT_HOST", std::string("阶段 ") + phase + " 之后宿主 LastError 非空：" + hostError +
				"（读数：" + ReadProbeValue(readings, "driver_error") + "）");
		}
	};
	auto read = [&](char const* key) { return ReadProbeValue(readings, key); };
	auto readU64 = [&](char const* key) -> uint64_t { return std::strtoull(read(key).c_str(), nullptr, 10); };

	// 真实着色器库对象：main 的启动扫描（真实 CAResources）之后注册表里就是它。本用例前几轮扫描会用
	// 空库替换掉注册表里的登记，所以先抓住对象本身，起编辑器之前再装回注册表（不重编、不写文件）。
	const std::string shaderLibraryPath =
		(backend == "d3d12") ? "D3D12ShaderLibrary.shLib" : "VulkanShaderLibrary.shLib";
	const castl::shared_ptr<resource_management::IResource> realShaderLibrary =
		ctx.pResourceManagingSystem->GetResource(shaderLibraryPath);
	if (!realShaderLibrary)
	{
		fail("E_SRCIMPORT_SHADERLIB", "启动扫描之后注册表里没有 " + shaderLibraryPath +
			"（编辑器建 scene view 需要真实着色器库，本用例后面要把它装回注册表）");
	}

	// ---- ⓪ 门控关零行为：读数无活动 + 临时资源根无新文件 ----
	pumpPhase("create-importers");
	pumpPhase("report-round-1");
	{
		std::error_code existsError;
		const bool readingsExist = std::filesystem::exists(readings, existsError);
		if (readingsExist && std::filesystem::file_size(readings, existsError) != 0u)
		{
			fail("E_SRCIMPORT_GATE_OFF", "门控关时读数文件有活动（第一条：" + read("phase") + "）");
		}
		if (!std::filesystem::is_empty(root, existsError))
		{
			fail("E_SRCIMPORT_GATE_OFF", "门控关时临时资源根出现新文件（零落盘判据不成立）");
		}
		CA_LOG("[TestSourceImporters ⓪] 门控关零行为：读数无活动、临时根无新文件"
		       "（CASCADED_SOURCE_IMPORTERS 未设；临时资源根 {}）", root.generic_string());
	}

	// ---- 反向函数表：必须用 CSharpHost 那一份（句柄表是 EXE/DLL 各一份）----
	std::vector<unsigned char> importerTableStorage;
	std::vector<unsigned char> productionsTableStorage;
	std::vector<unsigned char> resourceTableStorage;
	auto* importerTable = FetchReverseTable<resource_management__ResourceImporterApi_v2>(
		pScriptHost, kBindingInterfaceIdresource_management__ResourceImporter, importerTableStorage);
	auto* productionsTable = FetchReverseTable<resource_management__ResourceImporterProductionsApi_v2>(
		pScriptHost, kBindingInterfaceIdresource_management__ResourceImporterProductions,
		productionsTableStorage);
	auto* resourceTable = FetchReverseTable<resource_management__IResourceApi_v2>(
		pScriptHost, kBindingInterfaceIdresource_management__IResource, resourceTableStorage);
	if (importerTable == nullptr || productionsTable == nullptr || resourceTable == nullptr)
	{
		fail("E_SRCIMPORT_TABLE", "取不到反向函数表（ResourceImporter / ResourceImporterProductions / IResource）");
	}

	// ---- ① 门控开：C# 造导入器强句柄 → C++ ResolveImpl → AddImporter ----
	::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS", "1");
	CA_LOG("[TestSourceImporters ①] 门控开 CASCADED_SOURCE_IMPORTERS=1；源根（CASCADED_SOURCE_IMPORTERS_DIR）={}；"
	       "临时资源根={}；读数文件={}", sourceRoot.generic_string(), root.generic_string(),
	       readings.generic_string());
	pumpPhase("create-importers");
	const uint64_t pngImporterHandle = readU64("png_importer_handle");
	const uint64_t objImporterHandle = readU64("obj_importer_handle");
	if (pngImporterHandle == 0u || objImporterHandle == 0u)
	{
		fail("E_SRCIMPORT_HANDLE", "C# 导入器没有强句柄（读数 png_importer_handle / obj_importer_handle 有 0）");
	}
	if (read("png_importer_type") != "PngTextureImporter" || read("obj_importer_type") != "ObjMeshImporter")
	{
		fail("E_SRCIMPORT_TYPE", "导入器具体类型读数不对：png=" + read("png_importer_type") +
			"、obj=" + read("obj_importer_type"));
	}
	if (read("png_importer_tags") != "CSharp;Source;PNG" || read("obj_importer_tags") != "CSharp;Source;OBJ")
	{
		fail("E_SRCIMPORT_TAGS", "GetTags 读数不对：png=\"" + read("png_importer_tags") + "\"、obj=\"" +
			read("obj_importer_tags") + "\"");
	}
	if (read("png_importer_base_type") != "ResourceImporterBase" ||
		read("obj_importer_base_type") != "ResourceImporterBase")
	{
		fail("E_SRCIMPORT_BASE", "反向基类名不是 ResourceImporterBase：png=" + read("png_importer_base_type") +
			"、obj=" + read("obj_importer_base_type"));
	}
	if (read("png_importer_keepalive") != "1" || read("obj_importer_keepalive") != "1")
	{
		fail("E_SRCIMPORT_KEEPALIVE", "导入器注册后的保活计数不是 1：png=" + read("png_importer_keepalive") +
			"、obj=" + read("obj_importer_keepalive"));
	}
	if (read("png_source_directory") != sourceRoot.generic_string() ||
		read("obj_source_directory") != sourceRoot.generic_string())
	{
		fail("E_SRCIMPORT_SOURCE_DIR", "GetSourceDirectory 读数不是 CASCADED_SOURCE_IMPORTERS_DIR：" +
			read("png_source_directory"));
	}
	resource_management::ResourceImporter* pngImporter =
		static_cast<resource_management::ResourceImporter*>(importerTable->ResolveImpl(pngImporterHandle));
	resource_management::ResourceImporter* objImporter =
		static_cast<resource_management::ResourceImporter*>(importerTable->ResolveImpl(objImporterHandle));
	if (pngImporter == nullptr || objImporter == nullptr)
	{
		fail("E_SRCIMPORT_RESOLVE", "ResolveImpl(导入器强句柄) 返回空（句柄查不到代理）");
	}
	ctx.pImportingSystem->AddImporter(pngImporter);
	ctx.pImportingSystem->AddImporter(objImporter);

	auto requireFileBytes = [&](std::string const& relative, std::vector<unsigned char> const& expected,
	                            char const* code) {
		std::vector<unsigned char> actual;
		const std::filesystem::path file = root / relative;
		if (!ReadWholeFileBytes(file, &actual))
		{
			fail(code, "② 产物没有落盘（镜像路径 " + relative + "）");
		}
		if (actual == expected)
		{
			return;
		}
		size_t at = 0;
		while (at < actual.size() && at < expected.size() && actual[at] == expected[at])
		{
			++at;
		}
		char detail[640] = {};
		std::snprintf(detail, sizeof(detail),
			"② 落盘字节与写死预期不符：%s（实际 %zu 字节、期望 %zu 字节；首个不同字节偏移 %zu：实际 %s、期望 %s）",
			relative.c_str(), actual.size(), expected.size(), at,
			at < actual.size() ? std::to_string(static_cast<int>(actual[at])).c_str() : "<越界>",
			at < expected.size() ? std::to_string(static_cast<int>(expected[at])).c_str() : "<越界>");
		fail(code, detail);
	};

	// ---- ① 第一次扫描：五滤波 + RGB + 四边面 OBJ → 镜像路径落盘 + 裸字节对拍 + HasResource ----
	ctx.pImportingSystem->ScanSourceDirectory(sourceRoot.generic_string());
	pumpPhase("report-round-1");
	if (read("png_produce_count") != "1" || read("obj_produce_count") != "1")
	{
		fail("E_SRCIMPORT_PRODUCE", "第一次扫描后 Produce 次数不是 1：png=" + read("png_produce_count") +
			"、obj=" + read("obj_produce_count"));
	}
	if (read("png_round1_count") != std::to_string(static_cast<int>(textureCases.size())) ||
		read("obj_round1_count") != "1")
	{
		fail("E_SRCIMPORT_COUNT", "产出条数不对：png=" + read("png_round1_count") + "（期望 " +
			std::to_string(static_cast<int>(textureCases.size())) + "）、obj=" + read("obj_round1_count"));
	}
	std::vector<uint64_t> round1PngHandles;
	for (size_t index = 0; index < textureCases.size(); ++index)
	{
		const std::string pathKey = "png_round1_path_" + std::to_string(index);
		if (read(pathKey.c_str()) != textureCases[index].relativeAsset)
		{
			fail("E_SRCIMPORT_NEXT_PATH", "NextPath 不是镜像路径：第 " + std::to_string(index) + " 条读 \"" +
				read(pathKey.c_str()) + "\"、期望 \"" + textureCases[index].relativeAsset + "\"");
		}
		const uint64_t handle = readU64(("png_round1_handle_" + std::to_string(index)).c_str());
		if (handle == 0u)
		{
			fail("E_SRCIMPORT_ASSET_HANDLE", "第 " + std::to_string(index) + " 条产出没有借用句柄（CreateProxy 没发句柄）");
		}
		if (read(("png_round1_keepalive_" + std::to_string(index)).c_str()) != "1")
		{
			fail("E_SRCIMPORT_ASSET_KEEPALIVE", "第 " + std::to_string(index) + " 条产出注册后保活计数不是 1");
		}
		round1PngHandles.push_back(handle);
		requireFileBytes(textureCases[index].relativeAsset, textureCases[index].expected, "E_SRCIMPORT_BYTES");
	}
	const uint64_t round1ObjHandle = readU64("obj_round1_handle_0");
	if (read("obj_round1_path_0") != meshPath || round1ObjHandle == 0u)
	{
		fail("E_SRCIMPORT_NEXT_PATH", "OBJ 的 NextPath / 句柄不对：path=\"" + read("obj_round1_path_0") + "\"");
	}
	requireFileBytes(meshPath, meshExpected, "E_SRCIMPORT_BYTES");
	for (TextureCase const& fixture : textureCases)
	{
		if (!ctx.pResourceManagingSystem->HasResource(fixture.relativeAsset))
		{
			fail("E_SRCIMPORT_REGISTER", "管线没有注册镜像路径 " + fixture.relativeAsset + "（HasResource 假）");
		}
	}
	if (!ctx.pResourceManagingSystem->HasResource(meshPath))
	{
		fail("E_SRCIMPORT_REGISTER", "管线没有注册镜像路径 " + meshPath + "（HasResource 假）");
	}
	CA_LOG("[TestSourceImporters ①] 五滤波 + RGB + 四边面 OBJ：6 张 tex 与 1 个 mesh 的镜像路径落盘、"
	       "裸字节与写死预期一致、HasResource 真");

	// ---- ③ 重导入：第二轮新对象（旧句柄 1001）+ 落盘字节不变 ----
	{
		auto firstTexture = ctx.pResourceManagingSystem->GetResource("Images/A/Test.tex");
		if (!firstTexture)
		{
			fail("E_SRCIMPORT_GET", "第一次扫描后按镜像路径取不到 Images/A/Test.tex");
		}
		resource_management::IResource* const firstTextureRaw = firstTexture.get();
		firstTexture.reset(); // 注册表是唯一强所有者：本地再持一份，旧代理就不会退役
		ctx.pImportingSystem->ScanSourceDirectory(sourceRoot.generic_string());
		pumpPhase("report-round-2");
		if (read("png_produce_count") != "2" || read("obj_produce_count") != "2")
		{
			fail("E_SRCIMPORT_PRODUCE_2", "第二次扫描后 Produce 次数不是 2：png=" + read("png_produce_count") +
				"、obj=" + read("obj_produce_count"));
		}
		std::vector<uint64_t> round2PngHandles;
		for (size_t index = 0; index < textureCases.size(); ++index)
		{
			const uint64_t handle = readU64(("png_round2_handle_" + std::to_string(index)).c_str());
			if (handle == 0u || handle == round1PngHandles[index])
			{
				fail("E_SRCIMPORT_NEW_OBJECT", "重导入第 " + std::to_string(index) +
					" 条没有新句柄（0 或复用了第一轮的句柄）");
			}
			if (read(("png_round2_keepalive_" + std::to_string(index)).c_str()) != "1")
			{
				fail("E_SRCIMPORT_NEW_OBJECT", "重导入第 " + std::to_string(index) + " 条保活计数不是 1");
			}
			round2PngHandles.push_back(handle);
			requireFileBytes(textureCases[index].relativeAsset, textureCases[index].expected,
				"E_SRCIMPORT_REIMPORT_BYTES");
		}
		const uint64_t round2ObjHandle = readU64("obj_round2_handle_0");
		if (round2ObjHandle == 0u || round2ObjHandle == round1ObjHandle)
		{
			fail("E_SRCIMPORT_NEW_OBJECT", "重导入的 OBJ 产出没有新句柄");
		}
		requireFileBytes(meshPath, meshExpected, "E_SRCIMPORT_REIMPORT_BYTES");
		// 旧代理在替换时退役：判据是旧借用句柄按代际失效（ReleaseImpl == 1001）。
		for (size_t index = 0; index < round1PngHandles.size(); ++index)
		{
			if (resourceTable->ReleaseImpl(round1PngHandles[index]) != 1001)
			{
				fail("E_SRCIMPORT_OLD_RELEASE", "重导入之后第一轮第 " + std::to_string(index) +
					" 条句柄没有按代际失效（旧代理可能没被替换释放）");
			}
		}
		if (resourceTable->ReleaseImpl(round1ObjHandle) != 1001)
		{
			fail("E_SRCIMPORT_OLD_RELEASE", "重导入之后第一轮 OBJ 句柄没有按代际失效");
		}
		auto secondTexture = ctx.pResourceManagingSystem->GetResource("Images/A/Test.tex");
		if (!secondTexture || secondTexture.get() == firstTextureRaw)
		{
			fail("E_SRCIMPORT_REPLACE", "重导入替换没有生效：消费者还拿到旧对象（或取不到对象）");
		}
		secondTexture.reset();
		CA_LOG("[TestSourceImporters ③] 重导入：第二轮新句柄、旧句柄 ReleaseImpl 全 1001、落盘字节仍等于写死预期");
	}

	// ---- ④ 源变动重建：改源 PNG / OBJ 内容重扫 → ② 产物 == 新源对应字节（与改前不同）----
	{
		if (!writePng(sourceRoot / "Images" / "A" / "Test.png", 4, 4, 4, changedPixels, 0))
		{
			fail("E_SRCIMPORT_REBUILD", "改源 PNG 失败（stbi_write_png 返回 0）");
		}
		if (!WriteWholeFileBytes(sourceRoot / "Models" / "B.obj", buildObj(3.0f, 3.0f, 3.0f)))
		{
			fail("E_SRCIMPORT_REBUILD", "改源 OBJ 失败");
		}
		std::vector<float> changedPositions = cubePositions;
		changedPositions[24] = 3.0f;
		changedPositions[25] = 3.0f;
		changedPositions[26] = 3.0f;
		const std::vector<unsigned char> changedTextureExpected = ExpectedTextureBytes(changedPixels, 4, 4);
		const std::vector<unsigned char> changedMeshExpected = ExpectedMeshBytes(changedPositions, cubeIndices);

		ctx.pImportingSystem->ScanSourceDirectory(sourceRoot.generic_string());
		pumpPhase("report-round-3");
		if (read("png_produce_count") != "3" || read("obj_produce_count") != "3")
		{
			fail("E_SRCIMPORT_PRODUCE_3", "第三次扫描后 Produce 次数不是 3：png=" + read("png_produce_count") +
				"、obj=" + read("obj_produce_count"));
		}
		requireFileBytes("Images/A/Test.tex", changedTextureExpected, "E_SRCIMPORT_REBUILD");
		requireFileBytes(meshPath, changedMeshExpected, "E_SRCIMPORT_REBUILD");
		{
			std::vector<unsigned char> textureBytes;
			std::vector<unsigned char> meshBytes;
			if (!ReadWholeFileBytes(root / "Images" / "A" / "Test.tex", &textureBytes) ||
				!ReadWholeFileBytes(root / meshPath, &meshBytes))
			{
				fail("E_SRCIMPORT_REBUILD", "读 ② 产物失败");
			}
			if (textureBytes == textureCases[1].expected)
			{
				fail("E_SRCIMPORT_REBUILD", "改源之后 Images/A/Test.tex 没变（源变动没有触发重建）");
			}
			if (meshBytes == meshExpected)
			{
				fail("E_SRCIMPORT_REBUILD", "改源之后 Models/B.mesh 没变（源变动没有触发重建）");
			}
		}
		const uint64_t round3TextureHandle = readU64("png_round3_handle_1");
		if (round3TextureHandle == 0u || read("png_round3_count") != std::to_string(static_cast<int>(textureCases.size())))
		{
			fail("E_SRCIMPORT_REBUILD", "第三轮产出的条数 / 句柄不对");
		}
		CA_LOG("[TestSourceImporters ④] 源变动重建：改源 PNG/OBJ 后重扫，② 产物重建为新源对应字节（与改前不同）");
	}

	// ---- ①b 起编辑器之前：把真实 ShaderLibrary 装回注册表 ----
	// 本用例的前几轮扫描都拿临时源根当扫描根，那里没有着色器源，着色器导入器产的是**空库**并由管线
	// 注册成 `<后端>ShaderLibrary.shLib`（日志里 `Import complete. Files=0 ...` 那两行）。编辑器建
	// scene view 时要用真实库里的 `Shaders/Test/TestSimpleTriangle`（渲染后端走
	// `GetOrLoadResource<ShaderLibrary>("<后端>ShaderLibrary.shLib")`），空库会让着色器查找断在
	// `ShaderLibrary::GetShaderFileInfo` 的调试断点（0x80000003）—— 所以起编辑器之前装回真实库。
	// 做法：启动扫描之后先抓住真实库（`realShaderLibrary`），这里把它换回注册表（同一个对象），
	// 不重编着色器、不写任何文件；真实 CAAssets 与临时根的文件都不动（⑥ 整段复核）。
	{
		if (!ctx.pResourceManagingSystem->ReleaseResource(shaderLibraryPath))
		{
			fail("E_SRCIMPORT_SHADERLIB", "释放空着色器库失败（注册表里没有 " + shaderLibraryPath + "）");
		}
		ctx.pResourceManagingSystem->RegisterResource(shaderLibraryPath, realShaderLibrary);
		if (ctx.pResourceManagingSystem->GetResource(shaderLibraryPath).get() != realShaderLibrary.get())
		{
			fail("E_SRCIMPORT_SHADERLIB", "注册表没有装回同一个真实着色器库对象：" + shaderLibraryPath);
		}
		// 把临时根里的库文件同步成注册表里的真实库（否则根里留着第 3 轮的 40 字节空库文件，
		// 与注册表对象不一致）；7 个资产的字节重写后不变（序列化确定性）。
		ctx.pResourceManagingSystem->SerializeAll();
		CA_LOG("[TestSourceImporters ①b] 真实着色器库已装回注册表：{}（启动扫描时抓住的同一个对象，未被空库替换）",
		       shaderLibraryPath);
	}

	// ---- ② 资产浏览器 list-assets：内容根的源条目（path 相对内容根 / kind=file）+ 产物按 kind 隐藏 ----
	{
		const int editorPort = 18394; // 避开既有编辑器用例的 18390/18391/18392/18393
		const char* editorReadingsPath = "test_output/source_importers_editor_readings.txt";
		std::filesystem::create_directories("test_output", filesystemError);
		std::filesystem::remove(editorReadingsPath, filesystemError);
		::SetEnvironmentVariableA("CASCADED_EDITOR", "1");
		::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", std::to_string(editorPort).c_str());
		::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", editorReadingsPath);
		// unified-content-resource-model 3.1 / 3.3：枚举根是**内容根**（= 本用例的临时源目录），工程根钉死到
		// workspace/project；源显示关掉（本用例只断言内容根源文件叶子与产物隐藏，源显示的 shLib 映射由
		// TestCodeSourceDisplay 覆盖）。
		::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", "off");
		::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", projectRoot.generic_string().c_str());
		// 3.2 视觉验收的抓窗钩子（test 侧）：主循环设 CASCADED_SOURCE_IMPORTERS_CAPTURE=<png 路径> 时，
		// 映射到编辑器既有的 dock 抓窗自检钩子 `CASCADED_EDITOR_SELFTEST=capture-dock=<png>`
		//（EditorWindow 在 dock 控制器就绪后每 30 帧用 CapturePreviewAsync 覆盖落盘，不置前、不移动窗口）。
		// 路径按 Wide 读环境变量再按 Wide 写回：中文文件名（evidence/3.2-截图.png）不会被 ACP 转换弄坏。
		std::wstring capturePathWide;
		{
			const DWORD needed = ::GetEnvironmentVariableW(L"CASCADED_SOURCE_IMPORTERS_CAPTURE", nullptr, 0);
			if (needed > 0)
			{
				std::wstring buffer(static_cast<size_t>(needed), L'\0');
				const DWORD written =
					::GetEnvironmentVariableW(L"CASCADED_SOURCE_IMPORTERS_CAPTURE", buffer.data(), needed);
				if (written > 0 && written < needed)
				{
					buffer.resize(static_cast<size_t>(written));
					capturePathWide = buffer;
				}
			}
		}
		const std::filesystem::path capturePath(capturePathWide);
		const bool captureDock = !capturePathWide.empty();
		if (captureDock)
		{
			std::error_code captureError;
			std::filesystem::remove(capturePath, captureError); // 先删旧图，避免把上一轮的图当成本轮读数
			const std::wstring selftest = L"capture-dock=" + capturePathWide;
			::SetEnvironmentVariableW(L"CASCADED_EDITOR_SELFTEST", selftest.c_str());
		}
		else
		{
			::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
		}
		// 外部遗留的原型门控必须清掉：SPIKE=web-render 会起单控制器原型窗（没有底部 dock），
		// 本用例的 dockController/dockNav 就绪判据与 list-assets 都会对不上。
		::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE", nullptr);
		::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE_SELFTEST", nullptr);
		::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE_CAPTURE", nullptr);
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
		// WebView2 用户数据目录用默认（统一临时根下的 cascaded-editor-webview2，与既有编辑器用例同一条已验证路径）；
		// 外部若设过就清掉，免得指向一个不可用目录。
		::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", nullptr);

		// 编号 1 = 一个存活窗口（默认 IWindow 表面），编号 2 = 窗口系统：编辑器另建它自己的目标窗口。
		auto newWindow = ctx.pWindowSystem->NewWindow(640, 480, "Source Importers Test Host Window");
		auto windowKeepAlive = newWindow.lock();
		if (windowKeepAlive == nullptr)
		{
			fail("E_SRCIMPORT_EDITOR", "IWindowSystem::NewWindow 返回了空弱引用");
		}
		pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowKeepAlive.get());
		pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
		pScriptHost->Tick(0.016);
		ctx.pWindowSystem->UpdateSystem();

		HostProbeReadings editorReadings;
		bool editorReady = false;
		{
			const auto startedAt = std::chrono::steady_clock::now();
			int frames = 0;
			while (true)
			{
				const double elapsedMs =
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
				if (elapsedMs > 40000.0)
				{
					break;
				}
				++frames;
				pScriptHost->Tick(0.016);
				ctx.pWindowSystem->UpdateSystem();
				if ((frames % 5) == 0 && ReadEditorReadings(editorReadingsPath, &editorReadings) &&
					editorReadings.Get("objects") == "1" && editorReadings.I64("exec") > 0 &&
					editorReadings.Get("controller") == "1" && editorReadings.Get("nav") == "1" &&
					editorReadings.Get("dockController") == "1" && editorReadings.Get("dockNav") == "1")
				{
					editorReady = true;
					break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
		}
		if (!editorReady)
		{
			ReadEditorReadings(editorReadingsPath, &editorReadings);
			fail("E_SRCIMPORT_EDITOR", "编辑器 40 秒内没有进入运行态：objects=" + editorReadings.Get("objects") +
				" controller=" + editorReadings.Get("controller") + " dockController=" +
				editorReadings.Get("dockController") + " error=" + editorReadings.Get("error") +
				"；LastError=" + pScriptHost->LastError());
		}

		WsClient client;
		std::string wsError;
		if (!client.Connect(editorPort, wsError))
		{
			fail("E_SRCIMPORT_EDITOR_WS", wsError);
		}
		auto sendText = [&](std::string const& json) {
			if (!client.SendText(json, wsError))
			{
				fail("E_SRCIMPORT_EDITOR_WS", wsError);
			}
		};
		sendText("{\"type\":\"hello\",\"protocolVersion\":1}");
		{
			std::string welcome;
			const auto startedAt = std::chrono::steady_clock::now();
			while (true)
			{
				const double elapsedMs =
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
				if (elapsedMs > 5000.0)
				{
					fail("E_SRCIMPORT_EDITOR_WELCOME", "5 秒内没有收到 welcome");
				}
				std::string message;
				std::string receiveError;
				if (client.ReceiveText(message, 100, receiveError))
				{
					if (message.find("\"type\":\"welcome\"") != std::string::npos)
					{
						welcome = message;
						break;
					}
					continue;
				}
				if (receiveError.find("超时") == std::string::npos)
				{
					fail("E_SRCIMPORT_EDITOR_WELCOME", "握手期间连接被关闭：" + receiveError);
				}
				pScriptHost->Tick(0.016);
				ctx.pWindowSystem->UpdateSystem();
			}
			if (welcome.find("\"protocolVersion\":1") == std::string::npos)
			{
				fail("E_SRCIMPORT_EDITOR_WELCOME", "welcome 的 protocolVersion 不是 1：" + welcome);
			}
		}
		const int requestId = 401;
		sendText("{\"type\":\"command\",\"requestId\":401,\"command\":\"list-assets\"}");
		std::string result;
		std::vector<std::string> events;
		if (!PumpUntilResult(pScriptHost, ctx, client, requestId, result, events, 10000))
		{
			fail("E_SRCIMPORT_EDITOR_LIST", "list-assets 的 requestId=401 在 10 秒内没有 result");
		}
		if (result.find("\"ok\":true") == std::string::npos)
		{
			fail("E_SRCIMPORT_EDITOR_LIST", "list-assets 不是 ok：" + result);
		}
		const std::vector<std::string> entries = JsonAssetObjects(result);
		auto requireField = [&](std::string const& entry, char const* key, std::string const& expected) {
			std::string actual;
			if (!JsonFieldOf(entry, key, actual))
			{
				fail("E_SRCIMPORT_EDITOR_FIELD", std::string("条目缺字段 ") + key + "：" + entry);
			}
			if (actual != expected)
			{
				fail("E_SRCIMPORT_EDITOR_FIELD", std::string("条目字段 ") + key + " = \"" + actual +
					"\"，期望 \"" + expected + "\"；条目：" + entry);
			}
		};
		for (TextureCase const& fixture : textureCases)
		{
			// unified-content-resource-model 3.3：浏览器看的是**源条目**（内容根里的 .png 源文件，kind=file），
			// 不再看导入产物（.tex 已被按 kind 隐藏，且它本来就在资源根、不在内容根里）。
			const std::string sourceRelative = fixture.relativeSource;
			std::string entry;
			if (!FindAssetObject(entries, sourceRelative, entry))
			{
				fail("E_SRCIMPORT_EDITOR_LIST",
					"list-assets 结果里没有源条目 " + sourceRelative + "；结果：" + result);
			}
			requireField(entry, "path", sourceRelative);
			requireField(entry, "kind", "file");
			std::string offender;
			if (!JsonEntryHasOnlyPathAndKind(entry, offender))
			{
				fail("E_SRCIMPORT_EDITOR_FIELD", "条目多了没要求过的字段 \"" + offender + "\"：" + entry);
			}
		}
		{
			std::string entry;
			if (!FindAssetObject(entries, "Models/B.obj", entry))
			{
				fail("E_SRCIMPORT_EDITOR_LIST", "list-assets 结果里没有源条目 Models/B.obj；结果：" + result);
			}
			requireField(entry, "path", "Models/B.obj");
			requireField(entry, "kind", "file");
			std::string offender;
			if (!JsonEntryHasOnlyPathAndKind(entry, offender))
			{
				fail("E_SRCIMPORT_EDITOR_FIELD", "条目多了没要求过的字段 \"" + offender + "\"：" + entry);
			}
		}
		// 产物按 kind 隐藏：内容根里预置的 .tex / .mesh 一个都不许出现；条目数写死 = 6 png + 1 obj。
		for (char const* product : { "Images/A/Probe.tex", "Models/Probe.mesh" })
		{
			std::string entry;
			if (FindAssetObject(entries, product, entry))
			{
				fail("E_SRCIMPORT_EDITOR_PRODUCT", std::string("产物条目没有被隐藏：") + product + "；条目：" + entry);
			}
		}
		if (entries.size() != textureCases.size() + 1u)
		{
			fail("E_SRCIMPORT_EDITOR_LIST",
				"list-assets 条目数 " + std::to_string(entries.size()) + " ≠ 写死值 " +
					std::to_string(textureCases.size() + 1u) + "（6 png + 1 obj）；结果：" + result);
		}
		CA_LOG("[TestSourceImporters ②] 资产浏览器 list-assets：6 条 .png 源条目 + 1 条 .obj 源条目"
		       "（path 相对内容根 / kind=file），内容根里的 .tex/.mesh 产物被按 kind 隐藏");

		// 3.2 视觉验收（test 侧支撑）：设了 CASCADED_SOURCE_IMPORTERS_CAPTURE 就再推 ~3 秒的帧，
		// 让 dock 页面把 list-assets 的结果画出来、并让抓窗钩子（每 30 帧一张）覆盖落盘几张；
		// 这里只断言"确实抓到非空 PNG"，画面内容由主循环 read_image 核对。
		if (captureDock)
		{
			const auto captureStartedAt = std::chrono::steady_clock::now();
			int captureTicks = 0;
			while (true)
			{
				const double elapsedMs = std::chrono::duration<double, std::milli>(
					std::chrono::steady_clock::now() - captureStartedAt).count();
				if (elapsedMs > 3000.0)
				{
					break;
				}
				++captureTicks;
				pScriptHost->Tick(0.016);
				ctx.pWindowSystem->UpdateSystem();
				std::this_thread::sleep_for(std::chrono::milliseconds(6));
			}
			std::error_code captureError;
			std::uintmax_t captureSize = 0;
			if (std::filesystem::exists(capturePath, captureError))
			{
				captureSize = std::filesystem::file_size(capturePath, captureError);
			}
			if (captureSize == 0)
			{
				fail("E_SRCIMPORT_CAPTURE", "CASCADED_SOURCE_IMPORTERS_CAPTURE 设了但没抓到 dock 画面（" +
					WideToUtf8(capturePathWide) + "，推了 " + std::to_string(captureTicks) + " 帧）");
			}
			CA_LOG("[TestSourceImporters ②抓窗] dock 画面已落盘：{}（{} 字节，推了 {} 帧）",
			       WideToUtf8(capturePathWide), captureSize, captureTicks);
		}

		// 收尾：主动停服务（与 TestEditorAssetBrowser 同一判据），再关本用例的宿主窗口。
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
		pScriptHost->Tick(0.016);
		ctx.pWindowSystem->UpdateSystem();
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
		if (!LogContains(editorReadingsPath, "已关闭（测试请求停止"))
		{
			fail("E_SRCIMPORT_EDITOR_STOP", "CASCADED_EDITOR_STOP=1 之后没有服务关闭日志");
		}
		client.Close();
		windowKeepAlive->CloseWindow();
		windowKeepAlive.reset();
		ctx.pWindowSystem->UpdateSystem();
		::SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);
		::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr); // 抓窗钩子只在编辑器存活期有效
		if (pScriptHost->LastError() != baselineError)
		{
			fail("E_SRCIMPORT_HOST", std::string("编辑器收尾之后宿主 LastError 变了：") + pScriptHost->LastError());
		}
	}

	// ---- ⑤ 红态：坏 PNG / 坏 OBJ 一次扫描一例（好坏夹具分阶段，D5）----
	{
		std::vector<unsigned char> validFilter1;
		std::vector<unsigned char> validRgba;
		if (!ReadWholeFileBytes(sourceRoot / "Images" / "A" / "Test1.png", &validFilter1) ||
			!ReadWholeFileBytes(sourceRoot / "Images" / "A" / "Test.png", &validRgba))
		{
			fail("E_SRCIMPORT_RED_FIXTURE", "读回合法 PNG 失败（红态夹具没有基线）");
		}
		std::string fixtureError;
		std::vector<unsigned char> badSignature = validRgba;
		badSignature[1] ^= 0xFF;
		std::vector<unsigned char> badTruncated(validRgba.begin(), validRgba.end() - 20);
		const std::vector<unsigned char> badCrc = CorruptPngChunkCrc(validFilter1, fixtureError);
		const std::vector<unsigned char> badAdler = CorruptPngAdlerKeepingCrc(validFilter1, fixtureError);
		const std::vector<unsigned char> badGray = BuildPngHeaderOnly(2, 2, 8, 0, 0);
		const std::vector<unsigned char> badGrayAlpha = BuildPngHeaderOnly(2, 2, 8, 4, 0);
		const std::vector<unsigned char> badPalette = BuildPngHeaderOnly(2, 2, 8, 3, 0);
		const std::vector<unsigned char> bad16Bit = BuildPngHeaderOnly(2, 2, 16, 6, 0);
		const std::vector<unsigned char> badInterlaced = BuildPngHeaderOnly(2, 2, 8, 6, 1);

		const std::string badEmptyObj = "v 0 0 0\n";                                   // 有顶点没有面
		const std::string badIndexObj = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 4\n";        // 索引 4 越界
		const std::string badMissingObj = "f 1 2 3\n";                                  // 面引用了不存在的顶点
		const std::string badCoordinateObj = "v 1 2\n";                                 // 坐标缺分量

		struct RedCase
		{
			char const* label;
			char const* prefix;
			char const* fileName;
			std::vector<unsigned char> bytes;
			char const* expectedFragment;
		};
		std::vector<RedCase> redCases = {
			{ "bad-png-signature", "png", "BadSignature.png", badSignature, "签名" },
			{ "bad-png-truncated", "png", "BadTruncated.png", badTruncated, "截断" },
			{ "bad-png-crc", "png", "BadCrc.png", badCrc, "CRC32" },
			{ "bad-png-adler", "png", "BadAdler.png", badAdler, "adler32" },
			{ "bad-png-gray", "png", "BadGray.png", badGray, "灰度" },
			{ "bad-png-gray-alpha", "png", "BadGrayAlpha.png", badGrayAlpha, "灰度 + alpha" },
			{ "bad-png-palette", "png", "BadPalette.png", badPalette, "调色板" },
			{ "bad-png-16bit", "png", "Bad16Bit.png", bad16Bit, "位深" },
			{ "bad-png-interlaced", "png", "BadInterlaced.png", badInterlaced, "Adam7" },
			{ "bad-obj-empty", "obj", "BadEmpty.obj",
				std::vector<unsigned char>(badEmptyObj.begin(), badEmptyObj.end()), "空网格" },
			{ "bad-obj-index", "obj", "BadIndex.obj",
				std::vector<unsigned char>(badIndexObj.begin(), badIndexObj.end()), "越界" },
			{ "bad-obj-missing", "obj", "BadMissing.obj",
				std::vector<unsigned char>(badMissingObj.begin(), badMissingObj.end()), "越界" },
			{ "bad-obj-coordinate", "obj", "BadCoordinate.obj",
				std::vector<unsigned char>(badCoordinateObj.begin(), badCoordinateObj.end()), "个坐标" },
		};

		int pngErrorCount = 0;
		int objErrorCount = 0;
		for (RedCase const& red : redCases)
		{
			int expectedErrorCount = 0;
			if (std::strcmp(red.prefix, "obj") == 0)
			{
				++objErrorCount;
				expectedErrorCount = objErrorCount;
			}
			else
			{
				++pngErrorCount;
				expectedErrorCount = pngErrorCount;
			}
			if (red.bytes.empty())
			{
				fail("E_SRCIMPORT_RED_FIXTURE", std::string("红态夹具 ") + red.label + " 没造出来（" + fixtureError + "）");
			}
			const std::filesystem::path badDir = workspace / "bad" / red.label;
			std::error_code caseError;
			std::filesystem::remove_all(badDir, caseError);
			std::filesystem::create_directories(badDir, caseError);
			if (!WriteWholeFileBytes(badDir / red.fileName, red.bytes))
			{
				fail("E_SRCIMPORT_RED_FIXTURE", "写红态夹具失败：" + (badDir / red.fileName).generic_string());
			}
			::SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_DIR", badDir.generic_string().c_str());
			std::filesystem::remove(readings, caseError);
			FileByteSnapshot rootBefore;
			if (!SnapshotFiles(root, rootBefore))
			{
				fail("E_SRCIMPORT_RED", std::string("红态 ") + red.label + " 前读临时根快照失败");
			}

			std::string thrownText;
			int thrownCode = 0;
			try
			{
				ctx.pImportingSystem->ScanSourceDirectory(badDir.generic_string());
			}
			catch (cascaded_reverse::ReverseBindingError const& error)
			{
				thrownCode = error.Code();
				thrownText = error.what();
			}
			catch (std::exception const& error)
			{
				thrownText = error.what();
			}
			if (thrownCode != 1012)
			{
				fail("E_SRCIMPORT_RED", std::string("红态 ") + red.label + " 没有在管线边界变形为 1012（读到 " +
					std::to_string(thrownCode) + "：" + thrownText + "）");
			}
			if (thrownText.find("AssetFormatException") == std::string::npos ||
				thrownText.find(red.expectedFragment) == std::string::npos)
			{
				fail("E_SRCIMPORT_RED", std::string("红态 ") + red.label + " 的 1012 文本没有点名 " +
					red.expectedFragment + "：" + thrownText);
			}

			// C# 读数通道（D5）：类型 + 消息 + 源路径 + 计数都必须点名。
			const std::string typeKey = std::string(red.prefix) + "_error_type";
			const std::string messageKey = std::string(red.prefix) + "_error_message";
			const std::string pathKey = std::string(red.prefix) + "_error_asset_path";
			const std::string countKey = std::string(red.prefix) + "_error_count";
			if (read(typeKey.c_str()) != "AssetFormatException")
			{
				fail("E_SRCIMPORT_RED", std::string("红态 ") + red.label + " 的读数异常类型是 \"" +
					read(typeKey.c_str()) + "\"，期望 AssetFormatException");
			}
			if (read(messageKey.c_str()).find(red.expectedFragment) == std::string::npos)
			{
				fail("E_SRCIMPORT_RED", std::string("红态 ") + red.label + " 的读数是异常消息里没有 \"" +
					red.expectedFragment + "\"：" + read(messageKey.c_str()));
			}
			if (read(pathKey.c_str()) != red.fileName)
			{
				fail("E_SRCIMPORT_RED", std::string("红态 ") + red.label + " 的读数源路径是 \"" +
					read(pathKey.c_str()) + "\"、期望 \"" + red.fileName + "\"");
			}
			if (read(countKey.c_str()) != std::to_string(expectedErrorCount))
			{
				fail("E_SRCIMPORT_RED", std::string("红态 ") + red.label + " 的异常计数是 \"" +
					read(countKey.c_str()) + "\"、期望 \"" + std::to_string(expectedErrorCount) + "\"");
			}

			// 不落盘垃圾资产：临时根一个字节都没变。
			FileByteSnapshot rootAfter;
			if (!SnapshotFiles(root, rootAfter))
			{
				fail("E_SRCIMPORT_RED", std::string("红态 ") + red.label + " 后读临时根快照失败");
			}
			if (rootAfter != rootBefore)
			{
				fail("E_SRCIMPORT_RED", std::string("红态 ") + red.label + " 改动了临时资源根（不许落盘垃圾资产）");
			}
			CA_LOG("[TestSourceImporters ⑤] 红态 {}：管线边界错误码 {} + C# 读数点名 AssetFormatException（{}），"
			       "临时根字节不变", red.label, thrownCode, red.expectedFragment);
		}
	}

	// ---- ⑥ 真实 CAAssets 字节不变（临时根隔离判据整段收尾核）----
	{
		FileByteSnapshot realAssetsAfter;
		if (!SnapshotFiles(std::filesystem::path(ctx.assetPath.c_str()), realAssetsAfter))
		{
			fail("E_SRCIMPORT_ISOLATION", "收尾读真实 CAAssets 快照失败");
		}
		if (realAssetsAfter != realAssetsBefore)
		{
			fail("E_SRCIMPORT_ISOLATION", "真实 CAAssets 被改动了（临时根隔离不成立：shLib / 探针残留必须字节不变）");
		}
	}

	CA_LOG("TestSourceImporters 通过：门控关零行为 → 门控开测试驱动接入（C# 句柄 → ResolveImpl → "
	       "AddImporter → ScanSourceDirectory）→ 五滤波 + 多 IDAT + RGB + 四边面 OBJ 的镜像路径落盘与裸字节"
	       "对拍 → 资产浏览器 list-assets 源条目（path 相对内容根）+ 产物隐藏 → 重导入新对象（旧句柄 1001）→ "
	       "源变动重建 → 13 个红态读数点名 → 真实 CAAssets 字节不变");
}

// ---- TestCodeSourceDisplay（editor-code-source-display 3.1，第 26 用例；unified-content-resource-model 3.3 重写）----
//
// **独立进程用例**（与 TestEditorAssetBrowser / TestSourceImporters 同一理由：编辑器服务是进程级一次性
// 状态机；本用例还要换资源根 / 工程根）：`GPUBackendTester.exe --test TestCodeSourceDisplay`。
// 进 `--list`，**不进**全量同进程顺序跑（全量是 Main.cpp 硬编码的那 22 条）。
//
// 覆盖（unified-content-resource-model 3.1 / 3.3；原 editor-code-source-display 判据按新模型重写）：
//   ⓪ 夹具：临时工程根 → 内容根 `CAResources`（用户 .cs 混放在 `Game/`、.slang 在 `Shaders/`、一个 obj 干扰、
//      一个 `Build/GameScripts.dll` 脚本产物）+ 资源根 `CAAssets`（两个**写死源路径串**的 shLib：Vulkan /
//      D3D12 两种序列化布局 + 一个路径不同的探针 shLib，三个都是产物）；
//   ① list-assets 断言（期望全部写死，asset-browser-v2 1.2 起共 14 条 = 7 条基线 + 7 条模块）：源条目逐条
//      path（**相对内容根**）+ kind、模块虚拟子条目（path=库文件名/源路径，kind=shader-module，
//      Vulkan 库 3 + D3D12 库 4）、条目**只有 path+kind
//      两字段**、两 shLib 去重无重复 path、缺源历史路径 kind=shader-source-missing、obj 不出现、引擎 .cs
//      （Scripting/）不出现、source-omitted 标记给出取回目录；内容根里的 .dll 与资源根的 shLib 全部按 kind 隐藏；
//      编辑器启动日志里注册的显示资源必须是 `(csharp-script, GameScripts.dll)`（旧 Scripting.Managed.dll 不再注册）；
//   ② 红态（同进程差分）：`CASCADED_EDITOR_SOURCE_DISPLAY=off` → 5 条内容根源叶子、提供者独有产出
//      （shader-source-missing / source-omitted / shader-module）各 0 条；翻回 on → 14 条恢复；
//   ③ 红态：工程根下没有内容根 `CAResources` → list-assets 显式 `E_ASSET_ROOT` 并点名内容根（不静默空列表）；
//      恢复后 ok。
//   ④ 持锁红态（fix-editor-shlib-read-share 1.2）：用 Win32 `CreateFileW` 持「写访问 + 共享读、不截断」句柄
//      锁 **Vulkan 与 D3D12 两个** shLib 期间发 list-assets → 仍 14 条（7 基线 + 7 模块）、
//      `Shaders/Shared.slang` 与只靠 shLib 映射的 `Shaders/Missing.slang` 都在、无 `E_ASSET_ROOT`；
//      解锁后同进程再枚举恢复 14 条。
//   ⑤ 抓窗（test 侧）：`CASCADED_EDITOR_SOURCE_DISPLAY_CAPTURE` 设了时映射 capture-dock；抓窗前用一次
//      内容根增删把 dock 从 ③ 的红态拉回 14 条源列表，再推约 3 秒帧落盘 PNG 并断言非空（画面内容由
//      主循环 read_image 核对）。
//
// 红态怎么构造（每条判据都能失败）：
//   · 不读 shLib 字节提源路径 ⇒ ① 的 Shaders/Missing.slang 条目缺失（条数是写死值）；
//   · 提供者产 shLib 自身条目 / 不按 kind 隐藏 ⇒ ① 的「产物不出现」红；
//   · 两 shLib 不去重 ⇒ ① 的 path 重复检测红；
//   · 缺源路径静默跳过 ⇒ ① 的 Missing.slang 条目缺失；
//   · 不排除 obj/ ⇒ ① 的 obj 路径出现；
//   · 显示资源仍注册旧 dll ⇒ ① 的 (csharp-script, GameScripts.dll) 断言红；
//   · off 开关不生效 ⇒ ② 的条目数 7 而不是 5；
//   · 内容根缺失静默空列表 ⇒ ③ 收到 ok=true 而不是 E_ASSET_ROOT；
//   · 读 shLib 用默认共享模式（`File.ReadAllBytes` = FileAccess.Read + FileShare.Read）⇒ 两个库都锁时
//     打开失败、整条 list-assets 报 E_ASSET_ROOT ⇒ ④ 红；
//   · 读失败后 catch IOException 静默跳过被锁库 ⇒ ④ 丢掉只由 shLib 映射产出的 Shaders/Missing.slang
//     （内容根里没有这个文件；Shared 会由内容根按扩展名直产，单看它测不出吞错）⇒ 14 条变 13 条 ⇒ ④ 红。
namespace
{
	// shLib 字节夹具里的一个字符串：uint64 长度 + ASCII 字节（CodeGen 的字符串字节契约、本机字节序）。
	void AppendFixturePathString(std::vector<unsigned char>& out, std::string const& text)
	{
		AppendLe64(out, static_cast<uint64_t>(text.size()));
		out.insert(out.end(), text.begin(), text.end());
	}

	// 写死源路径串的 shLib 夹具（照真实序列化布局，见 VulkanRenderBackendNew/D3D12RenderBackend 的
	// ShaderLibrary.h）：`m_ShaderFiles` 是 ShaderLibrary 的第一个字段 —— uint64 条数，随后每条
	// 「键（PathHash：uint64 长度 + ASCII）」+「`ShaderFileInfo.path`」（Vulkan 有值；D3D12 实测为空串）。
	// 提取器只依赖「长度前缀 + 可打印 ASCII」与开头条数，两种布局各覆盖一条路径。
	std::vector<unsigned char> BuildShaderLibraryFixture(std::vector<std::string> const& paths, bool writePathField)
	{
		std::vector<unsigned char> out;
		AppendLe64(out, static_cast<uint64_t>(paths.size()));
		for (std::string const& path : paths)
		{
			AppendFixturePathString(out, path);
			if (writePathField)
			{
				AppendFixturePathString(out, path);
			}
			else
			{
				AppendLe64(out, 0u);
			}
			AppendLe64(out, 0u); // entryPointToShaderProgram 条数（其后字段提取器不读）
		}
		return out;
	}

	// 从 tester 自己的位置推导构建预设名（`<repo>/out/build/<preset>/bin/GPUBackendTester.exe`）：
	// 生成绑定源的取回目录要用它 —— 期望值来自运行环境的结构，不是被测物吐出来的读数。
	std::string BuildPresetFromExecutable()
	{
		char buffer[MAX_PATH] = {};
		const DWORD written = ::GetModuleFileNameA(nullptr, buffer, MAX_PATH);
		if (written == 0 || written >= MAX_PATH)
		{
			return std::string();
		}
		const std::filesystem::path exePath(buffer);
		const std::filesystem::path bin = exePath.parent_path();
		const std::filesystem::path preset = bin.parent_path();
		if (bin.filename() != "bin" || preset.parent_path().filename() != "build" ||
			preset.parent_path().parent_path().filename() != "out")
		{
			return std::string();
		}
		return preset.filename().string();
	}
}

void TestCodeSourceDisplay(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s", detail.c_str());
		CA_LOG("[TestCodeSourceDisplay 失败] {}", detail);
		throw std::runtime_error(code);
	};

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_CODESRC_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_CODESRC_HOST", std::string("托管侧不可用：") + pScriptHost->LastError());
	}
	if (ctx.pResourceManagingSystem == nullptr)
	{
		fail("E_CODESRC_RESOURCE", "取不到 ResourceManagingSystem（资源模块没加载成功）");
	}

	// ---- ⓪ 临时工程根 / 内容根 / 资源根 / 写死夹具（unified-content-resource-model 3.3）----
	// 枚举根 = **内容根** `<工程根>/CAResources`；shLib 是 ② 产物，仍在**资源根** `<工程根>/CAAssets`。
	// 条目 path 一律相对内容根（删「源条目相对工程根」旧基准）。
	const std::string backend(ctx.backendName.c_str());
	const std::filesystem::path workspace =
		cacore::CascadedTemp::Root() / ("CascadedCodeSourceDisplay_" + backend);
	const std::filesystem::path projectRoot = workspace / "project";
	const std::filesystem::path contentRoot = projectRoot / "CAResources";
	const std::filesystem::path assetRoot = projectRoot / "CAAssets";
	const std::filesystem::path shaderRoot = contentRoot / "Shaders";
	const std::filesystem::path gameRoot = contentRoot / "Game";
	const std::filesystem::path noContentRoot = workspace / "no-content";
	const std::string readingsPath = "test_output/code_source_display_readings.txt";
	std::error_code filesystemError;
	std::filesystem::remove_all(workspace, filesystemError);
	std::filesystem::create_directories(assetRoot / "ShaderLibraries", filesystemError);
	std::filesystem::create_directories(shaderRoot, filesystemError);
	std::filesystem::create_directories(gameRoot / "obj" / "Debug", filesystemError);
	std::filesystem::create_directories(contentRoot / "Build", filesystemError);
	std::filesystem::create_directories(noContentRoot, filesystemError);
	if (!std::filesystem::exists(assetRoot) || !std::filesystem::exists(shaderRoot) ||
		!std::filesystem::exists(noContentRoot))
	{
		fail("E_CODESRC_FIXTURE", "临时工程根 / 内容根 / 资源根目录没建出来：" + workspace.string());
	}

	const std::string preset = BuildPresetFromExecutable();
	if (preset.empty())
	{
		fail("E_CODESRC_FIXTURE", "推导不出构建预设名（tester 不在 <repo>/out/build/<preset>/bin 下）");
	}
	// 生成绑定源的取回目录（source-omitted 条目）：它是引擎构建产物、不在内容根里，路径仍相对工程根。
	const std::string omittedRelative = "out/build/" + preset + "/codegen/bindings";

	// 写死源路径串：两个 shLib 有重叠（Alpha/Beta/Missing 两边都有 → 去重）+ Shared 只在 D3D12 侧；
	// Missing 故意没有对应 .slang（缺源历史路径，kind=shader-source-missing，条目仍要产出）。
	const std::vector<std::string> vulkanPaths = { "Shaders/Alpha", "Shaders/Beta", "Shaders/Missing" };
	const std::vector<std::string> d3d12Paths = { "Shaders/Alpha", "Shaders/Beta", "Shaders/Missing",
		"Shaders/Shared" };

	struct FixtureFile
	{
		std::filesystem::path path;
		std::vector<unsigned char> bytes;
	};
	auto fillBytes = [](std::size_t count, char value) {
		return std::vector<unsigned char>(count, static_cast<unsigned char>(value));
	};
	const std::vector<FixtureFile> fixtureFiles = {
		// pinned 路径的两个 shLib（② 产物，在资源根）：一个按 Vulkan 布局（键 + 有值 path）、一个按 D3D12
		// 布局（键 + 空 path）。它们**不进树**（产物），但源映射要读它们。
		{ assetRoot / "VulkanShaderLibrary.shLib", BuildShaderLibraryFixture(vulkanPaths, true) },
		{ assetRoot / "D3D12ShaderLibrary.shLib", BuildShaderLibraryFixture(d3d12Paths, false) },
		// 路径不同的探针 shLib（资源根）：产物，同样不进树（旧模型里它"落默认仍显"，新模型按 kind 隐藏）。
		{ assetRoot / "ShaderLibraries" / "Browser.shLib", fillBytes(77, 'x') },
		// 内容根源文件：Alpha/Beta/Shared 有源；Missing 没有（缺源 kind 用）。
		{ shaderRoot / "Alpha.slang", fillBytes(100, 'a') },
		{ shaderRoot / "Beta.slang", fillBytes(200, 'b') },
		{ shaderRoot / "Shared.slang", fillBytes(300, 'c') },
		// 内容根里的用户 C# 源（引擎 .cs 留在 Scripting/Managed，不迁、不显示）+ 一个 obj 干扰。
		{ gameRoot / "GameEntry.cs", fillBytes(10, 'h') },
		{ gameRoot / "Tool.cs", fillBytes(20, 't') },
		{ gameRoot / "obj" / "Debug" / "Generated.cs", fillBytes(33, 'g') },
		// 内容根里的脚本产物（.dll → kind=script）：来源文本就是游戏程序集名，MUST NOT 进树。
		{ contentRoot / "Build" / "GameScripts.dll", fillBytes(44, 's') },
	};
	for (FixtureFile const& file : fixtureFiles)
	{
		if (!WriteWholeFileBytes(file.path, file.bytes))
		{
			fail("E_CODESRC_FIXTURE", "写夹具文件失败：" + file.path.string());
		}
	}

	struct CodeSourceDisplayEnvGuard
	{
		TestContext* context = nullptr;
		std::filesystem::path workspacePath;
		~CodeSourceDisplayEnvGuard()
		{
			::SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL_SELFTEST", nullptr);
			// editor-imgui-shell：UI 门控与捕获间隔（残留会把后续用例拖进 imgui 壳模式或改捕获节奏）。
			::SetEnvironmentVariableA("CASCADED_EDITOR_UI", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY_CAPTURE", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE_SELFTEST", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE_CAPTURE", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", nullptr);
			if (context != nullptr && context->pResourceManagingSystem != nullptr)
			{
				context->pResourceManagingSystem->SetResourceRootPath("");
			}
			std::error_code ignored;
			std::filesystem::remove_all(workspacePath, ignored);
		}
	} envGuard{ &ctx, workspace };

	// 专用端口（避开既有编辑器用例的 18390 / 18391 / 18392 / 18393 / 18394）。
	const int editorPort = 18395;

	// 3.2 视觉验收的抓窗钩子（test 侧，照 TestSourceImporters 的 CASCADED_SOURCE_IMPORTERS_CAPTURE 先例）：
	// 主循环设 CASCADED_EDITOR_SOURCE_DISPLAY_CAPTURE=<png 路径> 时，映射到编辑器既有的 dock 抓窗自检钩子
	// `CASCADED_EDITOR_SELFTEST=capture-dock=<png>`（EditorWindow 在 dock 控制器就绪后每约 0.5 秒用
	// CapturePreviewAsync 覆盖落盘，不置前、不移动窗口）。必须在编辑器启动（第一次 Tick 建窗）之前设好 ——
	// 抓窗路径是 EditorWindow 构造时读的。路径按 Wide 读环境变量再按 Wide 写回：中文文件名
	//（evidence/3.2-截图.png）不会被 ACP 转换弄坏。
	std::wstring capturePathWide;
	{
		const DWORD needed = ::GetEnvironmentVariableW(L"CASCADED_EDITOR_SOURCE_DISPLAY_CAPTURE", nullptr, 0);
		if (needed > 0)
		{
			std::wstring buffer(static_cast<size_t>(needed), L'\0');
			const DWORD written = ::GetEnvironmentVariableW(L"CASCADED_EDITOR_SOURCE_DISPLAY_CAPTURE", buffer.data(),
				needed);
			if (written > 0 && written < needed)
			{
				buffer.resize(static_cast<size_t>(written));
				capturePathWide = buffer;
			}
		}
	}
	const std::filesystem::path capturePath(capturePathWide);
	const bool captureDock = !capturePathWide.empty();

	::SetEnvironmentVariableA("CASCADED_EDITOR", "1");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", std::to_string(editorPort).c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", projectRoot.string().c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", nullptr); // 默认 on
	if (captureDock)
	{
		std::error_code captureError;
		std::filesystem::remove(capturePath, captureError); // 先删旧图，避免把上一轮的图当本轮读数
		const std::wstring selftest = L"capture-dock=" + capturePathWide;
		::SetEnvironmentVariableW(L"CASCADED_EDITOR_SELFTEST", selftest.c_str());
	}
	else
	{
		::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
	}
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	// 外部遗留的原型门控必须清掉：SPIKE=web-render 会起单控制器原型窗（没有底部 dock）。
	::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE_SELFTEST", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_SPIKE_CAPTURE", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", nullptr);
	std::filesystem::create_directories("test_output", filesystemError);
	std::filesystem::remove(readingsPath, filesystemError);
	::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", readingsPath.c_str());
	ctx.pResourceManagingSystem->SetResourceRootPath(assetRoot.generic_string());

	// 编号 1 = 一个存活窗口（默认 IWindow 表面），编号 2 = 窗口系统：编辑器另建它自己的目标窗口。
	auto newWindow = ctx.pWindowSystem->NewWindow(640, 480, "Code Source Display Test Host Window");
	auto windowKeepAlive = newWindow.lock();
	if (windowKeepAlive == nullptr)
	{
		fail("E_CODESRC_WINDOW", "IWindowSystem::NewWindow 返回了空弱引用");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowKeepAlive.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
	pScriptHost->Tick(0.016);
	ctx.pWindowSystem->UpdateSystem();
	const std::string baselineError = pScriptHost->LastError();

	HostProbeReadings editorReadings;
	bool editorReady = false;
	{
		const auto startedAt = std::chrono::steady_clock::now();
		int frames = 0;
		while (true)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 40000.0)
			{
				break;
			}
			++frames;
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			if ((frames % 5) == 0 && ReadEditorReadings(readingsPath.c_str(), &editorReadings) &&
				editorReadings.Get("objects") == "1" && editorReadings.I64("exec") > 0 &&
				editorReadings.Get("controller") == "1" && editorReadings.Get("nav") == "1" &&
				editorReadings.Get("dockController") == "1" && editorReadings.Get("dockNav") == "1")
			{
				editorReady = true;
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	}
	if (!editorReady)
	{
		ReadEditorReadings(readingsPath.c_str(), &editorReadings);
		fail("E_CODESRC_START", "编辑器 40 秒内没有进入运行态：objects=" + editorReadings.Get("objects") +
			" controller=" + editorReadings.Get("controller") + " dockController=" +
			editorReadings.Get("dockController") + " error=" + editorReadings.Get("error") +
			"；LastError=" + pScriptHost->LastError());
	}
	CA_LOG("[代码源显示 测试] 编辑器就绪：objects=1 controller=1 nav=1 dockController=1 dockNav=1 exec>0");

	// ---- WebSocket 会话 ----
	WsClient client;
	std::string wsError;
	if (!client.Connect(editorPort, wsError))
	{
		fail("E_CODESRC_WS", wsError);
	}
	{
		std::string sendError;
		if (!client.SendText("{\"type\":\"hello\",\"protocolVersion\":1}", sendError))
		{
			fail("E_CODESRC_WS", sendError);
		}
		const auto startedAt = std::chrono::steady_clock::now();
		for (;;)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 5000.0)
			{
				fail("E_CODESRC_WELCOME", "5 秒内没有收到 welcome");
			}
			std::string message;
			std::string receiveError;
			if (client.ReceiveText(message, 100, receiveError))
			{
				if (message.find("\"type\":\"welcome\"") != std::string::npos)
				{
					break;
				}
				continue;
			}
			if (receiveError.find("超时") == std::string::npos)
			{
				fail("E_CODESRC_WELCOME", "握手期间连接被关闭：" + receiveError);
			}
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
		}
	}

	int nextRequest = 501;
	auto requestAssets = [&](std::string& result) {
		const int requestId = nextRequest++;
		std::string sendError;
		if (!client.SendText("{\"type\":\"command\",\"requestId\":" + std::to_string(requestId) +
				",\"command\":\"list-assets\"}", sendError))
		{
			fail("E_CODESRC_WS_SEND", sendError);
		}
		std::vector<std::string> events;
		if (!PumpUntilResult(pScriptHost, ctx, client, requestId, result, events, 10000))
		{
			fail("E_CODESRC_RESULT", "list-assets 的 requestId=" + std::to_string(requestId) +
				" 在 10 秒内没有 result（异常穿出了命令处理？）");
		}
	};
	auto requireOk = [&](std::string const& result, char const* label) {
		if (result.find("\"ok\":true") == std::string::npos)
		{
			fail("E_CODESRC_OK", std::string(label) + "：list-assets 不是 ok：" + result);
		}
	};
	auto requireField = [&](std::string const& entry, char const* key, std::string const& expected,
	                        char const* label) {
		std::string actual;
		if (!JsonFieldOf(entry, key, actual))
		{
			fail("E_CODESRC_FIELD", std::string(label) + "：条目缺字段 " + key + "：" + entry);
		}
		if (actual != expected)
		{
			fail("E_CODESRC_FIELD",
				std::string(label) + "：字段 " + key + " = \"" + actual + "\"，期望 \"" + expected + "\"；条目：" +
					entry);
		}
	};
	auto countKind = [](std::vector<std::string> const& objects, char const* kind) {
		int count = 0;
		for (std::string const& object : objects)
		{
			std::string value;
			if (JsonFieldOf(object, "kind", value) && value == kind)
			{
				++count;
			}
		}
		return count;
	};

	// ---- ① 首轮（源显示默认 on）：内容根源条目 + 隐程序集 + 产物隐藏（unified-content-resource-model 3.3）----
	{
		std::string result;
		requestAssets(result);
		requireOk(result, "① 首轮");
		const std::vector<std::string> entries = JsonAssetObjects(result);
		// 写死条目数（asset-browser-v2 1.2 纯加法）：3 条 shader-source（Alpha/Beta/Shared）+ 1 条
		// shader-source-missing（Missing）+ 2 条 csharp-source（GameEntry/Tool）+ 1 条 source-omitted
		//（生成绑定略去标记）= 7 条基线；再加 7 条 shader-module（Vulkan 库 3 + D3D12 库 4，两个库的
		// 每个编译模块一条虚拟子条目）= 14。内容根里的 GameScripts.dll（script）与资源根里的三个 shLib
		//（shader-library）都是产物、条目本身不进树。
		if (entries.size() != 14u)
		{
			fail("E_CODESRC_LIST",
				"条目数 " + std::to_string(entries.size()) + " ≠ 写死值 14；结果：" + result);
		}
		// ①a 注册的显示资源点名的是**游戏程序集**（unified-content-resource-model D4）：编辑器启动日志里
		// 必须出现 (csharp-script, GameScripts.dll)，且旧引擎程序集不再被注册。
		if (!LogContains(readingsPath.c_str(), "(csharp-script, GameScripts.dll)"))
		{
			fail("E_CODESRC_REGISTER", "编辑器启动日志里没有 (csharp-script, GameScripts.dll) 这条注册读数");
		}
		if (LogContains(readingsPath.c_str(), "Scripting.Managed.dll)"))
		{
			fail("E_CODESRC_REGISTER", "显示资源注册里仍出现旧引擎程序集 Scripting.Managed.dll");
		}
		// ①b 产物一条都不许出现：内容根里的 GameScripts.dll（脚本）+ 资源根里的两个 shLib + 探针 shLib。
		for (char const* productPath : { "Build/GameScripts.dll", "GameScripts.dll", "VulkanShaderLibrary.shLib",
			     "D3D12ShaderLibrary.shLib", "ShaderLibraries/Browser.shLib" })
		{
			std::string entry;
			if (FindAssetObject(entries, productPath, entry))
			{
				fail("E_CODESRC_HIDE", std::string("产物条目没有被隐藏：") + productPath + "；条目：" + entry);
			}
		}
		// ①c 源条目逐条等于写死期望（path 相对**内容根** + kind；条目只有这两个字段）。
		struct ExpectedSource
		{
			char const* path;
			char const* kind;
		};
		const ExpectedSource expectedSources[] = {
			{ "Game/GameEntry.cs", "csharp-source" },
			{ "Game/Tool.cs", "csharp-source" },
			{ "Shaders/Alpha.slang", "shader-source" },
			{ "Shaders/Beta.slang", "shader-source" },
			{ "Shaders/Missing.slang", "shader-source-missing" },
			{ "Shaders/Shared.slang", "shader-source" },
		};
		for (ExpectedSource const& expected : expectedSources)
		{
			std::string entry;
			if (!FindAssetObject(entries, expected.path, entry))
			{
				fail("E_CODESRC_LIST", std::string("结果里没有源条目 ") + expected.path + "；结果：" + result);
			}
			const std::string label = std::string("源条目 ") + expected.path;
			requireField(entry, "path", expected.path, label.c_str());
			requireField(entry, "kind", expected.kind, label.c_str());
			std::string offender;
			if (!JsonEntryHasOnlyPathAndKind(entry, offender))
			{
				fail("E_CODESRC_FIELDS", label + " 多了没要求过的字段 \"" + offender + "\"：" + entry);
			}
		}
		// ①d 源条目数写死（不是「== 源文件数」那种恒等式）。
		if (countKind(entries, "shader-source") != 3)
		{
			fail("E_CODESRC_COUNT", "shader-source 条目数 " + std::to_string(countKind(entries, "shader-source")) +
				" ≠ 写死值 3；结果：" + result);
		}
		if (countKind(entries, "shader-source-missing") != 1)
		{
			fail("E_CODESRC_COUNT", "shader-source-missing 条目数 " +
				std::to_string(countKind(entries, "shader-source-missing")) + " ≠ 写死值 1；结果：" + result);
		}
		if (countKind(entries, "csharp-source") != 2)
		{
			fail("E_CODESRC_COUNT", "csharp-source 条目数 " + std::to_string(countKind(entries, "csharp-source")) +
				" ≠ 写死值 2；结果：" + result);
		}
		// ①e 生成绑定源明示略去 + 取回目录；128 个生成绑定源不显示但可核。
		{
			std::string omitted;
			if (!FindAssetObject(entries, omittedRelative, omitted))
			{
				fail("E_CODESRC_OMITTED", "没有生成绑定源的略去标记条目（期望取回目录 " + omittedRelative + "）；结果：" +
					result);
			}
			requireField(omitted, "kind", "source-omitted", "略去标记");
			std::string offender;
			if (!JsonEntryHasOnlyPathAndKind(omitted, offender))
			{
				fail("E_CODESRC_FIELDS", "略去标记多了没要求过的字段 \"" + offender + "\"：" + omitted);
			}
		}
		if (countKind(entries, "source-omitted") != 1)
		{
			fail("E_CODESRC_COUNT",
				"source-omitted 条目数 " + std::to_string(countKind(entries, "source-omitted")) + " ≠ 写死值 1");
		}
		// ①g asset-browser-v2 1.2：模块虚拟子条目（纯加法）—— 每个 shLib 的每个编译模块一条，
		// Vulkan 库 3 条 + D3D12 库 4 条 = 7；path = "<库文件名>/<相对内容根源路径>"、kind=shader-module。
		if (countKind(entries, "shader-module") != 7)
		{
			fail("E_CODESRC_MODULE_COUNT", "shader-module 条目数 " +
				std::to_string(countKind(entries, "shader-module")) + " ≠ 写死值 7；结果：" + result);
		}
		int vulkanModuleCount = 0;
		int d3d12ModuleCount = 0;
		for (std::string const& object : entries)
		{
			std::string path;
			std::string kind;
			JsonFieldOf(object, "path", path);
			JsonFieldOf(object, "kind", kind);
			if (kind != "shader-module")
			{
				continue;
			}
			if (path.rfind("VulkanShaderLibrary.shLib/", 0) == 0)
			{
				++vulkanModuleCount;
			}
			else if (path.rfind("D3D12ShaderLibrary.shLib/", 0) == 0)
			{
				++d3d12ModuleCount;
			}
			else
			{
				fail("E_CODESRC_MODULE_PATH", "模块条目的 path 不以库文件名开头：" + object);
			}
			std::string offender;
			if (!JsonEntryHasOnlyPathAndKind(object, offender))
			{
				fail("E_CODESRC_FIELDS", "模块条目多了没要求过的字段 \"" + offender + "\"：" + object);
			}
		}
		if (vulkanModuleCount != 3 || d3d12ModuleCount != 4)
		{
			fail("E_CODESRC_MODULE_COUNT", "每库模块条目数 " + std::to_string(vulkanModuleCount) + "/" +
				std::to_string(d3d12ModuleCount) + " ≠ 写死值 3/4（Vulkan/D3D12 夹具源路径条数）");
		}
		for (ExpectedSource const& module : { ExpectedSource{ "VulkanShaderLibrary.shLib/Shaders/Alpha.slang",
			                                                "shader-module" },
			     ExpectedSource{ "VulkanShaderLibrary.shLib/Shaders/Missing.slang", "shader-module" },
			     ExpectedSource{ "D3D12ShaderLibrary.shLib/Shaders/Shared.slang", "shader-module" } })
		{
			std::string entry;
			if (!FindAssetObject(entries, module.path, entry))
			{
				fail("E_CODESRC_MODULE_PATH", std::string("结果里没有模块条目 ") + module.path + "；结果：" + result);
			}
			requireField(entry, "kind", module.kind, "模块条目");
		}
		// ①f obj 生成产物不出现 + 引擎 .cs 不出现 + path 一律相对内容根（无 CAResources/ 前缀）+ 无重复
		//（两 shLib 按源路径去重的直接证据）。
		std::map<std::string, int> pathCounts;
		for (std::string const& object : entries)
		{
			std::string path;
			JsonFieldOf(object, "path", path);
			if (path.find("obj/") != std::string::npos)
			{
				fail("E_CODESRC_OBJ", "obj/ 生成产物出现在条目里：" + object);
			}
			if (path.rfind("Scripting/", 0) == 0)
			{
				fail("E_CODESRC_ENGINE_SOURCE", "引擎 .cs（Scripting/）出现在条目里：" + object);
			}
			if (path.rfind("CAResources/", 0) == 0 || path.rfind("CAAssets/", 0) == 0)
			{
				fail("E_CODESRC_BASE", "条目 path 带了根前缀（应为相对内容根）：" + object);
			}
			if (++pathCounts[path] > 1)
			{
				fail("E_CODESRC_DUP", "path 重复（两 shLib 去重失效）：" + path);
			}
		}
		CA_LOG("[代码源显示 测试 ①] 14 条：3 shader-source + 1 shader-source-missing + 2 csharp-source + "
		       "1 source-omitted + 7 shader-module；内容根里的 .dll 与资源根的 shLib 全部按 kind 隐藏，缺源 kind / "
		       "obj 排除 / path 相对内容根都成立");
	}

	// ---- ② 红态（同进程差分）：SOURCE_DISPLAY=off → 钉死 shLib 落默认仍显；翻回 on 源条目恢复 ----
	{
		::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", "off");
		std::string result;
		requestAssets(result);
		requireOk(result, "② off 红态");
		const std::vector<std::string> entries = JsonAssetObjects(result);
		// 写死：off 时不注册源显示提供者 —— 内容根里的源文件叶子照旧直枚举（2 csharp-source + 3
		// shader-source = 5 条），但 shLib 源映射与略去标记的**提供者独有产出**必须消失
		//（shader-source-missing / source-omitted 各 0 条）。
		if (entries.size() != 5u)
		{
			fail("E_CODESRC_OFF", "off 时条目数 " + std::to_string(entries.size()) + " ≠ 写死值 5；结果：" + result);
		}
		if (countKind(entries, "shader-source") != 3 || countKind(entries, "csharp-source") != 2)
		{
			fail("E_CODESRC_OFF", "off 时内容根源条目数不对（期望 3 shader-source + 2 csharp-source）；结果：" + result);
		}
		if (countKind(entries, "shader-source-missing") != 0 || countKind(entries, "source-omitted") != 0 ||
		    countKind(entries, "shader-module") != 0)
		{
			fail("E_CODESRC_OFF", "off 时仍有提供者独有产出（shader-source-missing / shader-module / source-omitted）；结果：" +
				result);
		}
		for (char const* productPath : { "Build/GameScripts.dll", "VulkanShaderLibrary.shLib",
			     "D3D12ShaderLibrary.shLib", "ShaderLibraries/Browser.shLib" })
		{
			std::string entry;
			if (FindAssetObject(entries, productPath, entry))
			{
				fail("E_CODESRC_OFF", std::string("off 时产物条目出现（应恒隐藏）：") + productPath + "；条目：" + entry);
			}
		}
		// 同进程翻回 on：提供者独有产出恢复（差分成立，说明开关每次枚举都读）。
		::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", nullptr);
		std::string recovered;
		requestAssets(recovered);
		requireOk(recovered, "② 翻回 on");
		const std::vector<std::string> recoveredEntries = JsonAssetObjects(recovered);
		if (recoveredEntries.size() != 14u || countKind(recoveredEntries, "shader-source") != 3 ||
			countKind(recoveredEntries, "shader-source-missing") != 1 ||
			countKind(recoveredEntries, "source-omitted") != 1 || countKind(recoveredEntries, "shader-module") != 7)
		{
			fail("E_CODESRC_OFF", "翻回 on 后提供者独有产出没有恢复（条目数 " +
				std::to_string(recoveredEntries.size()) + "）：" + recovered);
		}
		CA_LOG("[代码源显示 测试 ②] off → 5 条内容根源叶子、shader-source-missing / shader-module / source-omitted 各 0；"
		       "翻回 on → 14 条恢复（7 条基线 + 7 条模块）");
	}

	// ---- ③ 红态：工程根下没有内容根 CAResources → 显式 E_ASSET_ROOT（不静默空列表），恢复后 ok ----
	{
		::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", noContentRoot.string().c_str());
		std::string result;
		requestAssets(result);
		if (result.find("\"ok\":true") != std::string::npos)
		{
			fail("E_CODESRC_ROOT", "工程根下没有 CAResources 时 list-assets 仍是 ok（静默空列表冒充成功）：" + result);
		}
		std::string code;
		std::string message;
		if (!JsonFieldOf(result, "code", code) || code != "E_ASSET_ROOT")
		{
			fail("E_CODESRC_ROOT", "错误码不是 E_ASSET_ROOT：" + result);
		}
		if (!JsonFieldOf(result, "message", message) || message.find("内容根") == std::string::npos)
		{
			fail("E_CODESRC_ROOT", "错误消息没有点名内容根：" + result);
		}
		// 同进程恢复工程根：再枚举必须回到 ok（差分成立）。
		::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", projectRoot.string().c_str());
		std::string recovered;
		requestAssets(recovered);
		requireOk(recovered, "③ 恢复工程根");
		CA_LOG("[代码源显示 测试 ③] 内容根缺失 → E_ASSET_ROOT 且点名内容根；恢复后 ok");
	}

	// ---- ④ 持锁红态：Win32 写访问 + 共享读句柄锁**两个** shLib 期间源映射仍可读（fix-editor-shlib-read-share 1.2）----
	// 真实现场（proposal「Why」）：IOManager 的写批流缓存把 shLib 落盘后不关流，写句柄进程寿命常驻。
	// 这里用 CreateFileW 复刻这个持有者：GENERIC_WRITE + FILE_SHARE_READ、**OPEN_EXISTING 不截断**、
	// 句柄保持打开期间发 list-assets。默认共享模式的读（`File.ReadAllBytes` = FileAccess.Read +
	// FileShare.Read）会与它共享冲突；修后（FileShare.ReadWrite）则相容。
	// **Vulkan 与 D3D12 两个 shLib 都要锁**：内容根枚举本身就直产 Shaders/Alpha|Beta|Shared.slang（按扩展名
	// 映射，不经 shLib 字节），只锁 D3D12 时「捕获 IOException 后跳过被锁库」的错误修法仍会绿 —— Vulkan 库
	// 照旧映射出 Missing、Shared 由内容根直产，14 条与 Shared 都还在（本轮实测假绿）；两个都锁之后，吞错
	// 跳过的实现必丢**只存在于 shLib 映射**的 Shaders/Missing.slang（内容根里没有这个文件）→ 14 条变 13 条 → 红。
	{
		const std::filesystem::path lockedShaderLibraries[] = { assetRoot / "VulkanShaderLibrary.shLib",
			assetRoot / "D3D12ShaderLibrary.shLib" };
		{
			// RAII 收尾：断言失败抛异常时也要 CloseHandle，否则临时工程根删不掉（文件仍被本进程持有）。
			struct SharedWriteLocks
			{
				HANDLE handles[2] = { INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE };
				~SharedWriteLocks()
				{
					for (HANDLE& handle : handles)
					{
						if (handle != INVALID_HANDLE_VALUE)
						{
							::CloseHandle(handle);
						}
					}
				}
			} shaderLibraryLocks;
			std::size_t lockIndex = 0;
			for (std::filesystem::path const& shaderLibrary : lockedShaderLibraries)
			{
				shaderLibraryLocks.handles[lockIndex] = ::CreateFileW(shaderLibrary.c_str(), GENERIC_WRITE,
					FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (shaderLibraryLocks.handles[lockIndex] == INVALID_HANDLE_VALUE)
				{
					const DWORD openError = ::GetLastError();
					fail("E_CODESRC_LOCK", "CreateFileW 持锁 shLib 失败（错误码 " + std::to_string(openError) +
						"）：" + shaderLibrary.string());
				}
				++lockIndex;
			}
			// 夹具自证（红态构造本身要能失败）：每个被锁的库都必须真的挡住默认共享模式的读打开 —— .NET
			// `File.ReadAllBytes` 就是 FileAccess.Read + FileShare.Read；挡不住说明锁没构造成功，后面的绿是假绿。
			for (std::filesystem::path const& lockedShaderLibrary : lockedShaderLibraries)
			{
				HANDLE probe = ::CreateFileW(lockedShaderLibrary.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
					OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
				const DWORD probeError = ::GetLastError();
				if (probe != INVALID_HANDLE_VALUE)
				{
					::CloseHandle(probe);
					fail("E_CODESRC_LOCK",
						"持锁期间默认共享模式（FileShare.Read 语义）的读句柄仍能打开：锁没生效，红态构造失败：" +
							lockedShaderLibrary.string());
				}
				if (probeError != ERROR_SHARING_VIOLATION)
				{
					fail("E_CODESRC_LOCK", "持锁期间默认共享模式读打开的错误码 " + std::to_string(probeError) +
						" ≠ ERROR_SHARING_VIOLATION(" + std::to_string(ERROR_SHARING_VIOLATION) +
						")：不是共享冲突红态（" + lockedShaderLibrary.string() + "）");
				}
			}
			std::string result;
			requestAssets(result);
			if (result.find("E_ASSET_ROOT") != std::string::npos)
			{
				fail("E_CODESRC_LOCK",
					"两个 shLib 都被共享相容写句柄持锁时 list-assets 报了 E_ASSET_ROOT（读的共享模式冲突）：" + result);
			}
			requireOk(result, "④ 持锁");
			const std::vector<std::string> entries = JsonAssetObjects(result);
			if (entries.size() != 14u)
			{
				fail("E_CODESRC_LOCK", "持锁期间条目数 " + std::to_string(entries.size()) +
					" ≠ 写死值 14（跳过被锁库会少条目）：" + result);
			}
			std::string sharedSource;
			if (!FindAssetObject(entries, "Shaders/Shared.slang", sharedSource))
			{
				fail("E_CODESRC_LOCK",
					"持锁期间 Shaders/Shared.slang 不在结果里（D3D12 库的映射被静默跳过）：" + result);
			}
			requireField(sharedSource, "kind", "shader-source", "持锁期间的源条目 Shaders/Shared.slang");
			// Missing.slang 在内容根里没有这个文件，条目**只能**来自 shLib 的源映射（缺源 kind）：吞错跳过
			// 被锁库的实现必丢它 —— 这是「跳过被锁库」与「正确读」的唯一可分辨产出（Shared 会由内容根直产）。
			std::string missingSource;
			if (!FindAssetObject(entries, "Shaders/Missing.slang", missingSource))
			{
				fail("E_CODESRC_LOCK",
					"持锁期间只由 shLib 映射产出的 Shaders/Missing.slang 不在结果里（被锁库被静默跳过）：" + result);
			}
			requireField(missingSource, "kind", "shader-source-missing", "持锁期间的缺源条目 Shaders/Missing.slang");
			if (countKind(entries, "shader-source") != 3 || countKind(entries, "shader-source-missing") != 1)
			{
				fail("E_CODESRC_LOCK", "持锁期间源条目 kind 分布不对（期望 3 shader-source + 1 shader-source-missing，实得 " +
					std::to_string(countKind(entries, "shader-source")) + " + " +
					std::to_string(countKind(entries, "shader-source-missing")) + "）：" + result);
			}
			CA_LOG("[代码源显示 测试 ④] Vulkan + D3D12 两个 shLib 都被 Win32 写访问 + 共享读句柄持锁期间："
			       "源映射仍读出源路径，14 条齐全（7 基线 + 7 模块；含 Shaders/Shared.slang 与只靠映射的 "
			       "Shaders/Missing.slang），无 E_ASSET_ROOT");
		}
		// 解锁后（两个句柄都已关）：同进程再枚举必须还是 ok 14 条 —— 证明 ④ 的红绿只由这两把锁决定，解锁即恢复。
		std::string released;
		requestAssets(released);
		requireOk(released, "④ 解锁后");
		const std::vector<std::string> releasedEntries = JsonAssetObjects(released);
		if (releasedEntries.size() != 14u)
		{
			fail("E_CODESRC_LOCK", "解锁后条目数 " + std::to_string(releasedEntries.size()) + " ≠ 写死值 14：" + released);
		}
		CA_LOG("[代码源显示 测试 ④] 解锁后同进程再枚举：仍 14 条（红态确由持锁造成，解锁即恢复）");
	}

	// ---- 抓窗（视觉验收的 test 侧支撑）：设了 CASCADED_EDITOR_SOURCE_DISPLAY_CAPTURE 就再推 ~3 秒帧 ----
	// 抓窗前必须把 dock 拉回「14 条源列表」这个正控画面：
	//   · ③ 的「内容根缺失」红态会让 dock 自己的一次重拉画成错误 banner（dock 只渲染它自己 requestId 的结果；
	//     我们的 ③ 恢复枚举与上一次快照相同、不会广播 assets-changed，所以 dock 不会自己再拉一次）；
	//   · 这里制造一次**真实的内容根增删**（加一个源 .slang 再删掉）→ 两次 assets-changed → dock 重拉两次，
	//     删掉之后那次重拉拿到的是 14 条源列表（错误 banner 被前端清掉）。
	// 然后推 ~3 秒帧：让 dock 处理完最后那次重拉并把 14 条画出来，抓窗钩子在这段时间里覆盖落盘。画面内容由
	// 主循环用 read_image 核对（编辑器任务硬要求），这里只断言「确实抓到非空 PNG」。
	if (captureDock)
	{
		::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", projectRoot.string().c_str());
		const std::filesystem::path refreshProbe = contentRoot / "Shaders" / "CaptureRefreshProbe.slang";
		{
			std::ofstream probeStream(refreshProbe, std::ios::binary | std::ios::trunc);
			const char payload[2] = { 'r', 'f' };
			if (!probeStream)
			{
				fail("E_CODESRC_CAPTURE", "抓窗刷新探针写不出来：" + refreshProbe.string());
			}
			probeStream.write(payload, static_cast<std::streamsize>(sizeof(payload)));
			if (!probeStream)
			{
				fail("E_CODESRC_CAPTURE", "抓窗刷新探针写失败：" + refreshProbe.string());
			}
		}
		std::string refreshed;
		requestAssets(refreshed); // 15 条 → 广播 assets-changed(added=1) → dock 重拉
		requireOk(refreshed, "抓窗刷新（加探针）");
		std::error_code removeError;
		if (!std::filesystem::remove(refreshProbe, removeError) || std::filesystem::exists(refreshProbe))
		{
			fail("E_CODESRC_CAPTURE", "抓窗刷新探针删不掉（画面会多一行）：" + refreshProbe.string());
		}
		std::string restored;
		requestAssets(restored); // 14 条 → 广播 assets-changed(removed=1) → dock 重拉回 14 条源列表
		requireOk(restored, "抓窗刷新（删探针）");

		const auto captureStartedAt = std::chrono::steady_clock::now();
		int captureTicks = 0;
		while (true)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - captureStartedAt).count();
			if (elapsedMs > 3000.0)
			{
				break;
			}
			++captureTicks;
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			std::this_thread::sleep_for(std::chrono::milliseconds(6));
		}
		std::error_code captureError;
		std::uintmax_t captureSize = 0;
		if (std::filesystem::exists(capturePath, captureError))
		{
			captureSize = std::filesystem::file_size(capturePath, captureError);
		}
		if (captureSize == 0)
		{
			fail("E_CODESRC_CAPTURE", "CASCADED_EDITOR_SOURCE_DISPLAY_CAPTURE 设了但没抓到 dock 画面（" +
				WideToUtf8(capturePathWide) + "，推了 " + std::to_string(captureTicks) + " 帧）");
		}
		CA_LOG("[代码源显示 测试 抓窗] dock 画面已落盘：{}（{} 字节，推了 {} 帧；抓窗前已用内容根增删把 dock "
		       "拉回 14 条源列表）", WideToUtf8(capturePathWide), captureSize, captureTicks);
	}

	// 收尾：主动停服务（与既有编辑器用例同一判据），再关本用例的宿主窗口。
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
	pScriptHost->Tick(0.016);
	ctx.pWindowSystem->UpdateSystem();
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	if (!LogContains(readingsPath.c_str(), "已关闭（测试请求停止"))
	{
		fail("E_CODESRC_STOP", "CASCADED_EDITOR_STOP=1 之后没有服务关闭日志");
	}
	client.Close();
	windowKeepAlive->CloseWindow();
	windowKeepAlive.reset();
	ctx.pWindowSystem->UpdateSystem();
	::SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);
	if (pScriptHost->LastError() != baselineError)
	{
		fail("E_CODESRC_HOST", std::string("编辑器收尾之后宿主 LastError 变了：") + pScriptHost->LastError());
	}

	CA_LOG("TestCodeSourceDisplay 通过：内容根源条目（3 shader-source + 1 shader-source-missing + 2 csharp-source "
	       "+ 1 略去标记 + 7 条 shader-module）→ dll / shLib 产物按 kind 隐藏 → 缺源标记 / obj 排除 / 去重 / "
	       "path 相对内容根 → off 同进程差分（提供者独有产出消失）→ 内容根缺失显式 E_ASSET_ROOT → "
	       "Vulkan + D3D12 两个 shLib 被共享相容写句柄持锁期间仍 14 条含 Shaders/Shared.slang 与只靠映射的 "
	       "Shaders/Missing.slang、无 E_ASSET_ROOT（解锁后恢复）");
}

// ---- TestUnifiedContentModel（unified-content-resource-model 4.1，第 27 用例）----
//
// **独立进程用例**（与三个编辑器用例同一理由：编辑器服务是进程级一次性状态机，且本用例要换资源根 /
// 工程根）：`GPUBackendTester.exe --test TestUnifiedContentModel --backend <vulkan|d3d12> --headless 10`。
// 进 `--list`，**不进**全量同进程顺序跑（全量是 Main.cpp 硬编码的那 22 条）。
//
// 覆盖（unified-content-resource-model 1.1 / 1.2 / 2.2 / 3.1 / 4.1）：
//   ① 游戏程序集真的被引擎加载并调钩子（Host 读数：IGameScript 实现数 = 1、游戏程序集里引擎命名空间类型
//      数 = 0、引擎 dll 含 UserScript = 1；ready_calls = 1、start_calls = 1、update_calls ≥ 2），游戏侧经
//      引擎 public log（EngineLog）写下的日志逐字进读数文件（点名 GameScripts 与 GameEntry）——这就是
//      「内容根里的用户 .cs 混放被游戏编译认出」的运行期证据；
//   ② 内容根混放树：临时内容根里 .cs / .slang / .png / .txt 混放 + 产物（.dll / .shLib / .tex）+ obj 干扰，
//      list-assets 恰好 5 条源文件叶子（path 相对内容根、kind 逐条写死），产物与 obj 一条不出现；
//   ③ 脚本资源：门控开 → C# 造 ScriptImporter 强句柄 → C++ ResolveImpl → AddImporter → ScanSourceDirectory
//      → 管线注册 GameScripts.dll，`HasResource("GameScripts.dll")` 真、落盘字节 == bin\GameScripts.dll 裸字节；
//   ④ 空内容根：工程根换到只有空 CAResources 的目录 → list-assets ok=true 且 assets 空数组（合法空态）。
//
// 红态（缺游戏 dll）：**进程内构造不出来** —— Boot 阶段就失败并以退出码 3 结束。由主循环移走
// `bin\GameScripts.dll` 后启动一个用例构造，期望退出码 3 且日志点名 GameScripts.dll（CSharpHost 的致命
// 日志里带托管侧报错原文）。
void TestUnifiedContentModel(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s", detail.c_str());
		CA_LOG("[TestUnifiedContentModel 失败] {}", detail);
		throw std::runtime_error(code);
	};

	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		fail("E_UNIFIED_HOST", "IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		fail("E_UNIFIED_HOST", std::string("托管侧不可用：") + pScriptHost->LastError());
	}
	if (ctx.pResourceManagingSystem == nullptr)
	{
		fail("E_UNIFIED_RESOURCE", "取不到 ResourceManagingSystem（资源模块没加载成功）");
	}
	if (ctx.pImportingSystem == nullptr)
	{
		fail("E_UNIFIED_RESOURCE", "取不到 ResourceImportingSystem（ScanSourceDirectory 属它）");
	}

	// ---- ⓪ 临时工程根 / 内容根 / 资源根与写死夹具 ----
	const std::string backend(ctx.backendName.c_str());
	const std::filesystem::path workspace =
		cacore::CascadedTemp::Root() / ("CascadedUnifiedContent_" + backend);
	const std::filesystem::path projectRoot = workspace / "project";
	const std::filesystem::path contentRoot = projectRoot / "CAResources";
	const std::filesystem::path resourceRoot = projectRoot / "CAAssets";
	const std::filesystem::path emptyProjectRoot = workspace / "empty-project";
	const std::filesystem::path scanRoot = workspace / "scan-root";
	const std::filesystem::path gameReadings = workspace / "game_hooks_readings.txt";
	const std::filesystem::path scriptReadings = workspace / "script_importer_readings.txt";
	const std::string editorReadingsPath = "test_output/unified_content_editor_readings.txt";
	std::error_code filesystemError;
	std::filesystem::remove_all(workspace, filesystemError);
	std::filesystem::create_directories(contentRoot / "Docs", filesystemError);
	std::filesystem::create_directories(contentRoot / "Game" / "obj" / "Debug", filesystemError);
	std::filesystem::create_directories(contentRoot / "Images", filesystemError);
	std::filesystem::create_directories(contentRoot / "Shaders", filesystemError);
	std::filesystem::create_directories(contentRoot / "Build", filesystemError);
	std::filesystem::create_directories(resourceRoot, filesystemError);
	std::filesystem::create_directories(emptyProjectRoot / "CAResources", filesystemError);
	std::filesystem::create_directories(scanRoot, filesystemError);
	if (!std::filesystem::exists(resourceRoot) || !std::filesystem::exists(scanRoot))
	{
		fail("E_UNIFIED_FIXTURE", "临时工程根 / 内容根 / 资源根没建出来：" + workspace.string());
	}

	struct UnifiedFixture
	{
		std::filesystem::path path;
		std::size_t size;
		char value;
	};
	const UnifiedFixture fixtures[] = {
		// 混放的功能文件夹里的用户 .cs（与 shader / 图 / 文本同根）。
		{ contentRoot / "Game" / "GameEntry.cs", 10, 'h' },
		{ contentRoot / "Game" / "Extra.cs", 20, 't' },
		// obj 下的生成产物（.cs）：整枝不显示。
		{ contentRoot / "Game" / "obj" / "Debug" / "Generated.cs", 33, 'g' },
		{ contentRoot / "Shaders" / "Foo.slang", 100, 'a' },
		{ contentRoot / "Images" / "Foo.png", 200, 'p' },
		{ contentRoot / "Docs" / "Notes.txt", 7, 'n' },
		// 产物（在内容根里，证明隐藏依据是 kind）：脚本 / 着色器库 / 贴图。
		{ contentRoot / "Build" / "GameScripts.dll", 44, 's' },
		{ contentRoot / "Build" / "Probe.shLib", 55, 'l' },
		{ contentRoot / "Build" / "Probe.tex", 66, 'x' },
	};
	for (UnifiedFixture const& fixture : fixtures)
	{
		if (!WriteWholeFileBytes(fixture.path, std::vector<unsigned char>(fixture.size, fixture.value)))
		{
			fail("E_UNIFIED_FIXTURE", "写夹具文件失败：" + fixture.path.string());
		}
	}

	// 期望值全部写死（不从被测物推导）：path 相对内容根 + kind。
	struct ExpectedEntry
	{
		char const* path;
		char const* kind;
	};
	const ExpectedEntry expectedEntries[] = {
		{ "Docs/Notes.txt", "file" },
		{ "Game/Extra.cs", "csharp-source" },
		{ "Game/GameEntry.cs", "csharp-source" },
		{ "Images/Foo.png", "file" },
		{ "Shaders/Foo.slang", "shader-source" },
	};
	const int expectedCount = static_cast<int>(sizeof(expectedEntries) / sizeof(expectedEntries[0]));
	const char* const hiddenProducts[] = { "Build/GameScripts.dll", "Build/Probe.shLib", "Build/Probe.tex" };

	struct UnifiedEnvGuard
	{
		TestContext* context = nullptr;
		std::filesystem::path workspacePath;
		~UnifiedEnvGuard()
		{
			::SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL_SELFTEST", nullptr);
			// editor-imgui-shell：UI 门控与捕获间隔（残留会把后续用例拖进 imgui 壳模式或改捕获节奏）。
			::SetEnvironmentVariableA("CASCADED_EDITOR_UI", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", nullptr);
			::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", nullptr);
			::SetEnvironmentVariableA("CASCADED_GAME_HOOKS_READINGS", nullptr);
			::SetEnvironmentVariableA("CASCADED_GAME_SCRIPT_IMPORTER", nullptr);
			::SetEnvironmentVariableA("CASCADED_GAME_SCRIPT_IMPORTER_PHASE", nullptr);
			::SetEnvironmentVariableA("CASCADED_GAME_SCRIPT_READINGS", nullptr);
			::SetEnvironmentVariableA("CASCADED_GAME_CONTENT_DIR", nullptr);
			if (context != nullptr && context->pResourceManagingSystem != nullptr)
			{
				context->pResourceManagingSystem->SetResourceRootPath("");
			}
			std::error_code ignored;
			std::filesystem::remove_all(workspacePath, ignored);
		}
	} envGuard{ &ctx, workspace };

	// ---- ① 游戏程序集：先设读数通道，再登记窗口 / 窗口系统并 Tick（钩子在引擎就绪后触发）----
	// 读数文件必须在**第一次 Tick 之前**设好：钩子写在读数里的 game_log 就是游戏侧经 EngineLog 写下的原文。
	::SetEnvironmentVariableA("CASCADED_GAME_HOOKS_READINGS", gameReadings.generic_string().c_str());
	// 编辑器部分：内容根由工程根决定；源显示关掉（本用例只断言"混放源文件叶子 + 产物隐藏"这组固定读数）。
	::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", "off");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", projectRoot.generic_string().c_str());
	ctx.pResourceManagingSystem->SetResourceRootPath(resourceRoot.generic_string());
	const std::string baselineError = pScriptHost->LastError();

	auto newWindow = ctx.pWindowSystem->NewWindow(640, 480, "Unified Content Model Test Host Window");
	auto windowKeepAlive = newWindow.lock();
	if (windowKeepAlive == nullptr)
	{
		fail("E_UNIFIED_WINDOW", "IWindowSystem::NewWindow 返回了空弱引用");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowKeepAlive.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
	pScriptHost->Tick(0.016);
	ctx.pWindowSystem->UpdateSystem();

	auto readGame = [&](char const* key) { return ReadProbeValue(gameReadings, key); };
	if (readGame("game_script_impls") != "1")
	{
		fail("E_UNIFIED_GAME_IMPL", "GameScripts.dll 里的 IGameScript 实现数读数是 \"" + readGame("game_script_impls") +
			"\"，期望 1（读数文件 " + gameReadings.string() + "）");
	}
	if (readGame("game_engine_types") != "0")
	{
		fail("E_UNIFIED_GAME_SPLIT", "游戏程序集里引擎命名空间类型数读数是 \"" + readGame("game_engine_types") +
			"\"，期望 0（引擎代码不许被编进游戏程序集）");
	}
	if (readGame("engine_has_userscript") != "1")
	{
		fail("E_UNIFIED_GAME_SPLIT", "引擎 dll 含 UserScript 的读数是 \"" + readGame("engine_has_userscript") +
			"\"，期望 1（UserScript 是引擎探针，必须留在引擎程序集）");
	}
	if (readGame("game_type_count").empty())
	{
		fail("E_UNIFIED_GAME_IMPL", "读数里没有 game_type_count（游戏程序集没被加载？）");
	}
	if (readGame("ready_calls") != "1" || readGame("start_calls") != "1")
	{
		fail("E_UNIFIED_GAME_HOOKS", "钩子计数不是 ready=1 / start=1：ready=" + readGame("ready_calls") +
			" start=" + readGame("start_calls"));
	}
	// 游戏侧经引擎 public log 写的那两行必须逐字进读数（点名 GameScripts 与 GameEntry）。
	if (!LogContains(gameReadings.generic_string().c_str(),
			"game_log=[游戏] GameScripts：GameEntry.OnEngineReady 已调用"))
	{
		fail("E_UNIFIED_GAME_LOG", "读数里没有游戏侧 OnEngineReady 的日志原文（EngineLog 通道没通）");
	}
	if (!LogContains(gameReadings.generic_string().c_str(),
			"game_log=[游戏] GameScripts：GameEntry.OnStart 已调用"))
	{
		fail("E_UNIFIED_GAME_LOG", "读数里没有游戏侧 OnStart 的日志原文");
	}
	CA_LOG("[统一内容模型 测试 ①] 游戏程序集：实现数 1、游戏程序集里引擎类型 0、引擎 dll 含 UserScript=1、"
	       "ready=1 / start=1；游戏侧日志原文已进读数");

	// ---- ①b 编辑器就绪（每帧 Tick 也会把 OnUpdate 累加）----
	::SetEnvironmentVariableA("CASCADED_EDITOR", "1");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", "18396");
	::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", editorReadingsPath.c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", nullptr);
	std::filesystem::create_directories("test_output", filesystemError);
	std::filesystem::remove(editorReadingsPath, filesystemError);

	HostProbeReadings editorReadings;
	bool editorReady = false;
	{
		const auto startedAt = std::chrono::steady_clock::now();
		int frames = 0;
		while (true)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 40000.0)
			{
				break;
			}
			++frames;
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
			if ((frames % 5) == 0 && ReadEditorReadings(editorReadingsPath.c_str(), &editorReadings) &&
				editorReadings.Get("objects") == "1" && editorReadings.I64("exec") > 0 &&
				editorReadings.Get("controller") == "1" && editorReadings.Get("nav") == "1" &&
				editorReadings.Get("dockController") == "1" && editorReadings.Get("dockNav") == "1")
			{
				editorReady = true;
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	}
	if (!editorReady)
	{
		ReadEditorReadings(editorReadingsPath.c_str(), &editorReadings);
		fail("E_UNIFIED_EDITOR", "编辑器 40 秒内没有进入运行态：objects=" + editorReadings.Get("objects") +
			" controller=" + editorReadings.Get("controller") + " dockController=" +
			editorReadings.Get("dockController") + " error=" + editorReadings.Get("error") +
			"；LastError=" + pScriptHost->LastError());
	}
	if (readGame("update_calls").empty() || std::strtol(readGame("update_calls").c_str(), nullptr, 10) < 2)
	{
		fail("E_UNIFIED_GAME_HOOKS", "OnUpdate 调用次数读数是 \"" + readGame("update_calls") + "\"，期望 ≥ 2");
	}
	CA_LOG("[统一内容模型 测试 ①b] 编辑器就绪；OnUpdate 累计 {} 次", readGame("update_calls").c_str());

	// ---- ② 内容根混放树：WS 发 list-assets，逐条写死断言 + 产物/obj 隐藏 ----
	WsClient client;
	std::string wsError;
	if (!client.Connect(18396, wsError))
	{
		fail("E_UNIFIED_WS", wsError);
	}
	auto sendText = [&](std::string const& json) {
		if (!client.SendText(json, wsError))
		{
			fail("E_UNIFIED_WS", wsError);
		}
	};
	sendText("{\"type\":\"hello\",\"protocolVersion\":1}");
	{
		const auto startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			const double elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 5000.0)
			{
				fail("E_UNIFIED_WELCOME", "5 秒内没有收到 welcome");
			}
			std::string message;
			std::string receiveError;
			if (client.ReceiveText(message, 100, receiveError))
			{
				if (message.find("\"type\":\"welcome\"") != std::string::npos)
				{
					break;
				}
				continue;
			}
			if (receiveError.find("超时") == std::string::npos)
			{
				fail("E_UNIFIED_WELCOME", "握手期间连接被关闭：" + receiveError);
			}
			pScriptHost->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
		}
	}
	int nextRequest = 701;
	auto requestAssets = [&](std::string& result) {
		const int requestId = nextRequest++;
		sendText("{\"type\":\"command\",\"requestId\":" + std::to_string(requestId) +
			",\"command\":\"list-assets\"}");
		std::vector<std::string> events;
		if (!PumpUntilResult(pScriptHost, ctx, client, requestId, result, events, 10000))
		{
			fail("E_UNIFIED_RESULT", "list-assets 的 requestId=" + std::to_string(requestId) + " 在 10 秒内没有 result");
		}
	};
	{
		std::string result;
		requestAssets(result);
		if (result.find("\"ok\":true") == std::string::npos)
		{
			fail("E_UNIFIED_LIST", "list-assets 不是 ok：" + result);
		}
		const std::vector<std::string> entries = JsonAssetObjects(result);
		if (static_cast<int>(entries.size()) != expectedCount)
		{
			fail("E_UNIFIED_LIST", "条目数 " + std::to_string(entries.size()) + " ≠ 写死值 " +
				std::to_string(expectedCount) + "；结果：" + result);
		}
		auto requireField = [&](std::string const& entry, char const* key, std::string const& expected,
		                        char const* label) {
			std::string actual;
			if (!JsonFieldOf(entry, key, actual))
			{
				fail("E_UNIFIED_FIELD", std::string(label) + "：条目缺字段 " + key + "：" + entry);
			}
			if (actual != expected)
			{
				fail("E_UNIFIED_FIELD", std::string(label) + "：字段 " + key + " = \"" + actual + "\"，期望 \"" +
					expected + "\"；条目：" + entry);
			}
		};
		for (ExpectedEntry const& expected : expectedEntries)
		{
			std::string entry;
			if (!FindAssetObject(entries, expected.path, entry))
			{
				fail("E_UNIFIED_LIST", std::string("结果里没有混放源文件 ") + expected.path + "；结果：" + result);
			}
			const std::string label = std::string("混放源文件 ") + expected.path;
			requireField(entry, "path", expected.path, label.c_str());
			requireField(entry, "kind", expected.kind, label.c_str());
			std::string offender;
			if (!JsonEntryHasOnlyPathAndKind(entry, offender))
			{
				fail("E_UNIFIED_FIELDS", label + " 多了没要求过的字段 \"" + offender + "\"：" + entry);
			}
		}
		for (char const* product : hiddenProducts)
		{
			std::string entry;
			if (FindAssetObject(entries, product, entry))
			{
				fail("E_UNIFIED_HIDE", std::string("产物条目没有被隐藏：") + product + "；条目：" + entry);
			}
		}
		for (std::string const& object : entries)
		{
			std::string path;
			JsonFieldOf(object, "path", path);
			if (path.find("obj/") != std::string::npos)
			{
				fail("E_UNIFIED_OBJ", "obj/ 生成产物出现在条目里：" + object);
			}
			if (path.rfind("CAResources/", 0) == 0)
			{
				fail("E_UNIFIED_BASE", "条目 path 不是相对内容根的形式：" + object);
			}
		}
		CA_LOG("[统一内容模型 测试 ②] 内容根混放树：{} 条源文件叶子（path 相对内容根 + kind 逐条写死），"
		       "3 个产物与 obj 干扰一条不出现", expectedCount);
	}

	// ---- ④ 空内容根：工程根换到只有空 CAResources 的目录 → ok=true 且 assets 空数组 ----
	{
		::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", emptyProjectRoot.generic_string().c_str());
		std::string result;
		requestAssets(result);
		if (result.find("\"ok\":true") == std::string::npos || result.find("\"assets\":[]") == std::string::npos)
		{
			fail("E_UNIFIED_EMPTY", "空内容根不是 ok=true + assets:[]：" + result);
		}
		::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", projectRoot.generic_string().c_str());
		CA_LOG("[统一内容模型 测试 ④] 空内容根：ok=true 且 assets 为空数组（合法空态，不是错误）");
	}

	// 停编辑器：后面的脚本导入器扫描会替换注册表里的着色器库，不需要再驱动编辑器。
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
	pScriptHost->Tick(0.016);
	ctx.pWindowSystem->UpdateSystem();
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	if (!LogContains(editorReadingsPath.c_str(), "已关闭（测试请求停止"))
	{
		fail("E_UNIFIED_STOP", "CASCADED_EDITOR_STOP=1 之后没有服务关闭日志");
	}
	client.Close();
	::SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);

	// ---- ③ 脚本资源：C# 造 ScriptImporter 强句柄 → C++ AddImporter → ScanSourceDirectory → HasResource ----
	// C# 侧没有 AddImporter 绑定，注册必须由 C++ 侧完成（照 TestSourceImporters 的测试驱动接入）。
	std::vector<unsigned char> importerTableStorage;
	auto* importerTable = FetchReverseTable<resource_management__ResourceImporterApi_v2>(
		pScriptHost, kBindingInterfaceIdresource_management__ResourceImporter, importerTableStorage);
	if (importerTable == nullptr)
	{
		fail("E_UNIFIED_TABLE", "取不到 ResourceImporter 反向函数表（句柄解析不了）");
	}
	::SetEnvironmentVariableA("CASCADED_GAME_SCRIPT_IMPORTER", "1");
	::SetEnvironmentVariableA("CASCADED_GAME_SCRIPT_READINGS", scriptReadings.generic_string().c_str());
	::SetEnvironmentVariableA("CASCADED_GAME_CONTENT_DIR", contentRoot.generic_string().c_str());
	::SetEnvironmentVariableA("CASCADED_GAME_SCRIPT_IMPORTER_PHASE", "create-importer");
	pScriptHost->Tick(0.016);
	ctx.pWindowSystem->UpdateSystem();
	auto readScript = [&](char const* key) { return ReadProbeValue(scriptReadings, key); };
	if (readScript("script_importer_type") != "ScriptImporter" ||
		readScript("script_importer_base_type") != "ResourceImporterBase")
	{
		fail("E_UNIFIED_IMPORTER", "脚本导入器读数不对：type=\"" + readScript("script_importer_type") +
			"\" base=\"" + readScript("script_importer_base_type") + "\"（读数：" + readScript("driver_error") + "）");
	}
	const uint64_t importerHandle = std::strtoull(readScript("script_importer_handle").c_str(), nullptr, 10);
	if (importerHandle == 0u)
	{
		fail("E_UNIFIED_IMPORTER", "脚本导入器没有强句柄（读数 script_importer_handle=0）");
	}
	auto* scriptImporter = static_cast<resource_management::ResourceImporter*>(
		importerTable->ResolveImpl(importerHandle));
	if (scriptImporter == nullptr)
	{
		fail("E_UNIFIED_IMPORTER", "ResolveImpl(脚本导入器强句柄) 返回空");
	}
	ctx.pImportingSystem->AddImporter(scriptImporter);
	// 扫描根用**空目录**：脚本导入器不读它（程序集字节来自 exe 目录）；空根让着色器导入器产空库，
	// 不编译夹具里的假 .slang（假着色器会编译失败）。
	ctx.pImportingSystem->ScanSourceDirectory(scanRoot.generic_string());
	::SetEnvironmentVariableA("CASCADED_GAME_SCRIPT_IMPORTER_PHASE", "report");
	pScriptHost->Tick(0.016);
	ctx.pWindowSystem->UpdateSystem();
	if (readScript("script_produce_count") != "1" || readScript("script_last_round_path_0") != "GameScripts.dll")
	{
		fail("E_UNIFIED_IMPORTER", "脚本导入器 Produce 读数不对：produce_count=" + readScript("script_produce_count") +
			" path=\"" + readScript("script_last_round_path_0") + "\"");
	}
	if (!ctx.pResourceManagingSystem->HasResource("GameScripts.dll"))
	{
		fail("E_UNIFIED_HASRESOURCE", "管线注册之后 HasResource(\"GameScripts.dll\") 仍是假");
	}
	// 落盘字节就是程序集裸字节：byte 级对拍 build.py 拷到 bin 的那一份。
	{
		char exePath[MAX_PATH] = {};
		const DWORD written = ::GetModuleFileNameA(nullptr, exePath, MAX_PATH);
		if (written == 0 || written >= MAX_PATH)
		{
			fail("E_UNIFIED_IMPORTER", "读不到 tester 自己的 exe 路径");
		}
		const std::filesystem::path binGameScripts = std::filesystem::path(exePath).parent_path() / "GameScripts.dll";
		std::vector<unsigned char> expected;
		std::vector<unsigned char> actual;
		if (!ReadWholeFileBytes(binGameScripts, &expected))
		{
			fail("E_UNIFIED_IMPORTER", "读不到 bin 目录里的游戏程序集：" + binGameScripts.string());
		}
		if (!ReadWholeFileBytes(resourceRoot / "GameScripts.dll", &actual))
		{
			fail("E_UNIFIED_IMPORTER", "资源根里没有脚本导入器落盘的 GameScripts.dll（" +
				(resourceRoot / "GameScripts.dll").string() + "）");
		}
		if (actual != expected || actual.empty())
		{
			fail("E_UNIFIED_IMPORTER", "落盘字节与 bin\\GameScripts.dll 不一致（落盘 " +
				std::to_string(actual.size()) + " 字节、期望 " + std::to_string(expected.size()) + " 字节）");
		}
		CA_LOG("[统一内容模型 测试 ③] 脚本资源已注册：HasResource(GameScripts.dll)=真，落盘 {} 字节与 "
		       "bin\\GameScripts.dll 逐字节一致", actual.size());
	}

	// 收尾：关本用例的宿主窗口；宿主错误通道必须仍是基线（没有任何异常穿到 Host.Tick 外层 catch）。
	windowKeepAlive->CloseWindow();
	windowKeepAlive.reset();
	ctx.pWindowSystem->UpdateSystem();
	if (pScriptHost->LastError() != baselineError)
	{
		fail("E_UNIFIED_HOST", std::string("用例收尾之后宿主 LastError 变了：") + pScriptHost->LastError());
	}

	CA_LOG("TestUnifiedContentModel 通过：游戏程序集加载 + 三钩子（游戏侧日志点名 GameScripts）→ 内容根混放树"
	       "（5 条源文件叶子 / 产物与 obj 隐藏）→ 脚本导入器注册 GameScripts.dll（HasResource 真 + 落盘字节一致）"
	       " → 空内容根空数组");
}

// ---- TestCSharpWindowCallbacks（本 change 任务 4.1 / 4.2 / 4.3 / 5.2）----
// 10 类窗口/输入回调走一整圈：C++ 侧用 `fake_window::System` 确定性触发，托管侧注册真实
// 逐类对拍。生命周期也在这里验：替换后只有新委托执行、置空后旧委托不再执行、重绑会注销旧表面对象、
// `Shutdown` 之前必须先执行托管注销（关闭后旧委托不再执行）。
//
// 红态怎么构造：让 `CallbackSlot.Release` 不释放 `GCHandle`（保活项不归零）、去掉替换/置空后的注销、
// 或让 `CSharpHost::Shutdown` 不调托管 `Shutdown` —— 本测试与脚本都会变红。
void TestCSharpWindowCallbacks(TestContext& ctx)
{
	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr)
	{
		throw std::runtime_error("IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}
	if (!pScriptHost->IsAvailable())
	{
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "托管侧不可用：%s", pScriptHost->LastError());
		throw std::runtime_error("E_CALLBACK_HOST");
	}

	struct CallbackEnvGuard
	{
		~CallbackEnvGuard()
		{
			::SetEnvironmentVariableA("CASCADED_CSHARP_CALLBACK_PROBE", nullptr);
			::SetEnvironmentVariableA("CASCADED_CSHARP_CALLBACK_PHASE", nullptr);
		}
	} envGuard;
	::SetEnvironmentVariableA("CASCADED_CSHARP_CALLBACK_PROBE", "1");
	::SetEnvironmentVariableA("CASCADED_CSHARP_CALLBACK_PHASE", "");

	// 全量跑时 `TestCSharpWindow` 会故意触发一次"未知接口编号 9"，引擎侧 `LastError` 会一直留着那条文本
	// （CSharpHost 只在托管侧写错误时才覆盖它）。这里先记下基线：只有本用例产生的错误才算失败。
	const std::string baselineError = pScriptHost->LastError();
	auto checkHostError = [&pScriptHost, &baselineError](char const* stage) {
		const std::string current = pScriptHost->LastError();
		if (current == baselineError)
		{
			return;
		}
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s 之后 LastError 非空：%s", stage, current.c_str());
		throw std::runtime_error("E_CALLBACK_ERROR");
	};
	auto logTrigger = [](char const* name, cawindow::IWindow* window, std::string const& args) {
		CA_LOG("[C++ 回调] {} window=0x{:x} args=({})", name, reinterpret_cast<uintptr_t>(window), args);
	};

	fake_window::System systemA;
	auto windowA = systemA.NewWindow(640, 480, "Callback Probe Window", true, true, true, false).lock();
	if (!windowA)
	{
		throw std::runtime_error("E_CALLBACK_WINDOW_A");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowA.get());
	// 默认实例 = 该接口**最先登记**的那一条：全量跑时 TestSimpleTriangle 已经登记过真实窗口系统，
	// 所以这里必须用同一个实例名去覆盖那一条，否则托管侧仍然绑到真实实现（假实现上的触发一次都不到）。
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, &systemA);

	// 失败时也要在**假实现还活着**的时候先关闭运行时：否则进程收尾时托管侧会去调一个已经析构的
	// 栈上夹具（`Host.Shutdown` → 注销回调 → 虚调用），把"测试失败"变成崩溃。
	try
	{

	// 固定非零显示器读数的 C++ 侧：托管侧在 Tick 里读同一份夹具数据，脚本逐字段对拍
	{
		const cawindow::MonitorInfo info = systemA.GetMonitor(0);
		CA_LOG("[C++ GetMonitor] count={}", systemA.GetMonitorCount());
		CA_LOG("[C++ GetMonitor] probe=1 id=0 rect=({},{},{},{}) work=({},{},{},{}) dpi={}", info.m_MonitorRect.x,
		       info.m_MonitorRect.y, info.m_MonitorRect.width, info.m_MonitorRect.height, info.m_WorkAreaRect.x,
		       info.m_WorkAreaRect.y, info.m_WorkAreaRect.width, info.m_WorkAreaRect.height, info.m_DPIScale);
	}

	// Tick #1：绑定 + 注册 10 类回调（托管侧断言保活项 = 10）
	pScriptHost->Tick(0.016);
	checkHostError("注册 10 类回调");

	// 10 类事件各触发一次；参数与 `UserScript.CallbackProbe` 的常量逐项一致
	int triggered = 0;
	logTrigger("SetWindowFocusCallback", windowA.get(), "1");
	triggered += systemA.TriggerWindowFocus(windowA.get(), true);
	logTrigger("SetCursorEnterCallback", windowA.get(), "1");
	triggered += systemA.TriggerCursorEnter(windowA.get(), true);
	logTrigger("SetCursorPosCallback", windowA.get(), "12.5,34.5");
	triggered += systemA.TriggerCursorPos(windowA.get(), 12.5f, 34.5f);
	logTrigger("SetMouseButtonCallback", windowA.get(), "1,0,3");
	triggered += systemA.TriggerMouseButton(windowA.get(), 1, 0, 3);
	logTrigger("SetScrollCallback", windowA.get(), "1.5,-2.5");
	triggered += systemA.TriggerScroll(windowA.get(), 1.5f, -2.5f);
	logTrigger("SetWindowCloseCallback", windowA.get(), "");
	triggered += systemA.TriggerWindowClose(windowA.get());
	logTrigger("SetWindowPosCallback", windowA.get(), "100.5,200.5");
	triggered += systemA.TriggerWindowPos(windowA.get(), 100.5f, 200.5f);
	logTrigger("SetWindowSizeCallback", windowA.get(), "800.5,600.5");
	triggered += systemA.TriggerWindowSize(windowA.get(), 800.5f, 600.5f);
	logTrigger("SetKeyCallback", windowA.get(), "65,30,1,2");
	triggered += systemA.TriggerKey(windowA.get(), 65, 30, 1, 2);
	logTrigger("SetCharCallback", windowA.get(), "65");
	triggered += systemA.TriggerChar(windowA.get(), 65u);
	if (triggered != 10)
	{
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "10 类回调只触发了 %d 类", triggered);
		throw std::runtime_error("E_CALLBACK_TRIGGER");
	}

	::SetEnvironmentVariableA("CASCADED_CSHARP_CALLBACK_PHASE", "verify-all");
	pScriptHost->Tick(0.016);
	checkHostError("校验 10 类回调并替换/置空");

	// 替换后的焦点回调执行；置空后的光标进入回调不再执行（不记 C++ 触发行，免得被当成第二组）
	int const replacedCalled = systemA.TriggerWindowFocus(windowA.get(), true);
	int const clearedCalled = systemA.TriggerCursorEnter(windowA.get(), true);
	if (replacedCalled != 1 || clearedCalled != 0)
	{
		std::snprintf(g_errorDetail, sizeof(g_errorDetail),
		              "替换后焦点回调触发结果 = %d（期望 1）、置空后光标进入触发结果 = %d（期望 0）", replacedCalled,
		              clearedCalled);
		throw std::runtime_error("E_CALLBACK_REPLACE");
	}

	::SetEnvironmentVariableA("CASCADED_CSHARP_CALLBACK_PHASE", "verify-replace");
	pScriptHost->Tick(0.016);
	checkHostError("校验替换与置空");

	// 任务 4.3：用户委托抛异常不许穿出原生边界；下一次 UpdateSystem 必须原样上报，随后正常回调仍执行
	systemA.TriggerScroll(windowA.get(), 3.5f, 4.5f);
	::SetEnvironmentVariableA("CASCADED_CSHARP_CALLBACK_PHASE", "verify-exception");
	pScriptHost->Tick(0.016);
	checkHostError("回调异常上报");
	systemA.TriggerScroll(windowA.get(), 5.5f, 6.5f);   // 异常之后重新注册的正常回调

	// 任务 4.3：跨线程回调不许直接进入托管委托（桥必须记录 1005 并停止该次调用）
	std::thread crossThread([&systemA, &windowA]() { systemA.TriggerWindowFocus(windowA.get(), true); });
	crossThread.join();
	::SetEnvironmentVariableA("CASCADED_CSHARP_CALLBACK_PHASE", "verify-thread");
	pScriptHost->Tick(0.016);
	checkHostError("跨线程回调拒绝");

	// 重绑：同一对 (编号, 实例名) 换成第二份实现，托管 EnsureBound 会 Dispose 旧表面对象
	fake_window::System systemB;
	auto windowB = systemB.NewWindow(640, 480, "Callback Probe Window", true, true, true, false).lock();
	if (!windowB)
	{
		throw std::runtime_error("E_CALLBACK_WINDOW_B");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, windowB.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, &systemB);
	::SetEnvironmentVariableA("CASCADED_CSHARP_CALLBACK_PHASE", "verify-rebind");
	pScriptHost->Tick(0.016);
	checkHostError("校验重绑");

	// 重绑已让托管侧释放旧表面对象并注册到新实现；现在触发两侧事件，再确认计数与保活项
	int const oldSystemCalled = systemA.TriggerWindowFocus(windowA.get(), true);
	int const newSystemCalled = systemB.TriggerWindowFocus(windowB.get(), true);
	if (oldSystemCalled != 0 || newSystemCalled != 1)
	{
		std::snprintf(g_errorDetail, sizeof(g_errorDetail),
		              "重绑后旧实现触发结果 = %d（期望 0）、新实现 = %d（期望 1）", oldSystemCalled, newSystemCalled);
		throw std::runtime_error("E_CALLBACK_REBIND");
	}
	::SetEnvironmentVariableA("CASCADED_CSHARP_CALLBACK_PHASE", "verify-rebind-done");
	pScriptHost->Tick(0.016);
	checkHostError("校验重绑后的回调执行");

	// 关闭：托管 `Shutdown` 必须先释放表面对象并注销回调，之后旧委托不许再执行
	pScriptHost->Shutdown();
	int const afterShutdown = systemB.TriggerWindowFocus(windowB.get(), true);
	if (afterShutdown != 0)
	{
		throw std::runtime_error("E_CALLBACK_SHUTDOWN");
	}
	if (pScriptHost->IsAvailable())
	{
		throw std::runtime_error("E_CALLBACK_STILL_AVAILABLE");
	}
	CA_LOG("[C++ 回调] Shutdown 之后旧委托不再执行（第二份实现的回调已被注销）");
	}
	catch (...)
	{
		pScriptHost->Shutdown();
		throw;
	}
}

// ---- TestGPUTiming（vulkan-gpu-queries / 能力 `gpu-graph-timing`）----
// 一张图：一个渲染 pass + 一个显式 `SetAsync(true)` 的计算 pass。调 `ExecuteGraphTimed` → `Wait()` →
// `Passes()`，断言两条结果、`passType`/`passIndex` 对得上、`queue` 是实际队列、`endNs >= beginNs`、
// 名称非空。
// 红态构造（后续任务）：2.2 / 3.2 把已交付结果改成指向被后续执行覆盖的缓冲；4.1 删掉某个后端
// compute pass 的查询、或把 direct 回退伪报成 compute 队列。
void TestGPUTiming(TestContext& ctx)
{
	// 失败详情必须**直接**写 stderr：异常消息跨 mimalloc / ucrtbase 两个堆的边界可能变成 0xDD
	// （见 `g_errorDetail` 那段注释），而任务 1.2 的验收要求 stderr 里有"当前后端不支持计时"原文。
	auto const fail = [](char const* code, castl::string const& detail) {
		std::cerr << "TestGPUTiming 失败：" << detail << std::endl;
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s", detail.c_str());
		throw std::runtime_error(code);
	};

	GPUTimingCapabilities const directCaps = ctx.pGPUBackend->GetTimingCapabilities(EGPUQueueType::eDirect);
	if (!directCaps.passTimestamps)
	{
		fail("E_TIMING_UNSUPPORTED", castl::string("当前后端不支持计时：direct 队列 passTimestamps = false"));
		return;
	}
	// 计算队列存不存在是后端的事：Vulkan 没有独立计算队列时，异步计算 pass 合法地回退到 direct
	// （design D4）。计算 pass 的期望队列由这个能力位决定，测试不假设跨后端映射相同。
	bool const computeQueueAvailable =
		ctx.pGPUBackend->GetTimingCapabilities(EGPUQueueType::eCompute).passTimestamps;

	auto newWindow = ctx.pWindowSystem->NewWindow(1024, 512, "GPUTiming");
	auto windowHandle = ctx.pGPUBackend->GetWindowHandle(newWindow.lock());
	ImageHandle windowBackBuffer(windowHandle);

	struct TimingVertex
	{
		std::array<float, 3> pos;
		std::array<float, 3> color;
	};
	std::vector<TimingVertex> const vertices = {
		{{-0.25f, -0.25f, 0.25f }, {1.0f, 0.0f, 0.0f}},
		{{0.25f, -0.25f, 0.25f }, {0.0f, 1.0f, 0.0f}},
		{{0.0f, 0.5f, 0.5f }, {0.0f, 0.0f, 1.0f}},
	};
	cacore::HashObj<VertexInputsDescriptor> const vertexDescs = VertexInputsDescriptor::Create(sizeof(TimingVertex),
		{
			VertexAttribute::Create(offsetof(TimingVertex, pos), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(TimingVertex, color), VertexInputFormat::eR32G32B32_SFloat, CANAME("COLOR")),
		}, false);

	BufferHandle vbuffer(CANAME("GPUTimingVertexBuffer"));
	BufferHandle computeBuffer(CANAME("GPUTimingComputeBuffer"));
	auto computeParams = ctx.pGPUBackend->CreateShaderStruct(CANAME("TestComputeBufferParams"));
	computeParams->SetBuffer(CANAME("RWVertexBuffer"), computeBuffer);

	// 渲染 pass 显式命名：名称规则要求取 `RenderPass::GetName()`（design D3）。
	cacore::NameHash const mainRenderPassName = CANAME("GPUTimingMainRenderPass");
	auto renderContent = [&](cacore::NameHash const& passName) -> RenderPass {
		return RenderPass::New(windowBackBuffer
			, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0.0f, 0.0f, 0.0f, 1.0f)))
			.Name(passName)
			.SetShaderInfo({ CAPATH("Shaders/Test/TestSimpleTriangle") })
			.Batch
			(
				DrawCallBatch::New()
				.VertexStream(CANAME("TestVerticesInput"), vertexDescs)
				.DrawCall(
					DrawCall::New()
					.SetVertexBuffer(CANAME("TestVerticesInput"), vbuffer)
					.Draw(vertices.size())
				)
			);
	};

	auto buildGraph = [&](bool asyncCompute) -> castl::shared_ptr<GPUGraph> {
		auto graph = castl::make_shared<GPUGraph>();
		graph->Present(windowBackBuffer)
			.AllocBuffer(vbuffer, GPUBufferDescriptor::Create(vertices.size(), sizeof(vertices[0])))
			.ScheduleData(vbuffer, vertices.data(), vertices.size() * sizeof(vertices[0]))
			.AllocBuffer(computeBuffer, GPUBufferDescriptor::Create(4, sizeof(float) * 3))
			.Comp(ComputeBatch::New(asyncCompute)
				.Dispatch(ComputeDispatch::Create({ CAPATH("Shaders/Test/TestComputeVertexBuffer") }, 1, 1, 1)
					.SetParam(CANAME("computeParams"), computeParams))
			)
			.Rast(renderContent(mainRenderPassName));
		return graph;
	};

	auto runTimed = [&](bool asyncCompute) {
		auto scheduler = ctx.pThreadManager->NewScheduler();
		return ctx.pGPUBackend->ExecuteGraphTimed(scheduler.get(), buildGraph(asyncCompute));
	};
	auto const findPass = [](std::span<GPUPassTiming const> all, EGPUTimedPassType type) -> GPUPassTiming const* {
		for (auto const& pass : all)
		{
			if (pass.passType == type)
				return &pass;
		}
		return nullptr;
	};

	// ---- 一、异步计算图 ----
	auto timingAsync = runTimed(true);
	if (!timingAsync)
	{
		fail("E_TIMING_NULL", castl::string("ExecuteGraphTimed 返回空结果（异步计算图）"));
		return;
	}
	timingAsync->Wait();
	std::span<GPUPassTiming const> const passes = timingAsync->Passes();
	if (passes.size() != 2)
	{
		fail("E_TIMING_COUNT", castl::string("异步计算图应返回两条结果，实际 ") + std::to_string(passes.size()));
	}
	GPUPassTiming const* pRender = findPass(passes, EGPUTimedPassType::eRender);
	GPUPassTiming const* pCompute = findPass(passes, EGPUTimedPassType::eCompute);
	if (pRender == nullptr || pCompute == nullptr)
	{
		fail("E_TIMING_TYPES", castl::string("两条结果的 passType 不是一个 eRender + 一个 eCompute"));
		return;
	}
	if (pRender->passIndex != 0 || pCompute->passIndex != 0)
	{
		fail("E_TIMING_INDEX", castl::string("passIndex 应分别是该类型内的原始序号 0 / 0，实际 ") +
			std::to_string(pRender->passIndex) + " / " + std::to_string(pCompute->passIndex));
	}
	if (pRender->queue != EGPUQueueType::eDirect)
	{
		fail("E_TIMING_RENDER_QUEUE", castl::string("渲染 pass 的队列应为 eDirect（实际 ") +
			std::to_string(static_cast<uint32_t>(pRender->queue)) + "）");
	}
	EGPUQueueType const expectedComputeQueue = computeQueueAvailable ? EGPUQueueType::eCompute : EGPUQueueType::eDirect;
	if (pCompute->queue != expectedComputeQueue)
	{
		fail("E_TIMING_COMPUTE_QUEUE", castl::string("异步计算 pass 的队列与后端实际队列不符：期望 ") +
			(computeQueueAvailable ? "eCompute" : "eDirect（后端没有独立计算队列）") + "，实际 " +
			std::to_string(static_cast<uint32_t>(pCompute->queue)));
	}
	if (pRender->name.empty() || pCompute->name.empty())
	{
		fail("E_TIMING_NAME", castl::string("结果名称不得为空：渲染 = \"") + pRender->name + "\"，计算 = \"" +
			pCompute->name + "\"");
	}
	// 名称规则（任务 2.1/3.1）：渲染 pass 取 RenderPass::GetName()，计算 pass 用 compute[<原始序号>]。
	if (pRender->name != "GPUTimingMainRenderPass")
	{
		fail("E_TIMING_RENDER_NAME", castl::string("渲染 pass 的名称应取 RenderPass::GetName() = "
			"\"GPUTimingMainRenderPass\"，实际 \"" + pRender->name + "\""));
	}
	if (pCompute->name != "compute[0]")
	{
		fail("E_TIMING_COMPUTE_NAME", castl::string("计算 pass 的名称应为 \"compute[0]\"，实际 \"") +
			pCompute->name + "\"");
	}
	if (pRender->endNs < pRender->beginNs || pCompute->endNs < pCompute->beginNs)
	{
		fail("E_TIMING_ORDER", castl::string("endNs 必须不小于 beginNs：渲染 ") + std::to_string(pRender->beginNs) +
			" → " + std::to_string(pRender->endNs) + "，计算 " + std::to_string(pCompute->beginNs) + " → " +
			std::to_string(pCompute->endNs));
	}
	CA_LOG("TestGPUTiming 异步计算图：SubmissionID = {}；渲染 pass（index {}，队列 eDirect）{} → {} ns，名称 \"{}\"；"
	       "计算 pass（index {}，队列 {}）{} → {} ns，名称 \"{}\"",
	       timingAsync->SubmissionID(), pRender->passIndex, pRender->beginNs, pRender->endNs, pRender->name,
	       pCompute->passIndex, computeQueueAvailable ? "eCompute" : "eDirect（后端回退）",
	       pCompute->beginNs, pCompute->endNs, pCompute->name);

	// 双后端一致性（任务 4.1）：把 pass 键规范化成可逐字比较的一行。两个后端跑同一个用例，
	// 这一行必须逐字相同；断言同时把集合钉死为 {(eRender,0),(eCompute,0)}。
	castl::string const asyncGraphKeyLine = castl::string("eRender:") + std::to_string(pRender->passIndex)
		+ ",eCompute:" + std::to_string(pCompute->passIndex);
	if (asyncGraphKeyLine != "eRender:0,eCompute:0")
	{
		fail("E_TIMING_KEYS", castl::string("同一张图的 pass 键集合应为 {(eRender,0),(eCompute,0)}，实际 {") +
			asyncGraphKeyLine + "}");
	}
	CA_LOG("TestGPUTiming pass 键：{}（两个后端同一张图必须逐字相同）", asyncGraphKeyLine);

	// ---- 二、已交付结果在后续执行后必须逐字段不变（任务 2.2 / 3.2）----
	// 做法（design D5）：先保存第一次结果的逐字段副本，再执行一张 pass 结构不同的计时图，
	// 然后**重新读**第一次结果的 Passes() 与副本逐项比较。这样比"第二次之后再读"更能确定性
	// 识别"结果指向了被后续执行覆盖的复用缓冲"。
	struct SavedPassTiming
	{
		EGPUTimedPassType passType = EGPUTimedPassType::eRender;
		uint32_t passIndex = 0;
		EGPUQueueType queue = EGPUQueueType::eNone;
		castl::string name;
		uint64_t beginNs = 0;
		uint64_t endNs = 0;
	};
	uint64_t const savedSubmissionID = timingAsync->SubmissionID();
	castl::vector<SavedPassTiming> savedPasses;
	savedPasses.reserve(passes.size());
	for (auto const& pass : passes)
	{
		SavedPassTiming saved{};
		saved.passType = pass.passType;
		saved.passIndex = pass.passIndex;
		saved.queue = pass.queue;
		saved.name = pass.name;
		saved.beginNs = pass.beginNs;
		saved.endNs = pass.endNs;
		savedPasses.push_back(castl::move(saved));
	}

	// 第二张图：pass 结构不同 —— 两个渲染 pass + 一个不请求异步的计算 pass（共 3 条结果）。
	auto buildDifferentGraph = [&]() -> castl::shared_ptr<GPUGraph> {
		auto graph = castl::make_shared<GPUGraph>();
		graph->Present(windowBackBuffer)
			.AllocBuffer(vbuffer, GPUBufferDescriptor::Create(vertices.size(), sizeof(vertices[0])))
			.ScheduleData(vbuffer, vertices.data(), vertices.size() * sizeof(vertices[0]))
			.AllocBuffer(computeBuffer, GPUBufferDescriptor::Create(4, sizeof(float) * 3))
			.Comp(ComputeBatch::New(false)
				.Dispatch(ComputeDispatch::Create({ CAPATH("Shaders/Test/TestComputeVertexBuffer") }, 1, 1, 1)
					.SetParam(CANAME("computeParams"), computeParams))
			)
			.Rast(renderContent(CANAME("GPUTimingSecondRenderPassA")))
			.Rast(renderContent(CANAME("GPUTimingSecondRenderPassB")));
		return graph;
	};

	std::unique_ptr<IGPUGraphTiming> timingDifferent;
	{
		auto scheduler = ctx.pThreadManager->NewScheduler();
		timingDifferent = ctx.pGPUBackend->ExecuteGraphTimed(scheduler.get(), buildDifferentGraph());
	}
	if (!timingDifferent)
	{
		fail("E_TIMING_NULL", castl::string("ExecuteGraphTimed 返回空结果（结构不同的第二张图）"));
		return;
	}
	timingDifferent->Wait();
	if (timingDifferent->Passes().size() != 3)
	{
		fail("E_TIMING_SECOND_COUNT", castl::string("第二张图应返回三条结果（两个渲染 + 一个计算），实际 ") +
			std::to_string(timingDifferent->Passes().size()));
	}
	if (timingDifferent->SubmissionID() <= savedSubmissionID)
	{
		fail("E_TIMING_SUBMISSION_ID", castl::string("SubmissionID 必须单调递增：第一次 ") +
			std::to_string(savedSubmissionID) + "，第二次 " + std::to_string(timingDifferent->SubmissionID()));
	}

	// 重新读第一次结果（对象还活着），与保存副本逐字段比较。
	std::span<GPUPassTiming const> const firstPassesAgain = timingAsync->Passes();
	if (timingAsync->SubmissionID() != savedSubmissionID)
	{
		fail("E_TIMING_STABLE_ID", castl::string("第二次执行后第一次结果的 SubmissionID 被改写：保存 ")
			+ std::to_string(savedSubmissionID) + "，现在 " + std::to_string(timingAsync->SubmissionID()));
	}
	if (firstPassesAgain.size() != savedPasses.size())
	{
		fail("E_TIMING_STABLE_COUNT", castl::string("第二次执行后第一次结果的条数变了：保存 ") +
			std::to_string(savedPasses.size()) + "，现在 " + std::to_string(firstPassesAgain.size()));
		return;
	}
	for (size_t i = 0; i < savedPasses.size(); ++i)
	{
		GPUPassTiming const& now = firstPassesAgain[i];
		SavedPassTiming const& saved = savedPasses[i];
		if (now.passType != saved.passType || now.passIndex != saved.passIndex
			|| now.queue != saved.queue || now.name != saved.name
			|| now.beginNs != saved.beginNs || now.endNs != saved.endNs)
		{
			fail("E_TIMING_STABLE_FIELD", castl::string("第二次执行后第一次结果的第 ") + std::to_string(i) +
				" 条被改写：保存（type " + std::to_string(static_cast<uint32_t>(saved.passType)) +
				"，index " + std::to_string(saved.passIndex) + "，queue " +
				std::to_string(static_cast<uint32_t>(saved.queue)) + "，name \"" + saved.name + "\"，" +
				std::to_string(saved.beginNs) + " → " + std::to_string(saved.endNs) + "），现在（type " +
				std::to_string(static_cast<uint32_t>(now.passType)) + "，index " + std::to_string(now.passIndex) +
				"，queue " + std::to_string(static_cast<uint32_t>(now.queue)) + "，name \"" + now.name + "\"，" +
				std::to_string(now.beginNs) + " → " + std::to_string(now.endNs) + "）");
		}
	}
	CA_LOG("TestGPUTiming 结果稳定性：第一次 SubmissionID = {}（{} 条），第二次 SubmissionID = {}（{} 条），"
	       "第一次结果逐字段与副本一致",
	       savedSubmissionID, savedPasses.size(), timingDifferent->SubmissionID(),
	       timingDifferent->Passes().size());

	// ---- 三、计算 pass 改为 SetAsync(false)：两边该 pass 的 queue 都必须是 direct（任务 4.1）----
	auto timingSyncCompute = runTimed(false);
	if (!timingSyncCompute)
	{
		fail("E_TIMING_NULL", castl::string("ExecuteGraphTimed 返回空结果（非异步计算图）"));
		return;
	}
	timingSyncCompute->Wait();
	std::span<GPUPassTiming const> const syncPasses = timingSyncCompute->Passes();
	if (syncPasses.size() != 2)
	{
		fail("E_TIMING_SYNC_COUNT", castl::string("非异步计算图应返回两条结果，实际 ") +
			std::to_string(syncPasses.size()));
	}
	GPUPassTiming const* pSyncRender = findPass(syncPasses, EGPUTimedPassType::eRender);
	GPUPassTiming const* pSyncCompute = findPass(syncPasses, EGPUTimedPassType::eCompute);
	if (pSyncRender == nullptr || pSyncCompute == nullptr)
	{
		fail("E_TIMING_SYNC_TYPES", castl::string("非异步计算图的两条结果不是一个 eRender + 一个 eCompute"));
		return;
	}
	if (pSyncCompute->queue != EGPUQueueType::eDirect)
	{
		fail("E_TIMING_SYNC_COMPUTE_QUEUE", castl::string("SetAsync(false) 的计算 pass 实际记录在 direct 队列上，"
			"结果必须如实报 eDirect，不得按 pass 类型伪报 —— 实际 ") +
			std::to_string(static_cast<uint32_t>(pSyncCompute->queue)));
	}
	if (pSyncCompute->name != "compute[0]")
	{
		fail("E_TIMING_SYNC_COMPUTE_NAME", castl::string("非异步计算 pass 的名称应为 \"compute[0]\"，实际 \"") +
			pSyncCompute->name + "\"");
	}
	if (pSyncCompute->endNs < pSyncCompute->beginNs)
	{
		fail("E_TIMING_SYNC_ORDER", castl::string("endNs 必须不小于 beginNs：计算 ") +
			std::to_string(pSyncCompute->beginNs) + " → " + std::to_string(pSyncCompute->endNs));
	}
	castl::string const syncGraphKeyLine = castl::string("eRender:") + std::to_string(pSyncRender->passIndex)
		+ ",eCompute:" + std::to_string(pSyncCompute->passIndex);
	if (syncGraphKeyLine != "eRender:0,eCompute:0")
	{
		fail("E_TIMING_SYNC_KEYS", castl::string("非异步计算图的 pass 键集合应为 {(eRender,0),(eCompute,0)}，实际 {") +
			syncGraphKeyLine + "}");
	}
	CA_LOG("TestGPUTiming 非异步计算图：SubmissionID = {}；pass 键 {}；计算 pass（index {}，队列 eDirect）{} → {} ns，"
	       "名称 \"{}\"",
	       timingSyncCompute->SubmissionID(), syncGraphKeyLine, pSyncCompute->passIndex,
	       pSyncCompute->beginNs, pSyncCompute->endNs, pSyncCompute->name);
}

// ---- imgui-docking-sceneview 用例（2.1 / 3.1 / 4.1 / 5.1 / 1.1）----
// 五条都是**独立进程用例**（IMGUIContext 上下文只初始化一次），只走 `--test <名字>` 单跑，不进全量顺序跑。
//
// 红态一律用**环境变量构造器**（与 CASCADED_CSHARP_SELFTEST 同一口径，默认关、零行为）：
//   * `CASCADED_IMGUI_DOCKING_PHASE_MISPLACE=before-dockspace` —— OnFrame 挪到 dockspace 之前（2.1 红态）；
//   * `CASCADED_IMGUI_DOCKING_NODOCKSPACE=1`                 —— 不提交 dockspace（3.1 红态）；
//   * C# 探针 mode 的 `norender` / `late`                    —— 场景未渲 / 后渲（5.1 红态①②）。
// 红态跑法下用例**必须失败**并点名 `E_DOCKING_*`（证据就是那条失败读数），绿态跑法必须通过。
namespace
{
	std::string EnvTextA(char const* name)
	{
		char value[1024] = {};
		DWORD const length = ::GetEnvironmentVariableA(name, value, static_cast<DWORD>(sizeof(value)));
		return length == 0 ? std::string() : std::string(value);
	}

	bool EnvFlagA(char const* name)
	{
		std::string const value = EnvTextA(name);
		return !value.empty() && value != "0";
	}

	void SetEnvA(char const* name, std::string const& value)
	{
		::SetEnvironmentVariableA(name, value.empty() ? nullptr : value.c_str());
	}

	// 用例结束（含异常路径）把本批所有门控/读数变量清回"未设置"，同进程后续用例不受影响。
	struct DockingEnvGuard
	{
		~DockingEnvGuard()
		{
			for (char const* name : { "CASCADED_IMGUI_DOCKING_FRAME", "CASCADED_IMGUI_DOCKING_FRAME_INDEX",
				"CASCADED_IMGUI_DOCKING_TRACE",
				"CASCADED_IMGUI_DOCKING_PHASE_MISPLACE", "CASCADED_IMGUI_DOCKING_NODOCKSPACE",
				"CASCADED_IMGUI_DOCKING_ZERO_SIZE", "CASCADED_IMGUI_DOCKING_PROBE",
				"CASCADED_IMGUI_DOCKING_PROBE_MODE", "CASCADED_IMGUI_DOCKING_PROBE_RENDER_NOW",
				"CASCADED_IMGUI_DOCKING_RED", "CASCADED_IMGUI_TWO_SCENES",
				"CASCADED_IMGUI_DOCKING_FLOAT_VIEWPORT", "CASCADED_IMGUI_DOCKING_FLOAT_INSIDE",
				"CASCADED_IMGUI_SCENE_SPIKE", "CASCADED_IMGUI_SCENE_SPIKE_PHASE",
				"CASCADED_IMGUI_SCENE_SPIKE_RENDER_NOW",
				// imgui-webview-spike：C# 探针门控 / 模式 / 输入注入通道 / 关闭开关 / 红态变体。
				"CASCADED_IMGUI_WEBVIEW_PROBE", "CASCADED_IMGUI_WEBVIEW_PROBE_MODE",
				"CASCADED_IMGUI_WEBVIEW_MOUSE", "CASCADED_IMGUI_WEBVIEW_MOUSE_BUTTON",
				"CASCADED_IMGUI_WEBVIEW_MOUSE_WHEEL", "CASCADED_IMGUI_WEBVIEW_PROBE_SHUTDOWN",
				"CASCADED_IMGUI_WEBVIEW_RED", "CASCADED_IMGUI_WEBVIEW_HOLD",
				// imgui-asset-browser：资产浏览器探针门控 / 模式 / 输入注入 / 关闭开关 / 红态 / HOLD；
				// 以及编辑器「仅后端模式」门控与它的红态构造器（残留 =off / =ignore-off 会让壳依赖用例超时
				// 或不建壳，必须在用例结束清回未设置）。
				"CASCADED_IMGUI_ASSET_BROWSER", "CASCADED_IMGUI_ASSET_BROWSER_MODE",
				"CASCADED_IMGUI_ASSET_BROWSER_MOUSE", "CASCADED_IMGUI_ASSET_BROWSER_MOUSE_BUTTON",
				"CASCADED_IMGUI_ASSET_BROWSER_MOUSE_WHEEL", "CASCADED_IMGUI_ASSET_BROWSER_SHUTDOWN",
				"CASCADED_IMGUI_ASSET_BROWSER_RED", "CASCADED_IMGUI_ASSET_BROWSER_HOLD",
				"CASCADED_EDITOR_SHELL", "CASCADED_EDITOR_SHELL_SELFTEST",
				// editor-imgui-shell：UI 门控 / 捕获间隔（残留 UI=imgui 会让后续用例进入 ImGui 壳模式）。
				"CASCADED_EDITOR_UI", "CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL" })
			{
				::SetEnvironmentVariableA(name, nullptr);
			}
		}
	};

	// 场景颜色（与 C# 的 DockingSceneColor.ForFrame 同一公式；前四帧另外写死常量，防止公式两边一起错）。
	//   R = 40 + (n*37)%200、G = 60 + (n*53)%180、B = 80 + (n*71)%160，n 从 1 开始。
	struct DockingRGB
	{
		uint8_t r;
		uint8_t g;
		uint8_t b;
	};

	DockingRGB ExpectedSceneColor(int frame)
	{
		int const n = frame < 1 ? 1 : frame;
		return { static_cast<uint8_t>(40 + (n * 37) % 200), static_cast<uint8_t>(60 + (n * 53) % 180),
		         static_cast<uint8_t>(80 + (n * 71) % 160) };
	}

	// 写死的前十帧颜色（独立抄一遍公式结果，不从被测读数里取；用例最多用到第 7 帧左右）。
	DockingRGB const kExpectedSceneColors[] = {
		{ 77, 113, 151 }, { 114, 166, 222 }, { 151, 219, 133 }, { 188, 92, 204 }, { 225, 145, 115 },
		{ 62, 198, 186 }, { 99, 71, 97 }, { 136, 124, 168 }, { 173, 177, 239 }, { 210, 230, 150 },
	};

	DockingRGB HardcodedSceneColor(int frame)
	{
		if (frame >= 1 && frame <= 10)
		{
			return kExpectedSceneColors[frame - 1];
		}
		return ExpectedSceneColor(frame);
	}

	// 多原生窗口测试的浮窗颜色（与 C# DockingSceneColor.ForFrameViewFloat 同一公式）：绿系为主
	// （红 ≤49、绿 ≥180、蓝 ≤69），与单场景色、5.2 的 A/B 两窗颜色在任意帧都互异 ——
	// 次级 OS 窗口的捕获像素因此能证明"浮窗显示的是它自己的纹理"，不是主窗场景色的回声。
	DockingRGB ExpectedFloatSceneColor(int frame)
	{
		int const n = frame < 1 ? 1 : frame;
		return { static_cast<uint8_t>(10 + (n * 19) % 40), static_cast<uint8_t>(180 + (n * 13) % 60),
		         static_cast<uint8_t>(20 + (n * 31) % 50) };
	}

	// 前十六帧写死一份（独立抄公式结果，不从 C# 读数里取，防止两侧公式一起错）。
	DockingRGB const kExpectedFloatSceneColors[] = {
		{ 29, 193, 51 }, { 48, 206, 32 }, { 27, 219, 63 }, { 46, 232, 44 }, { 25, 185, 25 },
		{ 44, 198, 56 }, { 23, 211, 37 }, { 42, 224, 68 }, { 21, 237, 49 }, { 40, 190, 30 },
		{ 19, 203, 61 }, { 38, 216, 42 }, { 17, 229, 23 }, { 36, 182, 54 }, { 15, 195, 35 },
		{ 34, 208, 66 },
	};

	DockingRGB HardcodedFloatSceneColor(int frame)
	{
		if (frame >= 1 && frame <= static_cast<int>(std::size(kExpectedFloatSceneColors)))
		{
			return kExpectedFloatSceneColors[frame - 1];
		}
		return ExpectedFloatSceneColor(frame);
	}

	struct DockingTraceEntry
	{
		int frame = 0;
		int call = 0;
		int tick = 0;
		std::string phase;
	};

	std::vector<DockingTraceEntry> ReadDockingTrace(std::filesystem::path const& path)
	{
		std::vector<DockingTraceEntry> entries;
		std::ifstream in(path, std::ios::in | std::ios::binary);
		if (!in.is_open())
		{
			return entries;
		}
		std::string line;
		while (std::getline(in, line))
		{
			if (!line.empty() && line.back() == '\r')
			{
				line.pop_back();
			}
			DockingTraceEntry entry;
			std::istringstream tokens(line);
			std::string token;
			while (tokens >> token)
			{
				const std::size_t equals = token.find('=');
				if (equals == std::string::npos)
				{
					continue;
				}
				const std::string key = token.substr(0, equals);
				const std::string value = token.substr(equals + 1);
				if (key == "frame") entry.frame = std::atoi(value.c_str());
				else if (key == "call") entry.call = std::atoi(value.c_str());
				else if (key == "tick") entry.tick = std::atoi(value.c_str());
				else if (key == "phase") entry.phase = value;
			}
			if (!entry.phase.empty())
			{
				entries.push_back(entry);
			}
		}
		return entries;
	}

	std::string DescribePhases(std::vector<std::string> const& phases)
	{
		std::string text;
		for (std::size_t index = 0; index < phases.size(); ++index)
		{
			if (index != 0)
			{
				text += " → ";
			}
			text += phases[index];
		}
		return text.empty() ? std::string("（空）") : text;
	}

	std::vector<std::string> PhasesOfCall(std::vector<DockingTraceEntry> const& trace, int call)
	{
		std::vector<std::string> phases;
		for (DockingTraceEntry const& entry : trace)
		{
			if (entry.call == call)
			{
				phases.push_back(entry.phase);
			}
		}
		return phases;
	}

	std::vector<uint8_t> ReadbackRGBA(TestContext& ctx, ImageHandle const& image, uint32_t width, uint32_t height,
	                                  bool* ok)
	{
		std::vector<uint8_t> pixels(static_cast<std::size_t>(GetImageByteSize(width, height,
			ETextureFormat::E_R8G8B8A8_UNORM)));
		auto token = ctx.pGPUBackend->Readback(image, pixels);
		if (!token)
		{
			*ok = false;
			return pixels;
		}
		token->Wait();
		*ok = true;
		return pixels;
	}

	std::array<uint8_t, 4> CenterPixelRGBA(std::vector<uint8_t> const& pixels, uint32_t width, uint32_t height)
	{
		std::array<uint8_t, 4> rgba{ 0, 0, 0, 0 };
		const std::size_t index = (static_cast<std::size_t>(height / 2u) * width + width / 2u) * 4u;
		if (index + 3u < pixels.size())
		{
			rgba = { pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3] };
		}
		return rgba;
	}

	void TestEmptyGPUGraph(TestContext& ctx)
	{
		auto* backend = ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		std::cout << "[empty-graph] before empty submit" << std::endl;
		backend->ExecuteGraph(scheduler.get(), castl::make_shared<GPUGraph>());
		std::cout << "[empty-graph] empty submit returned" << std::endl;

		constexpr uint32_t size = 64;
		auto target = CreateCaptureRT(ctx, size, size);
		auto draw = castl::make_shared<GPUGraph>();
		struct Vertex { float position[3]; float color[3]; };
		std::array<Vertex, 3> vertices{{
			{{-0.5f, -0.5f, 0.5f}, {1, 0, 0}},
			{{ 0.5f, -0.5f, 0.5f}, {1, 0, 0}},
			{{ 0.0f,  0.5f, 0.5f}, {1, 0, 0}}
		}};
		auto layout = VertexInputsDescriptor::Create(sizeof(Vertex), {
			VertexAttribute::Create(offsetof(Vertex, position), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(Vertex, color), VertexInputFormat::eR32G32B32_SFloat, CANAME("COLOR"))
		}, false);
		BufferHandle buffer(CANAME("EmptyGraphVertices"));
		draw->AllocBuffer(buffer, GPUBufferDescriptor::Create(vertices.size(), sizeof(Vertex)))
			.ScheduleData(buffer, vertices)
			.Rast(RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 1, 0, 1)))
				.SetShaderInfo({ CAPATH("Shaders/Test/TestSimpleTriangle") })
				.Batch(DrawCallBatch::New().VertexStream(CANAME("vertices"), layout)
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("vertices"), buffer).Draw(vertices.size()))));
		backend->ExecuteGraph(scheduler.get(), draw);
		backend->WaitIdle();
		bool ok = false;
		auto pixels = ReadbackRGBA(ctx, target, size, size, &ok);
		if (!ok || CenterPixelRGBA(pixels, size, size) != std::array<uint8_t, 4>{255, 0, 0, 255})
			throw std::runtime_error("TestEmptyGPUGraph: expected red triangle after empty submit");
		std::cout << "[empty-graph] draw readback passed" << std::endl;

		auto texture = backend->CreateGPUTexture(
			GPUTextureDescriptor::Create(size, size, ETextureFormat::E_R8G8B8A8_UNORM),
			ETextureAccessType::eTransferDst | ETextureAccessType::eTransferSrc | ETextureAccessType::eSampled);
		ImageHandle image(texture);
		auto upload = castl::make_shared<GPUGraph>();
		std::vector<uint8_t> pattern(pixels.size());
		for (size_t i = 0; i < pattern.size(); ++i)
			pattern[i] = static_cast<uint8_t>(17 + i * 31);
		upload->ScheduleData(image, pattern.data(), pattern.size());
		backend->ExecuteGraph(scheduler.get(), upload);
		backend->WaitIdle();
		pixels = ReadbackRGBA(ctx, image, size, size, &ok);
		if (!ok || pixels != pattern)
			throw std::runtime_error("TestEmptyGPUGraph: transfer-only upload mismatch");

		// A pending backbuffer capture is fulfilled by the present path itself.
		auto window = ctx.pWindowSystem->NewWindow(size, size, "TestEmptyGPUGraph").lock();
		auto surface = backend->GetWindowHandle(window);
		if (!surface || !surface->IsValid())
			throw std::runtime_error("TestEmptyGPUGraph: window surface unavailable");
		const auto& desc = surface->GetBackbufferDescriptor();
		std::vector<uint8_t> captured(GetImageByteSize(desc.width, desc.height, desc.format));
		ImageHandle backbuffer(surface);
		auto pending = backend->Readback(backbuffer, captured);
		if (!pending || pending->IsReady())
			throw std::runtime_error("TestEmptyGPUGraph: expected pending backbuffer capture");
		auto finalize = castl::make_shared<GPUGraph>();
		finalize->Present(backbuffer);
		backend->ExecuteGraph(scheduler.get(), finalize);
		backend->WaitIdle();
		if (!pending->IsReady())
			throw std::runtime_error("TestEmptyGPUGraph: finalize-only present did not fulfill capture");
		std::cout << "[empty-graph] transfer and finalize controls passed" << std::endl;
	}

	uint64_t Fnv1aBytes(std::vector<uint8_t> const& bytes)
	{
		uint64_t hash = 1469598103934665603ull;
		for (uint8_t value : bytes)
		{
			hash ^= value;
			hash *= 1099511628211ull;
		}
		return hash;
	}

	bool SameRGBA(std::array<uint8_t, 4> const& actual, DockingRGB const& expected, int alpha)
	{
		return actual[0] == expected.r && actual[1] == expected.g && actual[2] == expected.b &&
		       actual[3] == static_cast<uint8_t>(alpha);
	}

	std::string DescribeRGBA(std::array<uint8_t, 4> const& rgba)
	{
		return "(" + std::to_string(rgba[0]) + "," + std::to_string(rgba[1]) + "," + std::to_string(rgba[2]) + "," +
		       std::to_string(rgba[3]) + ")";
	}

	struct DockingProbeSetup
	{
		cs_script::IScriptHost* host = nullptr;
		castl::shared_ptr<cawindow::IWindow> window;
		imgui_display::IImGuiUI* ui = nullptr;
		int width = 0;
		int height = 0;
	};

	// 公共装配：建窗 → 登记窗口实例（1/2）→ Initialize → 清 imgui.ini → 第一次 Tick 造 C# 反向实现 →
	// 取反向函数表 + `ResolveImpl(句柄)` 拿代理指针。失败一律 `E_DOCKING_*` 点名。
	DockingProbeSetup PrepareDockingProbe(TestContext& ctx, std::filesystem::path const& readings,
	                                      char const* mode)
	{
		DockingProbeSetup setup;
		setup.host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
		if (setup.host == nullptr || !setup.host->IsAvailable())
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail), "E_DOCKING_HOST: IScriptHost 取不到或托管侧不可用");
			throw std::runtime_error("E_DOCKING_HOST");
		}
		if (ctx.pIMGUIContext == nullptr)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail), "E_DOCKING_CONTEXT: IMGUIContext 取不到");
			throw std::runtime_error("E_DOCKING_CONTEXT");
		}
		SetEnvA("CASCADED_IMGUI_DOCKING_FRAME", "1");
		SetEnvA("CASCADED_IMGUI_DOCKING_PROBE", readings.string());
		SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_MODE", mode);
		auto newWindow = ctx.pWindowSystem->NewWindow(720, 480, "ImGui Docking Test");
		setup.window = newWindow.lock();
		if (!setup.window)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail), "E_DOCKING_WINDOW: NewWindow 返回空弱引用");
			throw std::runtime_error("E_DOCKING_WINDOW");
		}
		setup.host->SetInterfaceInstance(1, kWindowInstanceName, setup.window.get());
		setup.host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
		{
			auto scheduler = ctx.pThreadManager->NewScheduler();
			auto initializeGraph = castl::make_shared<GPUGraph>();
			ctx.pIMGUIContext->Initialize(ctx.editorConfigPath, setup.window, initializeGraph.get(), ctx.PrepareUiShader());
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), initializeGraph);
		}
		setup.window->GetWindowSize(setup.width, setup.height);
		{
			// 跑前清 imgui.ini（spec「跑前 MUST 清 imgui.ini」）：本批不做布局持久化，测试也不许被旧布局干扰。
			std::error_code ignored;
			std::filesystem::remove("imgui.ini", ignored);
		}
		ImGui::GetIO().IniFilename = nullptr;
		int32_t const firstTick = setup.host->Tick(0.016);
		if (firstTick != 1)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail), "E_DOCKING_TICK: 首次 Tick 回值 %d，期望 1", firstTick);
			throw std::runtime_error("E_DOCKING_TICK");
		}
		uint64_t const uiHandle = std::strtoull(ReadProbeValue(readings, "ui_handle").c_str(), nullptr, 10);
		if (uiHandle == 0)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail),
				"E_DOCKING_UI_HANDLE: C# 没有建 IImGuiUI 反向实现（ui_handle=0；probe_error=%s）",
				ReadProbeValue(readings, "probe_error").c_str());
			throw std::runtime_error("E_DOCKING_UI_HANDLE");
		}
		std::vector<unsigned char> tableStorage;
		auto* uiTable = FetchReverseTable<imgui_display__IImGuiUIApi_v2>(
			setup.host, kBindingInterfaceIdimgui_display__IImGuiUI, tableStorage);
		if (uiTable == nullptr)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail),
				"E_DOCKING_UI_TABLE: 取不到 IImGuiUI 反向函数表（kBindingPolicies / 登记表缺行？）");
			throw std::runtime_error("E_DOCKING_UI_TABLE");
		}
		setup.ui = static_cast<imgui_display::IImGuiUI*>(uiTable->ResolveImpl(uiHandle));
		if (setup.ui == nullptr)
		{
			std::snprintf(g_errorDetail, sizeof(g_errorDetail),
				"E_DOCKING_UI_RESOLVE: ResolveImpl(句柄 %llu) 返回空", static_cast<unsigned long long>(uiHandle));
			throw std::runtime_error("E_DOCKING_UI_RESOLVE");
		}
		CA_LOG("TestImGuiDocking：窗口 {}x{}、C# 反向实现句柄 {}、代理地址 {:X}、模式 {}", setup.width, setup.height,
		       static_cast<unsigned long long>(uiHandle), reinterpret_cast<uintptr_t>(setup.ui), mode);
		return setup;
	}

	// 跑一个门控帧：UpdateIMGUI（C++ 驱动相位）→ PrepareDrawData/Draw/Present → ExecuteGraph。
	// `captureTarget` 有效时同一个 IMGUI pass 也镜像进它（用例读中心像素用）。
	void RunGatedDockingFrame(TestContext& ctx, ImageHandle captureTarget = ImageHandle())
	{
		ctx.pWindowSystem->UpdateSystem();
		ctx.pIMGUIContext->UpdateIMGUI();
		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->PrepareDrawData(graph.get());
		ctx.pIMGUIContext->Draw(graph.get(), captureTarget);
		for (auto& surface : ctx.pIMGUIContext->GetWindowHandles())
		{
			graph->Present(ImageHandle(surface));
		}
		if (graph->GetGraphStages().empty() && graph->GetFinalizePass().m_PresentBackBuffers.empty())
		{
			// 空图保护：后端 BuildDependencyFreeBatches 对空 passDeps 会无限循环（既有用例的同一守卫）。
			CA_LOG("TestImGuiDocking：本帧没有可渲染内容（空图保护，跳过 ExecuteGraph）");
			return;
		}
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);
	}

	// ---- 5.2 双 SceneView：两张独立外部纹理、两种当帧色、两窗各自捕获 ----
	// 颜色公式与 C# 的 DockingSceneColor.ForFrameViewA/B 相同；前 24 帧另写死一份（独立抄，
	// 防止两侧公式一起错）。A 偏红（红分量恒 >=160），B 偏蓝（红分量恒 <=69），任何帧都互异。
	DockingRGB ExpectedTwoSceneViewAColor(int frame)
	{
		int const n = frame < 1 ? 1 : frame;
		return { static_cast<uint8_t>(160 + (n * 17) % 80), static_cast<uint8_t>(30 + (n * 11) % 60),
		         static_cast<uint8_t>(30 + (n * 7) % 50) };
	}

	DockingRGB ExpectedTwoSceneViewBColor(int frame)
	{
		int const n = frame < 1 ? 1 : frame;
		return { static_cast<uint8_t>(20 + (n * 11) % 50), static_cast<uint8_t>(40 + (n * 13) % 60),
		         static_cast<uint8_t>(150 + (n * 19) % 90) };
	}

	DockingRGB const kExpectedTwoSceneViewAColors[] = {
		{ 177, 41, 37 }, { 194, 52, 44 }, { 211, 63, 51 }, { 228, 74, 58 }, { 165, 85, 65 },
		{ 182, 36, 72 }, { 199, 47, 79 }, { 216, 58, 36 }, { 233, 69, 43 }, { 170, 80, 50 },
		{ 187, 31, 57 }, { 204, 42, 64 }, { 221, 53, 71 }, { 238, 64, 78 }, { 175, 75, 35 },
		{ 192, 86, 42 }, { 209, 37, 49 }, { 226, 48, 56 }, { 163, 59, 63 }, { 180, 70, 70 },
		{ 197, 81, 77 }, { 214, 32, 34 }, { 231, 43, 41 }, { 168, 54, 48 },
	};

	DockingRGB const kExpectedTwoSceneViewBColors[] = {
		{ 31, 53, 169 }, { 42, 66, 188 }, { 53, 79, 207 }, { 64, 92, 226 }, { 25, 45, 155 },
		{ 36, 58, 174 }, { 47, 71, 193 }, { 58, 84, 212 }, { 69, 97, 231 }, { 30, 50, 160 },
		{ 41, 63, 179 }, { 52, 76, 198 }, { 63, 89, 217 }, { 24, 42, 236 }, { 35, 55, 165 },
		{ 46, 68, 184 }, { 57, 81, 203 }, { 68, 94, 222 }, { 29, 47, 151 }, { 40, 60, 170 },
		{ 51, 73, 189 }, { 62, 86, 208 }, { 23, 99, 227 }, { 34, 52, 156 },
	};

	DockingRGB HardcodedTwoSceneViewAColor(int frame)
	{
		if (frame >= 1 && frame <= static_cast<int>(std::size(kExpectedTwoSceneViewAColors)))
		{
			return kExpectedTwoSceneViewAColors[frame - 1];
		}
		return ExpectedTwoSceneViewAColor(frame);
	}

	DockingRGB HardcodedTwoSceneViewBColor(int frame)
	{
		if (frame >= 1 && frame <= static_cast<int>(std::size(kExpectedTwoSceneViewBColors)))
		{
			return kExpectedTwoSceneViewBColors[frame - 1];
		}
		return ExpectedTwoSceneViewBColor(frame);
	}

	std::array<uint8_t, 4> PixelAtRGBA(std::vector<uint8_t> const& pixels, uint32_t width, uint32_t height,
	                                   float x, float y)
	{
		std::array<uint8_t, 4> rgba{ 0, 0, 0, 0 };
		if (width == 0u || height == 0u || pixels.empty())
		{
			return rgba;
		}
		long const px = std::lround(x);
		long const py = std::lround(y);
		long const clampedX = px < 0 ? 0 : (px >= static_cast<long>(width) ? static_cast<long>(width) - 1 : px);
		long const clampedY = py < 0 ? 0 : (py >= static_cast<long>(height) ? static_cast<long>(height) - 1 : py);
		std::size_t const index =
			(static_cast<std::size_t>(clampedY) * width + static_cast<std::size_t>(clampedX)) * 4u;
		if (index + 3u < pixels.size())
		{
			rgba = { pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3] };
		}
		return rgba;
	}

	std::array<uint8_t, 4> SampleRectCenterRGBA(std::vector<uint8_t> const& pixels, uint32_t width, uint32_t height,
	                                            cacore::Rect<float> const& rect)
	{
		return PixelAtRGBA(pixels, width, height, rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f);
	}

	bool SamePixel(std::array<uint8_t, 4> const& lhs, std::array<uint8_t, 4> const& rhs)
	{
		return lhs[0] == rhs[0] && lhs[1] == rhs[1] && lhs[2] == rhs[2] && lhs[3] == rhs[3];
	}

	bool ReadReportedRect(std::filesystem::path const& readings, char const* key, std::array<float, 4>* rect)
	{
		std::string const text = ReadProbeValue(readings, key);
		if (text.empty())
		{
			return false;
		}
		return std::sscanf(text.c_str(), "%f,%f,%f,%f", &(*rect)[0], &(*rect)[1], &(*rect)[2], &(*rect)[3]) == 4;
	}

	// 双 SceneView 一帧的全部结构化读数（一窗一份：矩形/捕获中心/RT 中心/RT 哈希/句柄）。
	struct TwoSceneFrameSample
	{
		int frameA = 0;
		int frameB = 0;
		uint64_t handleA = 0;
		uint64_t handleB = 0;
		uint64_t hashA = 0;
		uint64_t hashB = 0;
		std::array<uint8_t, 4> rtCenterA{ 0, 0, 0, 0 };
		std::array<uint8_t, 4> rtCenterB{ 0, 0, 0, 0 };
		std::array<uint8_t, 4> captureA{ 0, 0, 0, 0 };
		std::array<uint8_t, 4> captureB{ 0, 0, 0, 0 };
		cacore::Rect<float> contentA{};
		cacore::Rect<float> contentB{};
		std::array<float, 4> reportedA{ 0.0f, 0.0f, 0.0f, 0.0f };
		std::array<float, 4> reportedB{ 0.0f, 0.0f, 0.0f, 0.0f };
		long long rtWidthA = 0;
		long long rtHeightA = 0;
		long long rtWidthB = 0;
		long long rtHeightB = 0;
		long long passesA = 0;
		long long passesB = 0;
		bool dockedA = false;
		bool dockedB = false;
		bool shared = false;
	};

	// 跑一帧双 SceneView 并取全部读数。失败（读回/句柄解析/C++ oracle 缺数据）返回 false 并写原因。
	bool SampleTwoSceneFrame(TestContext& ctx, DockingProbeSetup const& setup,
	                         std::filesystem::path const& readings, ImageHandle const& captureRT,
	                         TwoSceneFrameSample* out, std::string* error)
	{
		// 这一帧必须手动拆成两段：C# OnFrame（渲两张场景纹理 + 提交两个 SceneView）之后、ImGui 采样图
		// 执行之前，先把两张场景 RT 读回。外部 eRT 纹理的 `Readback` 以 COLOR_ATTACHMENT_OPTIMAL 为旧
		// 布局并把纹理复位回 RT（RenderBackend_Vulkan.cpp 的 Readback 注释）；1.1 spike S7 实测：放在
		// 采样图之后读，实际布局是 SHADER_READ_ONLY、读回屏障却按 RT 假定，验证层报错且拿不到 token。
		// 捕获 RT 是图执行完才写入的，仍放在图执行之后读。
		ctx.pWindowSystem->UpdateSystem();
		ctx.pIMGUIContext->UpdateIMGUI();
		auto readInt = [&readings](char const* key) -> long long {
			return std::strtoll(ReadProbeValue(readings, key).c_str(), nullptr, 10);
		};
		auto readU64 = [&readings](char const* key) -> uint64_t {
			return std::strtoull(ReadProbeValue(readings, key).c_str(), nullptr, 10);
		};
		out->frameA = static_cast<int>(readInt("rendered_frame0"));
		out->frameB = static_cast<int>(readInt("rendered_frame1"));
		out->passesA = readInt("scene_passes0");
		out->passesB = readInt("scene_passes1");
		out->shared = readInt("two_scenes_shared") != 0;
		out->rtWidthA = readInt("rt_width0");
		out->rtHeightA = readInt("rt_height0");
		out->rtWidthB = readInt("rt_width1");
		out->rtHeightB = readInt("rt_height1");
		// OnFrame 完整跑完的标记（C# 在 switch 末尾写）：不相等说明本帧中途异常/提前返回，读数文件里
		// 的矩形/句柄是上一帧的旧值（5.2 曾因旧 wrapper 被 Dispose 后取描述符抛异常而踩到）。
		long long const doneTick = readInt("onframe_done");
		if (doneTick != out->frameA || out->frameA <= 0)
		{
			*error = "C# OnFrame 没有完整跑完（onframe_done=" + std::to_string(doneTick) + "、rendered_frame0=" +
				std::to_string(out->frameA) + "）—— 中途异常/提前返回，读数文件里是旧值；probe_error=" +
				ReadProbeValue(readings, "probe_error");
			return false;
		}
		if (!ReadReportedRect(readings, "rect0", &out->reportedA))
		{
			*error = "读数文件缺 rect0（SceneView 没被调？）";
			return false;
		}
		if (!ReadReportedRect(readings, "rect1", &out->reportedB))
		{
			*error = "读数文件缺 rect1（SceneView2 没被调？）";
			return false;
		}
		if (!ctx.pIMGUIContext->GetSceneViewContentRect(0, &out->contentA))
		{
			*error = "C++ 没有记录 scene id 0 的 SceneView 内容区矩形";
			return false;
		}
		if (!ctx.pIMGUIContext->GetSceneViewContentRect(1, &out->contentB))
		{
			*error = "C++ 没有记录 scene id 1 的 SceneView 内容区矩形";
			return false;
		}
		cacore::Rect<float> windowA{};
		cacore::Rect<float> windowB{};
		if (!ctx.pIMGUIContext->GetWindowRect("SceneView", &windowA))
		{
			*error = "SceneView 窗口没有被提交";
			return false;
		}
		if (!ctx.pIMGUIContext->GetWindowRect("SceneView2", &windowB))
		{
			*error = "SceneView2 窗口没有被提交";
			return false;
		}
		out->dockedA = ctx.pIMGUIContext->IsWindowDocked("SceneView");
		out->dockedB = ctx.pIMGUIContext->IsWindowDocked("SceneView2");

		// ---- 采样图之前：两张场景 RT 读回（各自中心像素 + FNV-1a 哈希）----
		std::vector<unsigned char> tableStorage;
		auto* textureTable = FetchReverseTable<graphics_backend__CRenderBackendApi_v2>(
			setup.host, kBindingInterfaceIdgraphics_backend__CRenderBackend, tableStorage);
		if (textureTable == nullptr)
		{
			*error = "取不到 CRenderBackend 反向函数表（读回 RT 用）";
			return false;
		}
		out->handleA = readU64("rt_handle0");
		out->handleB = readU64("rt_handle1");
		if (out->handleA == 0 || out->handleB == 0)
		{
			*error = "rt_handle0/rt_handle1 为 0（C# 没写句柄？）；probe_error=" + ReadProbeValue(readings, "probe_error");
			return false;
		}
		auto readTexture = [&ctx, textureTable](uint64_t handle, uint32_t expectedWidth, uint32_t expectedHeight,
		                                        std::array<uint8_t, 4>* center, uint64_t* hash,
		                                        std::string* why) -> bool {
			void* const raw = textureTable->ResolveHandle(nullptr, handle);
			if (raw == nullptr)
			{
				*why = "ResolveHandle 返回空（句柄失效/类型不符）";
				return false;
			}
			castl::shared_ptr<GPUTexture> const texture(static_cast<GPUTexture*>(raw), [](GPUTexture*) {});
			GPUTextureDescriptor const& descriptor = texture->GetDescriptor();
			if (descriptor.width != expectedWidth || descriptor.height != expectedHeight)
			{
				*why = "解析出的纹理是 " + std::to_string(descriptor.width) + "x" +
					std::to_string(descriptor.height) + "，C# 读数是 " + std::to_string(expectedWidth) + "x" +
					std::to_string(expectedHeight) + "（句柄指向了别的对象？）";
				return false;
			}
			bool ok = false;
			std::vector<uint8_t> const pixels =
				ReadbackRGBA(ctx, ImageHandle(texture), descriptor.width, descriptor.height, &ok);
			if (!ok)
			{
				*why = "Readback 没有返回 token（descriptor " + std::to_string(descriptor.width) + "x" +
					std::to_string(descriptor.height) + "、format " +
					std::to_string(static_cast<int>(descriptor.format)) + "、mip " +
					std::to_string(descriptor.mipLevels) + "、layers " + std::to_string(descriptor.layers) + "）";
				return false;
			}
			*center = CenterPixelRGBA(pixels, descriptor.width, descriptor.height);
			*hash = Fnv1aBytes(pixels);
			return true;
		};
		CA_LOG("TestImGuiDockingSceneView 5.2 读回时序：帧 {}，采样图执行前读回 rtA 句柄 {}（{}x{}）、rtB 句柄 {}（{}x{}）",
		       out->frameA, out->handleA, out->rtWidthA, out->rtHeightA, out->handleB, out->rtWidthB, out->rtHeightB);
		if (!readTexture(out->handleA, static_cast<uint32_t>(out->rtWidthA), static_cast<uint32_t>(out->rtHeightA),
		                 &out->rtCenterA, &out->hashA, error))
		{
			*error = "读回 SceneView 的外部纹理失败（句柄 " + std::to_string(out->handleA) + "）：" + *error +
				"；probe_error=" + ReadProbeValue(readings, "probe_error");
			return false;
		}
		if (!readTexture(out->handleB, static_cast<uint32_t>(out->rtWidthB), static_cast<uint32_t>(out->rtHeightB),
		                 &out->rtCenterB, &out->hashB, error))
		{
			*error = "读回 SceneView2 的外部纹理失败（句柄 " + std::to_string(out->handleB) + "）：" + *error +
				"；probe_error=" + ReadProbeValue(readings, "probe_error");
			return false;
		}

		// ---- 再执行本帧 ImGui 采样图（两窗各自采样自己的外部纹理），然后读回整帧捕获 ----
		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->PrepareDrawData(graph.get());
		ctx.pIMGUIContext->Draw(graph.get(), captureRT);
		for (auto& surface : ctx.pIMGUIContext->GetWindowHandles())
		{
			graph->Present(ImageHandle(surface));
		}
		if (graph->GetGraphStages().empty() && graph->GetFinalizePass().m_PresentBackBuffers.empty())
		{
			*error = "本帧没有可渲染内容（空图保护触发，捕获 RT 不会被写入）";
			return false;
		}
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);

		uint32_t const width = static_cast<uint32_t>(setup.width);
		uint32_t const height = static_cast<uint32_t>(setup.height);
		bool captureOk = false;
		std::vector<uint8_t> const capturePixels = ReadbackRGBA(ctx, captureRT, width, height, &captureOk);
		if (!captureOk)
		{
			*error = "整帧捕获 RT 读回失败";
			return false;
		}
		out->captureA = SampleRectCenterRGBA(capturePixels, width, height, out->contentA);
		out->captureB = SampleRectCenterRGBA(capturePixels, width, height, out->contentB);
		return true;
	}
}

// ---- 2.1 相位序列：NewFrame → dockspace → OnFrame → Render（红态 = OnFrame 挪位）----
void TestReverseVoidCallback(TestContext& ctx)
{
	DockingEnvGuard guard;
	auto readings = cacore::CascadedTemp::Root() / "reverse_void_callback.txt";
	std::filesystem::remove(readings);
	auto setup = PrepareDockingProbe(ctx, readings, "reverse-void");
	std::vector<unsigned char> storage;
	auto* table = FetchReverseTable<imgui_display__IImGuiUIApi_v2>(
		setup.host, kBindingInterfaceIdimgui_display__IImGuiUI, storage);
	auto secondHandle = std::stoull(ReadProbeValue(readings, "second_ui_handle"));
	auto* second = static_cast<imgui_display::IImGuiUI*>(table->ResolveImpl(secondHandle));
	if (!second || second == setup.ui)
		throw std::runtime_error("Expected a second managed callback instance");

	SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_MODE", "throw-void");
	bool caught = false;
	try { setup.ui->OnFrame(); }
	catch (cascaded_reverse::ReverseBindingError const& error)
	{
		std::string message = error.what();
		caught = error.Code() == 1012 && message.find("OnFrame") != std::string::npos
			&& message.find("reverse-void sentinel") != std::string::npos;
	}
	SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_MODE", "marker");
	if (!caught)
		throw std::runtime_error("Missing 1012/OnFrame/reverse-void sentinel on first call");
	setup.ui->OnFrame();
	second->OnFrame();
	if (ReadProbeValue(readings, "tick") != "2")
		throw std::runtime_error("Expected both managed callbacks to complete after recovery");
	table->ReleaseImpl(secondHandle);
}

void TestImGuiDockingFrame(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};
	DockingEnvGuard envGuard;
	std::filesystem::path const readings = cacore::CascadedTemp::Root() / "cascaded_docking_frame_readings.txt";
	std::filesystem::path const trace = cacore::CascadedTemp::Root() / "cascaded_docking_frame_trace.txt";
	{
		std::error_code ignored;
		std::filesystem::remove(readings, ignored);
		std::filesystem::remove(trace, ignored);
	}
	bool const redMisplace = EnvTextA("CASCADED_IMGUI_DOCKING_PHASE_MISPLACE") == "before-dockspace";
	SetEnvA("CASCADED_IMGUI_DOCKING_TRACE", trace.string());
	DockingProbeSetup setup = PrepareDockingProbe(ctx, readings, "marker");

	auto readCSharpTick = [&readings]() -> long long {
		return std::strtoll(ReadProbeValue(readings, "tick").c_str(), nullptr, 10);
	};
	std::vector<std::string> const expectedGreen{ "newframe", "dockspace", "onframe-begin", "onframe-csharp",
	                                              "onframe-end", "render" };
	std::vector<std::string> const expectedNull{ "newframe", "dockspace", "onframe-begin", "onframe-end", "render" };

	if (redMisplace)
	{
		// 红态（2.1）：OnFrame 被挪到 dockspace 之前。用例必须判红并点名实际序列。
		ctx.pIMGUIContext->SetFrameCallback(setup.ui);
		RunGatedDockingFrame(ctx);
		RunGatedDockingFrame(ctx);
		std::vector<std::string> const phases = PhasesOfCall(ReadDockingTrace(trace), 2);
		if (phases == expectedGreen)
		{
			fail("E_DOCKING_RED_NOT_RED", "红态构造（OnFrame 挪到 dockspace 前）没有改变相位序列：" +
			                                  DescribePhases(phases));
		}
		fail("E_DOCKING_PHASE", "红态：OnFrame 被挪到 dockspace 之前，相位序列判红（实际 " +
		                            DescribePhases(phases) + "）");
	}

	// 绿态：注册回调后跑三帧（call=1..3，C# tick 也是 1..3 —— 共享帧号逐帧一致）。
	ctx.pIMGUIContext->SetFrameCallback(setup.ui);
	for (int frame = 0; frame < 3; ++frame)
	{
		RunGatedDockingFrame(ctx);
	}
	std::vector<DockingTraceEntry> const traceEntries = ReadDockingTrace(trace);
	for (int call = 1; call <= 3; ++call)
	{
		std::vector<std::string> const phases = PhasesOfCall(traceEntries, call);
		if (phases != expectedGreen)
		{
			fail("E_DOCKING_PHASE", "第 " + std::to_string(call) + " 次 OnFrame 的相位序列不对：" +
			                            DescribePhases(phases));
		}
		int csharpTickOfCall = -1;
		for (DockingTraceEntry const& entry : traceEntries)
		{
			if (entry.call == call && entry.phase == "onframe-csharp")
			{
				csharpTickOfCall = entry.tick;
			}
		}
		if (csharpTickOfCall != call)
		{
			fail("E_DOCKING_TICK", "第 " + std::to_string(call) + " 次 OnFrame 的 C# tick 是 " +
			                           std::to_string(csharpTickOfCall) + "，期望 " + std::to_string(call) +
			                           "（共享帧号必须与 C++ 调用序号一致）");
		}
	}
	long long const csharpTicks = readCSharpTick();
	if (csharpTicks != 3)
	{
		fail("E_DOCKING_TICK", "C# OnFrame 计数 " + std::to_string(csharpTicks) + "，期望 3");
	}
	CA_LOG("TestImGuiDockingFrame 相位：门控帧序列 {}（call=1..3 逐次一致、C# tick=call、总计数 {}）",
	       DescribePhases(expectedGreen), csharpTicks);

	// 空态：注销回调后再跑一帧（call=4）—— 不崩、C# 的 OnFrame 不被调，序列里没有 C# 行。
	ctx.pIMGUIContext->SetFrameCallback(nullptr);
	RunGatedDockingFrame(ctx);
	std::vector<std::string> const nullPhases = PhasesOfCall(ReadDockingTrace(trace), 4);
	if (nullPhases != expectedNull)
	{
		fail("E_DOCKING_PHASE_NULL", "空态相位序列不对：" + DescribePhases(nullPhases));
	}
	if (readCSharpTick() != csharpTicks)
	{
		fail("E_DOCKING_NULL_STATE", "未注册回调的空态帧却调了 C# OnFrame");
	}
	CA_LOG("TestImGuiDockingFrame 空态：序列 {}（未注册回调不崩、不调 C#）", DescribePhases(nullPhases));

	// 门控关：回到原 demo 路径，C# 的 OnFrame 不再被调、DrawView 仍记录纹理视图。
	SetEnvA("CASCADED_IMGUI_DOCKING_FRAME", "");
	long long const tickBeforeGateOff = readCSharpTick();
	ctx.pWindowSystem->UpdateSystem();
	ctx.pIMGUIContext->UpdateIMGUI();
	long long const tickAfterGateOff = readCSharpTick();
	if (tickAfterGateOff != tickBeforeGateOff)
	{
		fail("E_DOCKING_GATE", "门控关时仍调了 C# OnFrame（门控默认关不生效）");
	}
	if (ctx.pIMGUIContext->GetTextureViewContexts().empty())
	{
		fail("E_DOCKING_GATE_DEMO", "门控关时 UpdateIMGUI 没有画原 demo（DrawView 没记录纹理视图）");
	}
	CA_LOG("TestImGuiDockingFrame 门控关：C# OnFrame 计数保持 {}、原 demo 纹理视图 {} 条",
	       tickAfterGateOff, ctx.pIMGUIContext->GetTextureViewContexts().size());
	CA_LOG("TestImGuiDockingFrame 通过：空态不崩 / 相位序列 NewFrame→dockspace→OnFrame→Render / 门控关不调 C# 且原 demo 仍在");
}

// ---- 3.1 docking 默认布局：窗矩形落在 C++ 默认节点内（红态 = 不提交 dockspace → 浮动）----
void TestImGuiDockingLayout(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};
	DockingEnvGuard envGuard;
	std::filesystem::path const readings = cacore::CascadedTemp::Root() / "cascaded_docking_layout_readings.txt";
	{
		std::error_code ignored;
		std::filesystem::remove(readings, ignored);
	}
	bool const redNoDock = EnvFlagA("CASCADED_IMGUI_DOCKING_NODOCKSPACE");
	DockingProbeSetup setup = PrepareDockingProbe(ctx, readings, "windows");
	ctx.pIMGUIContext->SetFrameCallback(setup.ui);

	if (redNoDock)
	{
		RunGatedDockingFrame(ctx);
		RunGatedDockingFrame(ctx);
		cacore::Rect<float> nodeRect{};
		bool const hasNode = ctx.pIMGUIContext->GetDockNodeRect(&nodeRect);
		cacore::Rect<float> sceneRect{};
		bool const hasScene = ctx.pIMGUIContext->GetWindowRect("SceneView", &sceneRect);
		if (hasNode)
		{
			fail("E_DOCK_RED_NOT_RED", "红态（跳过 dockspace 提交）仍取到了节点矩形");
		}
		if (!hasScene)
		{
			fail("E_DOCK_NO_WINDOW", "红态下 SceneView 窗口没有被提交（C# 画窗没生效？）");
		}
		fail("E_DOCK_FLOAT", "红态：没有 dockspace 时 SceneView 窗矩形浮动（rect=" +
		                         std::to_string(sceneRect.x) + "," + std::to_string(sceneRect.y) + " " +
		                         std::to_string(sceneRect.width) + "x" + std::to_string(sceneRect.height) +
		                         "，docked=" + std::to_string(ctx.pIMGUIContext->IsWindowDocked("SceneView") ? 1 : 0) +
		                         "，节点=无）");
	}

	// 绿态：第 1 帧建布局并画窗，之后读稳定后的矩形（多跑一帧给新 dock 窗的隐藏/排版落定）。
	RunGatedDockingFrame(ctx);
	RunGatedDockingFrame(ctx);
	RunGatedDockingFrame(ctx);
	cacore::Rect<float> centerRect{};
	if (!ctx.pIMGUIContext->GetDockNodeRect(&centerRect))
	{
		fail("E_DOCK_NODE", "门控帧没有提交 dockspace 中央节点（SubmitDockingFrame 没跑？）");
	}
	cacore::Rect<float> rootRect{};
	if (!ctx.pIMGUIContext->GetDockSpaceRootRect(&rootRect))
	{
		fail("E_DOCK_ROOT", "门控帧没有提交 dockspace 根节点");
	}
	auto inside = [](cacore::Rect<float> const& outer, cacore::Rect<float> const& inner, float tolerance) {
		return inner.x >= outer.x - tolerance && inner.y >= outer.y - tolerance &&
		       inner.x + inner.width <= outer.x + outer.width + tolerance &&
		       inner.y + inner.height <= outer.y + outer.height + tolerance;
	};
	// 四个窗各自落在 C++ 默认布局里（editor-unity-layout 后的 Unity 风格）：全部 dock 进 dockspace 根区域，
	// SceneView 独占中央节点，Hierarchy 通高左栏、Inspector 通高右栏（左右栏等宽），Console 在中央下方。
	char const* const windows[] = { "SceneView", "Hierarchy", "Inspector", "Console" };
	cacore::Rect<float> windowRects[4]{};
	for (int index = 0; index < 4; ++index)
	{
		char const* name = windows[index];
		cacore::Rect<float>& rect = windowRects[index];
		if (!ctx.pIMGUIContext->GetWindowRect(name, &rect))
		{
			fail("E_DOCK_WINDOW", std::string("窗口没被提交：") + name);
		}
		if (!ctx.pIMGUIContext->IsWindowDocked(name))
		{
			fail("E_DOCK_NOT_DOCKED", std::string("窗口没有 dock 进节点：") + name);
		}
		if (!inside(rootRect, rect, 4.0f))
		{
			fail("E_DOCK_RECT", std::string("窗口矩形不在 dockspace 根区域内：") + name + " rect=(" +
			                        std::to_string(rect.x) + "," + std::to_string(rect.y) + " " +
			                        std::to_string(rect.width) + "x" + std::to_string(rect.height) + ") root=(" +
			                        std::to_string(rootRect.x) + "," + std::to_string(rootRect.y) + " " +
			                        std::to_string(rootRect.width) + "x" + std::to_string(rootRect.height) + ")");
		}
	}
	cacore::Rect<float> const& sceneRect = windowRects[0];
	cacore::Rect<float> const& hierarchyRect = windowRects[1];
	cacore::Rect<float> const& inspectorRect = windowRects[2];
	cacore::Rect<float> const& consoleRect = windowRects[3];
	// SceneView 独占中央节点（留 8px 给节点边框 / 分隔条取整）。
	if (sceneRect.width < centerRect.width - 8.0f || sceneRect.height < centerRect.height - 8.0f ||
	    sceneRect.x < centerRect.x - 8.0f || sceneRect.y < centerRect.y - 8.0f)
	{
		fail("E_DOCK_CENTER", "SceneView 没有占满中央节点：rect=(" + std::to_string(sceneRect.x) + "," +
		                          std::to_string(sceneRect.y) + " " + std::to_string(sceneRect.width) + "x" +
		                          std::to_string(sceneRect.height) + ") center=(" + std::to_string(centerRect.x) + "," +
		                          std::to_string(centerRect.y) + " " + std::to_string(centerRect.width) + "x" +
		                          std::to_string(centerRect.height) + ")");
	}
	float const windowWidth = static_cast<float>(setup.width);
	if (centerRect.x < windowWidth * 0.20f)
	{
		fail("E_DOCK_SPLIT", "中央节点起点 " + std::to_string(centerRect.x) + " 太靠左（左侧 25% 分栏没生效？）");
	}
	if (hierarchyRect.x + hierarchyRect.width > sceneRect.x + 4.0f)
	{
		fail("E_DOCK_ORDER", "Hierarchy 没有在 SceneView 左侧（Hierarchy 右沿 " +
		                         std::to_string(hierarchyRect.x + hierarchyRect.width) + "、SceneView 左沿 " +
		                         std::to_string(sceneRect.x) + "）");
	}
	// editor-unity-layout design D1：Inspector 在 SceneView 右侧的**右栏**（不是与 Hierarchy 同节点的页签），
	// 左右栏等宽 ±1px、且两栏都是通高（y/height 相同）。
	if (inspectorRect.x < sceneRect.x + sceneRect.width - 4.0f)
	{
		fail("E_DOCK_TABS", "Inspector 不在 SceneView 右侧的右栏（Inspector 左沿 " +
		                         std::to_string(inspectorRect.x) + "、SceneView 右沿 " +
		                         std::to_string(sceneRect.x + sceneRect.width) + "）");
	}
	if (std::abs(inspectorRect.width - hierarchyRect.width) > 1.0f)
	{
		fail("E_DOCK_SPLIT_SYMMETRY", "左右栏宽不相等（期望 ±1px）：Hierarchy " +
		                                   std::to_string(hierarchyRect.width) + "、Inspector " +
		                                   std::to_string(inspectorRect.width));
	}
	if (std::abs(inspectorRect.y - hierarchyRect.y) > 2.0f ||
	    std::abs(inspectorRect.height - hierarchyRect.height) > 2.0f)
	{
		fail("E_DOCK_RIGHT_FULL_HEIGHT", "Inspector 不是通高右栏：Hierarchy rect=(" +
		                                        std::to_string(hierarchyRect.y) + " h" +
		                                        std::to_string(hierarchyRect.height) + ")、Inspector rect=(" +
		                                        std::to_string(inspectorRect.y) + " h" +
		                                        std::to_string(inspectorRect.height) + ")");
	}
	if (consoleRect.y < sceneRect.y + sceneRect.height - 4.0f)
	{
		fail("E_DOCK_CONSOLE", "Console 没有在 SceneView 下方（Console 上沿 " + std::to_string(consoleRect.y) +
		                           "、SceneView 下沿 " + std::to_string(sceneRect.y + sceneRect.height) + "）");
	}
	CA_LOG("TestImGuiDockingLayout 通过：dockspace ({:.0f},{:.0f} {:.0f}x{:.0f})、中央节点 ({:.0f},{:.0f} {:.0f}x{:.0f})、"
	       "SceneView ({:.0f},{:.0f} {:.0f}x{:.0f})、Hierarchy 左栏 ({:.0f},{:.0f} {:.0f}x{:.0f})、Inspector 右栏 "
	       "({:.0f},{:.0f} {:.0f}x{:.0f})、Console ({:.0f},{:.0f} {:.0f}x{:.0f})、四窗 docked=1；"
	       "默认布局左 25% / 中 SceneView / 右 Inspector / 下 Console（Unity 风格）",
	       rootRect.x, rootRect.y, rootRect.width, rootRect.height, centerRect.x, centerRect.y, centerRect.width,
	       centerRect.height, sceneRect.x, sceneRect.y, sceneRect.width, sceneRect.height, hierarchyRect.x,
	       hierarchyRect.y, hierarchyRect.width, hierarchyRect.height, inspectorRect.x, inspectorRect.y,
	       inspectorRect.width, inspectorRect.height, consoleRect.x, consoleRect.y, consoleRect.width,
	       consoleRect.height);
}

// ---- 1.1 spike：C# 外部 GPUTexture 跨图排序（现有绑定；红态 = 未渲 / 后渲）----
void TestImGuiSceneViewSpike(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};
	DockingEnvGuard envGuard;
	auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (pScriptHost == nullptr || !pScriptHost->IsAvailable())
	{
		fail("E_SPIKE_HOST", "IScriptHost 取不到或托管侧不可用");
	}
	if (ctx.pIMGUIContext == nullptr)
	{
		fail("E_SPIKE_CONTEXT", "IMGUIContext 取不到");
	}
	std::filesystem::path const readings = cacore::CascadedTemp::Root() / "cascaded_scene_spike_readings.txt";
	{
		std::error_code ignored;
		std::filesystem::remove(readings, ignored);
	}
	SetEnvA("CASCADED_IMGUI_SCENE_SPIKE", readings.string());
	SetEnvA("CASCADED_IMGUI_SCENE_SPIKE_PHASE", "green");
	auto newWindow = ctx.pWindowSystem->NewWindow(720, 480, "ImGui Scene Spike Test");
	auto window = newWindow.lock();
	if (!window)
	{
		fail("E_SPIKE_WINDOW", "NewWindow 返回空弱引用");
	}
	pScriptHost->SetInterfaceInstance(1, kWindowInstanceName, window.get());
	pScriptHost->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
	{
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto initializeGraph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->Initialize(ctx.editorConfigPath, window, initializeGraph.get(), ctx.PrepareUiShader());
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), initializeGraph);
	}
	int width = 0;
	int height = 0;
	window->GetWindowSize(width, height);
	{
		std::error_code ignored;
		std::filesystem::remove("imgui.ini", ignored);
	}
	ImGui::GetIO().IniFilename = nullptr;

	// C# 建的外部纹理是后端 `CreateGPUTexture` 的返回值 —— 句柄登记在**后端接口**的句柄表里，
	// 用后端的表解析（EXE 自己那份句柄表是另一份）。
	std::vector<unsigned char> textureTableStorage;
	auto* textureTable = FetchReverseTable<graphics_backend__CRenderBackendApi_v2>(
		pScriptHost, kBindingInterfaceIdgraphics_backend__CRenderBackend, textureTableStorage);
	if (textureTable == nullptr)
	{
		fail("E_SPIKE_TEXTURE_TABLE", "取不到 CRenderBackend 函数表（后端未登记？）");
	}
	auto resolveTexture = [&](char const* what) -> castl::shared_ptr<GPUTexture> {
		uint64_t const handle = std::strtoull(ReadProbeValue(readings, "rt_handle").c_str(), nullptr, 10);
		if (handle == 0)
		{
			fail("E_SPIKE_RT_HANDLE", std::string(what) + "：C# 没有给纹理句柄（rt_handle=0；probe_error=" +
			                              ReadProbeValue(readings, "probe_error") + "）");
		}
		void* const raw = textureTable->ResolveHandle(nullptr, handle);
		if (raw == nullptr)
		{
			fail("E_SPIKE_RESOLVE", std::string(what) + "：ResolveHandle(句柄 " + std::to_string(handle) +
			                              ") 返回空");
		}
		// 非拥有 shared_ptr：对象由 C# 表面 / 句柄表的强引用保活，这里只借指针给 ImGui pass 采样。
		return castl::shared_ptr<GPUTexture>(static_cast<GPUTexture*>(raw), [](GPUTexture*) {});
	};
	ImageHandle const captureRT = CreateCaptureRT(ctx, static_cast<uint32_t>(width), static_cast<uint32_t>(height));

	struct SpikeFrameReading
	{
		std::array<uint8_t, 4> capture{ 0, 0, 0, 0 };
		std::array<uint8_t, 4> scene{ 0, 0, 0, 0 };
		uint64_t sceneHash = 0;
		uint32_t sceneWidth = 0;
		uint32_t sceneHeight = 0;
		long long renderedFrame = 0;
		long long textureFrame = 0;
		long long scenePasses = 0;
	};

	auto runFrame = [&](bool tickBeforeSample, bool tickAfterGraph, bool readSceneTexture = true)
		-> SpikeFrameReading {
		ctx.pWindowSystem->UpdateSystem();
		ctx.pIMGUIContext->BeginFrameForTest(width, height);
		if (tickBeforeSample)
		{
			pScriptHost->Tick(0.016);
		}
		castl::shared_ptr<GPUTexture> const texture = resolveTexture("spike 帧");
		SpikeFrameReading reading;
		bool ok = false;
		GPUTextureDescriptor const& sceneDescriptor = texture->GetDescriptor();
		reading.sceneWidth = sceneDescriptor.width;
		reading.sceneHeight = sceneDescriptor.height;
		if (readSceneTexture)
		{
			// 场景纹理读回必须紧跟在 C# 渲染图之后、ImGui 采样图之前（S7 Vulkan 验证修复）：
			// 外部 eRT 纹理的 `Readback` 按"eRT → COLOR_ATTACHMENT_OPTIMAL"假定旧布局并把纹理复位回 RT
			// （RenderBackend_Vulkan.cpp 的 Readback 注释），它不知道图执行器把这张纹理记成了 sampled。
			// 若放在 ImGui 采样图之后读，实际布局是 SHADER_READ_ONLY、读回屏障却以 RT 为旧布局，验证层报
			// layout 不符（VUID-vkCmdDraw-None-09600 系列，S7 实测 20 处）。放在采样图之前读，实际布局就是
			// C# 渲染图留下的 RT，与读回的假定一致；复位也回 RT，随后 ImGui 采样图按缓存状态 RT 发过渡。
			// `late` 的"采样前不渲"帧例外：那一帧纹理上一手是**采样**（上一帧 ImGui 图），读回假定 RT 会
			// 冲突，所以该帧不读场景纹理（判据只用捕获中心与补渲读数）。
			std::vector<uint8_t> const scenePixels = ReadbackRGBA(ctx, ImageHandle(texture), sceneDescriptor.width,
			                                                      sceneDescriptor.height, &ok);
			if (!ok)
			{
				fail("E_SPIKE_READBACK", "C# 场景纹理读回失败（没有 ReadbackToken）");
			}
			reading.scene = CenterPixelRGBA(scenePixels, sceneDescriptor.width, sceneDescriptor.height);
			reading.sceneHash = Fnv1aBytes(scenePixels);
		}
		ctx.pIMGUIContext->DrawExternalTextureForSpike(texture, 0, "SceneSpike");
		ctx.pIMGUIContext->EndFrameForTest();
		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->PrepareDrawData(graph.get());
		ctx.pIMGUIContext->Draw(graph.get(), captureRT);
		for (auto& surface : ctx.pIMGUIContext->GetWindowHandles())
		{
			graph->Present(ImageHandle(surface));
		}
		if (!graph->GetGraphStages().empty() || !graph->GetFinalizePass().m_PresentBackBuffers.empty())
		{
			ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);
		}
		std::vector<uint8_t> const capturePixels = ReadbackRGBA(ctx, captureRT, static_cast<uint32_t>(width),
		                                                        static_cast<uint32_t>(height), &ok);
		if (!ok)
		{
			fail("E_SPIKE_READBACK", "捕获 RT 读回失败（没有 ReadbackToken）");
		}
		reading.capture = CenterPixelRGBA(capturePixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
		reading.renderedFrame = std::strtoll(ReadProbeValue(readings, "rendered_frame").c_str(), nullptr, 10);
		reading.textureFrame = std::strtoll(ReadProbeValue(readings, "texture_frame").c_str(), nullptr, 10);
		reading.scenePasses = std::strtoll(ReadProbeValue(readings, "scene_passes").c_str(), nullptr, 10);
		if (tickAfterGraph)
		{
			// 红态②的补渲：图已执行、采样已完成，之后才把当帧颜色写进纹理。
			SetEnvA("CASCADED_IMGUI_SCENE_SPIKE_RENDER_NOW", "1");
			pScriptHost->Tick(0.016);
			SetEnvA("CASCADED_IMGUI_SCENE_SPIKE_RENDER_NOW", "");
		}
		return reading;
	};

	// ---- 绿态：三帧，当帧颜色必须同时出现在 C# 场景纹理与 ImGui 捕获的中心 ----
	for (int frame = 1; frame <= 3; ++frame)
	{
		SpikeFrameReading const reading = runFrame(true, false);
		DockingRGB const expected = HardcodedSceneColor(frame);
		if (reading.renderedFrame != frame)
		{
			fail("E_SPIKE_FRAME", "第 " + std::to_string(frame) + " 帧的 C# 渲染帧号是 " +
			                          std::to_string(reading.renderedFrame) + "（期望 " + std::to_string(frame) + "）");
		}
		if (reading.scenePasses != 1)
		{
			fail("E_SPIKE_PASSES", "第 " + std::to_string(frame) + " 帧的场景 pass 数是 " +
			                           std::to_string(reading.scenePasses) + "，期望 1");
		}
		if (!SameRGBA(reading.scene, expected, 255))
		{
			fail("E_SPIKE_SCENE_PIXEL", "第 " + std::to_string(frame) + " 帧场景纹理中心 " +
			                                DescribeRGBA(reading.scene) + "，期望 (" + std::to_string(expected.r) +
			                                "," + std::to_string(expected.g) + "," + std::to_string(expected.b) + ",255)");
		}
		if (!SameRGBA(reading.capture, expected, 255))
		{
			fail("E_SPIKE_CAPTURE_PIXEL", "第 " + std::to_string(frame) + " 帧 ImGui 捕获中心 " +
			                                  DescribeRGBA(reading.capture) + "，期望当帧颜色 (" +
			                                  std::to_string(expected.r) + "," + std::to_string(expected.g) + "," +
			                                  std::to_string(expected.b) + ",255)");
		}
		CA_LOG("TestImGuiSceneViewSpike 绿态帧 {}：场景中心 {}、捕获中心 {}、RT 哈希 {:016X}、pass={}", frame,
		       DescribeRGBA(reading.scene), DescribeRGBA(reading.capture), reading.sceneHash, reading.scenePasses);
	}

	// ---- 红态①：C# 从不渲场景（全零纹理）⇒ 中心零、RT 哈希是零哈希 ----
	SetEnvA("CASCADED_IMGUI_SCENE_SPIKE_PHASE", "norender");
	{
		SpikeFrameReading const reading = runFrame(true, false);
		if (reading.renderedFrame != 0 || reading.scenePasses != 0)
		{
			fail("E_SPIKE_RED1", "未渲红态不该有场景帧 / pass（rendered_frame=" +
			                         std::to_string(reading.renderedFrame) + "、passes=" +
			                         std::to_string(reading.scenePasses) + "）");
		}
		// 场景 RT 中心必须是零；捕获中心是 ImGui 的窗背景（全零纹理 alpha=0，全透明不覆盖背景），
		// 所以捕获侧只判"不是绿态当帧色"（S5 实测窗背景 14,14,14,0 —— 与当帧色 77,113,151 明确不同）。
		if (!SameRGBA(reading.scene, { 0, 0, 0 }, 0))
		{
			fail("E_SPIKE_RED1_ZERO", "未渲红态的场景 RT 中心不是零：" + DescribeRGBA(reading.scene));
		}
		DockingRGB const lastGreenColor = HardcodedSceneColor(3);
		if (SameRGBA(reading.capture, lastGreenColor, 255))
		{
			fail("E_SPIKE_RED1_CAPTURE", "未渲红态的捕获中心等于绿态当帧色（" + DescribeRGBA(reading.capture) +
			                                 "）—— 场景没渲却看到了场景色");
		}
		std::vector<uint8_t> const zeroBytes(static_cast<std::size_t>(reading.sceneWidth) * reading.sceneHeight * 4u,
		                                     0u);
		uint64_t const zeroHash = Fnv1aBytes(zeroBytes);
		if (reading.sceneHash != zeroHash)
		{
			fail("E_SPIKE_RED1_HASH", "未渲红态的 RT 哈希不是零哈希（实际 " + std::to_string(reading.sceneHash) +
			                              "，期望 " + std::to_string(zeroHash) + "）");
		}
		CA_LOG("TestImGuiSceneViewSpike 红态①（未渲）：场景中心 {}、捕获中心 {}、RT 哈希 {:016X}（零哈希 {:016X}）",
		       DescribeRGBA(reading.scene), DescribeRGBA(reading.capture), reading.sceneHash, zeroHash);
	}

	// ---- 红态②：C# 在采样之后才渲 ⇒ 采样到上一帧颜色（旧帧 ≠ 当帧） ----
	SetEnvA("CASCADED_IMGUI_SCENE_SPIKE_PHASE", "green");
	{
		// 先把纹理写成已知的绿态第 3 帧颜色（上一轮最后一帧就是 3；这里再跑一帧确保纹理里有确定颜色）。
		SpikeFrameReading const warmup = runFrame(true, false);
		DockingRGB const oldColor = HardcodedSceneColor(static_cast<int>(warmup.renderedFrame));
		SetEnvA("CASCADED_IMGUI_SCENE_SPIKE_PHASE", "late");
		SpikeFrameReading const late = runFrame(true, true, false);
		if (late.renderedFrame != 0)
		{
			fail("E_SPIKE_RED2", "后渲红态的采样帧不该有当帧渲染（rendered_frame=" +
			                         std::to_string(late.renderedFrame) + "）");
		}
		if (!SameRGBA(late.capture, oldColor, 255))
		{
			fail("E_SPIKE_RED2_OLD", "后渲红态的捕获中心 " + DescribeRGBA(late.capture) + "，期望旧帧颜色 (" +
			                             std::to_string(oldColor.r) + "," + std::to_string(oldColor.g) + "," +
			                             std::to_string(oldColor.b) + ",255)");
		}
		long long const renderedNow = std::strtoll(ReadProbeValue(readings, "rendered_frame").c_str(), nullptr, 10);
		DockingRGB const newColor = HardcodedSceneColor(static_cast<int>(renderedNow));
		if (renderedNow == 0)
		{
			fail("E_SPIKE_RED2_RENDER", "后渲红态的补渲没有执行（rendered_frame 仍为 0）");
		}
		if (newColor.r == oldColor.r && newColor.g == oldColor.g && newColor.b == oldColor.b)
		{
			fail("E_SPIKE_RED2_SAME", "当帧颜色与旧帧相同，红态无法区分（帧号 " +
			                              std::to_string(renderedNow) + "）");
		}
		// 补渲真的落进纹理：再采样一帧（仍处 late、不补渲）应看到新颜色。
		SpikeFrameReading const confirm = runFrame(true, false);
		if (!SameRGBA(confirm.capture, newColor, 255))
		{
			fail("E_SPIKE_RED2_CONFIRM", "补渲后的下一帧捕获中心 " + DescribeRGBA(confirm.capture) +
			                                 "，期望新颜色 (" + std::to_string(newColor.r) + "," +
			                                 std::to_string(newColor.g) + "," + std::to_string(newColor.b) + ",255)");
		}
		CA_LOG("TestImGuiSceneViewSpike 红态②（后渲）：采样到旧帧 {}（第 {} 帧），补渲当帧 ({},{},{})（第 {} 帧）；"
		       "下一帧采样到 {}",
		       DescribeRGBA(late.capture), warmup.renderedFrame, static_cast<int>(newColor.r),
		       static_cast<int>(newColor.g), static_cast<int>(newColor.b), renderedNow,
		       DescribeRGBA(confirm.capture));
	}
	CA_LOG("TestImGuiSceneViewSpike 通过：绿态当帧像素正确、未渲红态中心零/RT 零哈希、后渲红态采样旧帧且补渲下一帧可见");
}

// ---- 4.1 / 5.1：SceneView 显示侧 + 可测 demo（三红态互异）----
void TestImGuiDockingSceneView(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};
	DockingEnvGuard envGuard;
	std::filesystem::path const readings =
		cacore::CascadedTemp::Root() / "cascaded_docking_sceneview_readings.txt";
	{
		std::error_code ignored;
		std::filesystem::remove(readings, ignored);
	}
	std::string const red = EnvTextA("CASCADED_IMGUI_DOCKING_RED");
	// 5.2 红态跑法：`CASCADED_IMGUI_DOCKING_RED=shared-rt` → C# 用 two-scenes-shared 模式，
	// 第二个 SceneView 故意传第一张纹理（两窗共用一张 RT），用例必须判红（E_SCENEVIEW2_SHARED）。
	bool const redSharedRT = red == "shared-rt";
	DockingProbeSetup setup = PrepareDockingProbe(ctx, readings, redSharedRT ? "two-scenes-shared" : "scene");
	ctx.pIMGUIContext->SetFrameCallback(setup.ui);
	// 交互模式（任务 6.2 / 5.2 的截图入口）：不带 --headless 时保持窗口可见、持续渲染，
	// 关窗即退出；所有断言仍只在 --headless 的确定性帧序里跑。
	// `CASCADED_IMGUI_TWO_SCENES=1` 时交互模式画双 SceneView（两颗纯色窗 + 其余三个面板），
	// 否则保持 6.2 的单 SceneView showcase 布局不变。
	if (ctx.headlessFrames == 0)
	{
		bool const twoScenes = EnvFlagA("CASCADED_IMGUI_TWO_SCENES");
		CA_LOG("TestImGuiDockingSceneView：交互模式（未带 --headless）—— 持续渲染 {} 供截图，关窗即退出",
		       twoScenes ? "双 SceneView（two-scenes-windows）" : "docked SceneView");
		// 截图模式额外画其余三个面板，让默认 docking 布局整屏可见（模式见 DockingFrameProbe）。
		SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_MODE", twoScenes ? "two-scenes-windows" : "scene_windows");
		while (!setup.window->WindowShouldClose())
		{
			RunGatedDockingFrame(ctx);
			std::this_thread::sleep_for(std::chrono::milliseconds(16));
		}
		ctx.pGPUBackend->WaitIdle();
		return;
	}
	if (redSharedRT)
	{
		// 5.2 红态：两窗共用一张 RT。两窗中心必须同色、两份句柄/哈希必须相同 —— 检出即判红，
		// 证明"共用一张 RT 则同色判红"这条判据真的能失败（不是恒绿）。
		for (int warmup = 0; warmup < 5; ++warmup)
		{
			RunGatedDockingFrame(ctx);
		}
		ImageHandle const captureRT = CreateCaptureRT(ctx, static_cast<uint32_t>(setup.width),
		                                              static_cast<uint32_t>(setup.height));
		TwoSceneFrameSample sample;
		std::string sampleError;
		bool sampled = false;
		for (int attempt = 0; attempt < 3 && !sampled; ++attempt)
		{
			sampleError.clear();
			sampled = SampleTwoSceneFrame(ctx, setup, readings, captureRT, &sample, &sampleError);
			if (!sampled)
			{
				// 采样帧偶发落在 C# 侧重建/排版过渡帧时重试；最终仍失败才判红（重试记录进日志，不静默）。
				CA_LOG("TestImGuiDockingSceneView 5.2 红态采样第 {} 次失败，重试：{}", attempt + 1, sampleError);
				RunGatedDockingFrame(ctx);
			}
		}
		if (!sampled)
		{
			fail("E_SCENEVIEW2_SAMPLE", "红态双 SceneView 采样失败：" + sampleError);
		}
		bool const sameHandle = sample.handleA != 0 && sample.handleA == sample.handleB;
		bool const sameCapture = SamePixel(sample.captureA, sample.captureB);
		bool const sameRtCenter = SamePixel(sample.rtCenterA, sample.rtCenterB);
		if (!sample.dockedA || !sample.dockedB)
		{
			fail("E_SCENEVIEW2_RED_NOT_RED", "红态下两窗没有都 dock（docked=" +
				std::to_string(sample.dockedA ? 1 : 0) + "/" + std::to_string(sample.dockedB ? 1 : 0) +
				"），红态构造不成立");
		}
		if (!sameHandle || !sameCapture || !sameRtCenter)
		{
			fail("E_SCENEVIEW2_RED_NOT_RED", "共用一张 RT 的构造没有让两窗同色（handle " +
				std::to_string(sample.handleA) + " / " + std::to_string(sample.handleB) + "、捕获中心 " +
				DescribeRGBA(sample.captureA) + " / " + DescribeRGBA(sample.captureB) + "、RT 中心 " +
				DescribeRGBA(sample.rtCenterA) + " / " + DescribeRGBA(sample.rtCenterB) + "）");
		}
		fail("E_SCENEVIEW2_SHARED", "红态：两个 SceneView 共用同一张外部纹理（句柄 " +
			std::to_string(sample.handleA) + "），两窗捕获中心同为 " + DescribeRGBA(sample.captureA) +
			"、RT 哈希同为 " + std::to_string(sample.hashA) + " —— 判红");
	}
	if (!red.empty())
	{
		// 5.1 的三红态由用例自己在同一进程里依次构造（模式切换），这个变量只作显式说明用。
		CA_LOG("TestImGuiDockingSceneView：红态集合由用例内部构造（环境里的 CASCADED_IMGUI_DOCKING_RED={} 仅记录）",
		       red);
	}

	auto readCSharpRect = [&readings]() -> std::array<float, 4> {
		std::array<float, 4> rect{ 0.0f, 0.0f, 0.0f, 0.0f };
		std::string const text = ReadProbeValue(readings, "rect");
		std::sscanf(text.c_str(), "%f,%f,%f,%f", &rect[0], &rect[1], &rect[2], &rect[3]);
		return rect;
	};
	auto readU64 = [&readings](char const* key) -> uint64_t {
		return std::strtoull(ReadProbeValue(readings, key).c_str(), nullptr, 10);
	};
	auto readInt = [&readings](char const* key) -> long long {
		return std::strtoll(ReadProbeValue(readings, key).c_str(), nullptr, 10);
	};
	auto readSceneColor = [&readings]() -> std::array<uint8_t, 4> {
		std::array<uint8_t, 4> rgba{ 0, 0, 0, 0 };
		unsigned red = 0;
		unsigned green = 0;
		unsigned blue = 0;
		unsigned alpha = 0;
		std::string const text = ReadProbeValue(readings, "rendered_rgba");
		std::sscanf(text.c_str(), "%u,%u,%u,%u", &red, &green, &blue, &alpha);
		rgba = { static_cast<uint8_t>(red), static_cast<uint8_t>(green), static_cast<uint8_t>(blue),
		         static_cast<uint8_t>(alpha) };
		return rgba;
	};

	// ---- 绿态：预热 3 帧（新 dock 窗首帧可能隐藏、C# 首帧按 128 建 RT）→ 再判 3 帧 ----
	std::array<uint8_t, 4> greenPixel{ 0, 0, 0, 0 };
	cacore::Rect<float> greenContentRect{};
	int greenFrame = 0;
	for (int warmup = 0; warmup < 3; ++warmup)
	{
		RunGatedDockingFrame(ctx);
	}
	int const baseFrame = static_cast<int>(readInt("rendered_frame"));
	for (int offset = 1; offset <= 3; ++offset)
	{
		int const frame = baseFrame + offset;
		RunGatedDockingFrame(ctx);
		cacore::Rect<float> nodeRect{};
		if (!ctx.pIMGUIContext->GetDockNodeRect(&nodeRect))
		{
			fail("E_SCENEVIEW_NODE", "门控帧没有 dockspace 节点");
		}
		cacore::Rect<float> contentRect{};
		if (!ctx.pIMGUIContext->GetLastSceneViewContentRect(&contentRect))
		{
			fail("E_SCENEVIEW_CONTENT_RECT", "C++ 侧没有记录 SceneView 内容区矩形（SceneView 没被调？）");
		}
		std::array<float, 4> const reported = readCSharpRect();
		if (std::abs(reported[0] - contentRect.x) > 1.0f || std::abs(reported[1] - contentRect.y) > 1.0f ||
		    std::abs(reported[2] - contentRect.width) > 1.0f || std::abs(reported[3] - contentRect.height) > 1.0f)
		{
			fail("E_SCENEVIEW_RECT", "C# 收到的 SceneViewRect (" + std::to_string(reported[0]) + "," +
			                             std::to_string(reported[1]) + " " + std::to_string(reported[2]) + "x" +
			                             std::to_string(reported[3]) + ") 与 C++ 独立 oracle (" +
			                             std::to_string(contentRect.x) + "," + std::to_string(contentRect.y) + " " +
			                             std::to_string(contentRect.width) + "x" +
			                             std::to_string(contentRect.height) + ") 不一致");
		}
		if (contentRect.width <= 0.0f || contentRect.height <= 0.0f)
		{
			fail("E_SCENEVIEW_RECT_EMPTY", "SceneView 内容区宽高不是正数（" + std::to_string(contentRect.width) + "x" +
			                                   std::to_string(contentRect.height) + "）");
		}
		if (readInt("scene_passes") != 1)
		{
			fail("E_SCENEVIEW_PASSES", "场景 pass 数 " + std::to_string(readInt("scene_passes")) + "，期望 1");
		}
		if (readInt("rendered_frame") != frame)
		{
			fail("E_SCENEVIEW_FRAME", "C# 渲染帧号 " + std::to_string(readInt("rendered_frame")) + "，期望 " +
			                              std::to_string(frame));
		}
		// RT 尺寸对齐（design D3）：预热后，每帧的 RT 尺寸都应追上上一帧返回的窗内容区。
		{
			long long const rtWidth = readInt("rt_width");
			long long const rtHeight = readInt("rt_height");
			if (std::abs(rtWidth - static_cast<long long>(contentRect.width)) > 4 ||
			    std::abs(rtHeight - static_cast<long long>(contentRect.height)) > 4)
			{
				fail("E_SCENEVIEW_RT_SIZE", "RT 尺寸没有按返回矩形对齐：RT " + std::to_string(rtWidth) + "x" +
				                                std::to_string(rtHeight) + "、内容区 " +
				                                std::to_string(contentRect.width) + "x" +
				                                std::to_string(contentRect.height));
			}
		}
		CA_LOG("TestImGuiDockingSceneView 绿态帧 {}：内容区 ({:.1f},{:.1f} {:.1f}x{:.1f})、C# 收到 ({:.1f},{:.1f} {:.1f}x{:.1f})、"
		       "pass={}、渲染帧={}、RT={}x{}",
		       frame, contentRect.x, contentRect.y, contentRect.width, contentRect.height, reported[0], reported[1],
		       reported[2], reported[3], readInt("scene_passes"), readInt("rendered_frame"), readInt("rt_width"),
		       readInt("rt_height"));
		greenContentRect = contentRect;
		greenFrame = frame;
	}
	// 绿态捕获中心：把最后一帧图的捕获读出来（沿用例既有的“捕获 RT 读回”路径）。
	// 说明：RunGatedDockingFrame 不传 captureTarget，这里**再跑一帧并带捕获**，颜色取当帧期望。
	{
		ImageHandle const captureRT = CreateCaptureRT(ctx, static_cast<uint32_t>(setup.width),
		                                              static_cast<uint32_t>(setup.height));
		// 单跑一帧带捕获：C# 会在 OnFrame 里渲当帧颜色。
		ctx.pWindowSystem->UpdateSystem();
		ctx.pIMGUIContext->UpdateIMGUI();
		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->PrepareDrawData(graph.get());
		ctx.pIMGUIContext->Draw(graph.get(), captureRT);
		for (auto& surface : ctx.pIMGUIContext->GetWindowHandles())
		{
			graph->Present(ImageHandle(surface));
		}
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);
		bool ok = false;
		std::vector<uint8_t> const pixels = ReadbackRGBA(ctx, captureRT, static_cast<uint32_t>(setup.width),
		                                                 static_cast<uint32_t>(setup.height), &ok);
		if (!ok)
		{
			fail("E_SCENEVIEW_CAPTURE", "捕获 RT 读回失败");
		}
		greenPixel = CenterPixelRGBA(pixels, static_cast<uint32_t>(setup.width), static_cast<uint32_t>(setup.height));
		long long const renderedFrame = readInt("rendered_frame");
		DockingRGB const expected = HardcodedSceneColor(static_cast<int>(renderedFrame));
		if (!SameRGBA(greenPixel, expected, 255))
		{
			fail("E_SCENEVIEW_PIXEL", "绿态 SceneView 中心像素 " + DescribeRGBA(greenPixel) + "，期望当帧颜色 (" +
			                              std::to_string(expected.r) + "," + std::to_string(expected.g) + "," +
			                              std::to_string(expected.b) + ",255)");
		}
		greenFrame = static_cast<int>(renderedFrame);
		CA_LOG("TestImGuiDockingSceneView 绿态捕获：中心 {}（第 {} 帧的当帧颜色）", DescribeRGBA(greenPixel), greenFrame);
	}
	// C# 报告的活窗矩形 = C++ 独立 oracle；且窗口 dock 在节点里。
	{
		cacore::Rect<float> sceneWindowRect{};
		if (!ctx.pIMGUIContext->GetWindowRect("SceneView", &sceneWindowRect) ||
		    !ctx.pIMGUIContext->IsWindowDocked("SceneView"))
		{
			fail("E_SCENEVIEW_DOCK", "SceneView 没有 dock 进默认布局节点");
		}
		(void)sceneWindowRect;
	}

	// ---- 零尺寸显式态（design D5 / 任务 4.1）：内容区 0x0 → 显式跳过 + 日志，MUST NOT 静默绑字体纹理 ----
	{
		int const skipsBefore = ctx.pIMGUIContext->GetZeroSizeSceneViewSkips();
		SetEnvA("CASCADED_IMGUI_DOCKING_ZERO_SIZE", "1");
		ImageHandle const zeroCaptureRT = CreateCaptureRT(ctx, static_cast<uint32_t>(setup.width),
		                                                  static_cast<uint32_t>(setup.height));
		RunGatedDockingFrame(ctx, zeroCaptureRT);
		bool zeroOk = false;
		std::vector<uint8_t> const zeroPixels = ReadbackRGBA(ctx, zeroCaptureRT,
		                                                     static_cast<uint32_t>(setup.width),
		                                                     static_cast<uint32_t>(setup.height), &zeroOk);
		SetEnvA("CASCADED_IMGUI_DOCKING_ZERO_SIZE", "");
		if (!zeroOk)
		{
			fail("E_SCENEVIEW_ZERO_READBACK", "零尺寸帧的捕获读回失败");
		}
		int const skipsAfter = ctx.pIMGUIContext->GetZeroSizeSceneViewSkips();
		if (skipsAfter <= skipsBefore)
		{
			fail("E_SCENEVIEW_ZERO_SKIP", "零尺寸内容区没有产生显式跳过（计数器 " + std::to_string(skipsBefore) +
			                                  " → " + std::to_string(skipsAfter) + "）");
		}
		std::array<uint8_t, 4> const zeroCenter =
			CenterPixelRGBA(zeroPixels, static_cast<uint32_t>(setup.width), static_cast<uint32_t>(setup.height));
		long long const zeroFrame = readInt("rendered_frame");
		DockingRGB const zeroColor = HardcodedSceneColor(static_cast<int>(zeroFrame));
		if (SameRGBA(zeroCenter, zeroColor, 255))
		{
			fail("E_SCENEVIEW_ZERO_DRAWN", "零尺寸内容区仍然画出了当帧场景色（" + DescribeRGBA(zeroCenter) +
			                                   "）—— 显式跳过没生效");
		}
		CA_LOG("TestImGuiDockingSceneView 零尺寸显式态：跳过计数 {} → {}、捕获中心 {}（不是当帧场景色 rgb({},{},{})）",
		       skipsBefore, skipsAfter, DescribeRGBA(zeroCenter), static_cast<int>(zeroColor.r),
		       static_cast<int>(zeroColor.g), static_cast<int>(zeroColor.b));
	}

	// ---- 红态互异（5.1）：未渲 / 后渲 / 无 dockspace，三者读数互不相同且异于绿态 ----
	std::string greenReading = "green(center=" + DescribeRGBA(greenPixel) + ",frame=" + std::to_string(greenFrame) +
	                           ",rect=" + std::to_string(greenContentRect.width) + "x" +
	                           std::to_string(greenContentRect.height) + ",docked=1)";
	std::string red1Reading;
	std::string red2Reading;
	std::string red3Reading;

	// 红态①：mode=norender —— 全零纹理、无场景 pass、中心零、RT 零哈希。
	SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_MODE", "norender");
	RunGatedDockingFrame(ctx);
	ImageHandle const red1CaptureRT = CreateCaptureRT(ctx, static_cast<uint32_t>(setup.width),
	                                                  static_cast<uint32_t>(setup.height));
	RunGatedDockingFrame(ctx, red1CaptureRT);
	{
		bool captureOk = false;
		std::vector<uint8_t> const capturePixels = ReadbackRGBA(ctx, red1CaptureRT,
		                                                        static_cast<uint32_t>(setup.width),
		                                                        static_cast<uint32_t>(setup.height), &captureOk);
		if (!captureOk)
		{
			fail("E_SCENEVIEW_RED1_READBACK", "未渲红态的捕获读回失败");
		}
		std::array<uint8_t, 4> const captureCenter =
			CenterPixelRGBA(capturePixels, static_cast<uint32_t>(setup.width), static_cast<uint32_t>(setup.height));
		std::array<uint8_t, 4> const sceneColor = readSceneColor();
		long long const passes = readInt("scene_passes");
		// 红态① 的 RT 哈希：C# 纹理句柄登记在**后端接口**的句柄表里（CreateGPUTexture 的返回值）。
		std::vector<unsigned char> tableStorage;
		auto* textureTable = FetchReverseTable<graphics_backend__CRenderBackendApi_v2>(
			setup.host, kBindingInterfaceIdgraphics_backend__CRenderBackend, tableStorage);
		uint64_t const rtHandle = readU64("rt_handle");
		uint8_t sceneCenter[4] = { 255, 255, 255, 255 };
		uint64_t sceneHash = 0;
		if (textureTable != nullptr && rtHandle != 0)
		{
			void* const raw = textureTable->ResolveHandle(nullptr, rtHandle);
			if (raw != nullptr)
			{
				castl::shared_ptr<GPUTexture> const texture(static_cast<GPUTexture*>(raw), [](GPUTexture*) {});
				GPUTextureDescriptor const& descriptor = texture->GetDescriptor();
				bool ok = false;
				std::vector<uint8_t> const pixels = ReadbackRGBA(ctx, ImageHandle(texture), descriptor.width,
				                                                 descriptor.height, &ok);
				if (ok)
				{
					std::array<uint8_t, 4> const center = CenterPixelRGBA(pixels, descriptor.width, descriptor.height);
					sceneCenter[0] = center[0];
					sceneCenter[1] = center[1];
					sceneCenter[2] = center[2];
					sceneCenter[3] = center[3];
					sceneHash = Fnv1aBytes(pixels);
				}
			}
		}
		if (passes != 0 || sceneColor[0] != 0 || sceneColor[1] != 0 || sceneColor[2] != 0)
		{
			fail("E_SCENEVIEW_RED1", "未渲红态读数不对（passes=" + std::to_string(passes) + "、rendered_rgba=" +
			                              std::to_string(sceneColor[0]) + "," + std::to_string(sceneColor[1]) + "," +
			                              std::to_string(sceneColor[2]) + "）");
		}
		if (sceneCenter[0] != 0 || sceneCenter[1] != 0 || sceneCenter[2] != 0)
		{
			fail("E_SCENEVIEW_RED1_ZERO", "未渲红态的 RT 中心不是零");
		}
		// 捕获中心 = ImGui 窗背景（全零纹理 alpha=0 不覆盖背景，S5 实测 14,14,14,0）；
		// 只要它与绿态捕获的当帧色不同，就证明 SceneView 里没有场景内容（未被当帧渲染）。
		if (captureCenter[0] == greenPixel[0] && captureCenter[1] == greenPixel[1] &&
		    captureCenter[2] == greenPixel[2])
		{
			fail("E_SCENEVIEW_RED1_PIXEL", "未渲红态的 SceneView 捕获中心等于绿态当帧像素（" +
			                                   DescribeRGBA(captureCenter) + "）—— 场景没渲却看到了场景色");
		}
		red1Reading = "norender(center=" + DescribeRGBA(captureCenter) + ",passes=0,rtHash=" +
		              std::to_string(sceneHash) + ")";
		CA_LOG("TestImGuiDockingSceneView 红态①（未渲）：SceneView 中心 {}、RT 中心 ({},{},{},{}）、pass=0、RT 哈希 {:016X}",
		       DescribeRGBA(captureCenter), static_cast<int>(sceneCenter[0]), static_cast<int>(sceneCenter[1]),
		       static_cast<int>(sceneCenter[2]), static_cast<int>(sceneCenter[3]), sceneHash);
	}

	// 红态②：mode=late —— 采样到上一帧颜色；补渲当帧颜色后，下一帧可见。
	SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_MODE", "scene");
	RunGatedDockingFrame(ctx);  // 再跑一帧 scene，确保纹理里是确定颜色
	long long const oldFrame = readInt("rendered_frame");
	DockingRGB const oldColor = HardcodedSceneColor(static_cast<int>(oldFrame));
	SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_MODE", "late");
	{
		ImageHandle const captureRT = CreateCaptureRT(ctx, static_cast<uint32_t>(setup.width),
		                                              static_cast<uint32_t>(setup.height));
		ctx.pWindowSystem->UpdateSystem();
		ctx.pIMGUIContext->UpdateIMGUI();
		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->PrepareDrawData(graph.get());
		ctx.pIMGUIContext->Draw(graph.get(), captureRT);
		for (auto& surface : ctx.pIMGUIContext->GetWindowHandles())
		{
			graph->Present(ImageHandle(surface));
		}
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);
		bool ok = false;
		std::vector<uint8_t> const pixels = ReadbackRGBA(ctx, captureRT, static_cast<uint32_t>(setup.width),
		                                                 static_cast<uint32_t>(setup.height), &ok);
		if (!ok)
		{
			fail("E_SCENEVIEW_RED2_READBACK", "后渲红态的捕获读回失败");
		}
		std::array<uint8_t, 4> const sampled =
			CenterPixelRGBA(pixels, static_cast<uint32_t>(setup.width), static_cast<uint32_t>(setup.height));
		if (!SameRGBA(sampled, oldColor, 255))
		{
			fail("E_SCENEVIEW_RED2", "后渲红态的中心 " + DescribeRGBA(sampled) + "，期望上一帧颜色 (" +
			                             std::to_string(oldColor.r) + "," + std::to_string(oldColor.g) + "," +
			                             std::to_string(oldColor.b) + ",255)");
		}
		// 图执行完之后补渲当帧颜色。
		SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_RENDER_NOW", "1");
		setup.host->Tick(0.016);
		SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_RENDER_NOW", "");
		long long const newFrame = readInt("rendered_frame");
		DockingRGB const newColor = HardcodedSceneColor(static_cast<int>(newFrame));
		if (newFrame == oldFrame || (newColor.r == oldColor.r && newColor.g == oldColor.g && newColor.b == oldColor.b))
		{
			fail("E_SCENEVIEW_RED2_SAME", "后渲的当帧帧号/颜色与旧帧相同，红态无法区分");
		}
		std::array<uint8_t, 4> const sampledOld{ oldColor.r, oldColor.g, oldColor.b, 255 };
		red2Reading = "late(center=" + DescribeRGBA(sampledOld) + ",oldFrame=" + std::to_string(oldFrame) +
		              ",newFrame=" + std::to_string(newFrame) + ")";
		CA_LOG("TestImGuiDockingSceneView 红态②（后渲）：采样到旧帧 {}（第 {} 帧），补渲当帧 ({},{},{})（第 {} 帧）",
		       DescribeRGBA(sampledOld), oldFrame, static_cast<int>(newColor.r), static_cast<int>(newColor.g),
		       static_cast<int>(newColor.b), newFrame);
	}

	// 红态③：无 dockspace —— 窗矩形浮动（节点不存在、docked=0）。
	SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_MODE", "scene");
	SetEnvA("CASCADED_IMGUI_DOCKING_NODOCKSPACE", "1");
	RunGatedDockingFrame(ctx);
	RunGatedDockingFrame(ctx);
	{
		cacore::Rect<float> nodeRect{};
		bool const hasNode = ctx.pIMGUIContext->GetDockNodeRect(&nodeRect);
		cacore::Rect<float> sceneRect{};
		bool const hasScene = ctx.pIMGUIContext->GetWindowRect("SceneView", &sceneRect);
		bool const docked = ctx.pIMGUIContext->IsWindowDocked("SceneView");
		if (hasNode || !hasScene || docked)
		{
			fail("E_SCENEVIEW_RED3", "无 dockspace 红态读数不对（node=" + std::to_string(hasNode ? 1 : 0) +
			                             "、scene=" + std::to_string(hasScene ? 1 : 0) + "、docked=" +
			                             std::to_string(docked ? 1 : 0) + "）");
		}
		red3Reading = "nodock(rect=" + std::to_string(sceneRect.x) + "," + std::to_string(sceneRect.y) + " " +
		              std::to_string(sceneRect.width) + "x" + std::to_string(sceneRect.height) + ",docked=0,node=absent)";
		CA_LOG("TestImGuiDockingSceneView 红态③（无 dockspace）：SceneView 浮动 rect=({:.1f},{:.1f} {:.1f}x{:.1f})、"
		       "docked=0、节点=无",
		       sceneRect.x, sceneRect.y, sceneRect.width, sceneRect.height);
	}
	SetEnvA("CASCADED_IMGUI_DOCKING_NODOCKSPACE", "");

	if (red1Reading == red2Reading || red1Reading == red3Reading || red2Reading == red3Reading)
	{
		fail("E_SCENEVIEW_RED_SAME", "三红态读数有重复：" + red1Reading + " / " + red2Reading + " / " + red3Reading);
	}
	CA_LOG("TestImGuiDockingSceneView 三红态互异：绿 {}；红① {}；红② {}；红③ {}", greenReading, red1Reading,
	       red2Reading, red3Reading);

	// ---- 5.2 双 SceneView：两张独立外部纹理、两个窗、两种当帧色，各自捕获独立核对 ----
	// 绿态：C# 同帧调 SceneView("SceneView",0,texA) 与 SceneView("SceneView2",1,texB)；texA/texB 各渲
	// 帧号驱动的偏红/偏蓝色。判据 = 两窗都 docked、各自内容区=C# 自报矩形（±1px）、各自捕获中心=
	// 各自当帧写死色、两张 RT 的哈希/句柄互异、两窗中心色互异。红态（共用一张 RT）见上面 redSharedRT 分支。
	std::string twoSceneReading;
	{
		SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_MODE", "two-scenes");
		for (int warmup = 0; warmup < 5; ++warmup)
		{
			RunGatedDockingFrame(ctx);
		}
		ImageHandle const captureRT = CreateCaptureRT(ctx, static_cast<uint32_t>(setup.width),
		                                              static_cast<uint32_t>(setup.height));
		auto checkReportedRect = [&fail](char const* name, cacore::Rect<float> const& oracle,
		                                 std::array<float, 4> const& reported) {
			if (oracle.width <= 0.0f || oracle.height <= 0.0f)
			{
				fail("E_SCENEVIEW2_RECT_EMPTY", std::string(name) + " 的内容区宽高不是正数（" +
					std::to_string(oracle.width) + "x" + std::to_string(oracle.height) + "）");
			}
			if (std::abs(reported[0] - oracle.x) > 1.0f || std::abs(reported[1] - oracle.y) > 1.0f ||
			    std::abs(reported[2] - oracle.width) > 1.0f || std::abs(reported[3] - oracle.height) > 1.0f)
			{
				fail("E_SCENEVIEW2_RECT", std::string(name) + " 的 C# 自报矩形 (" +
					std::to_string(reported[0]) + "," + std::to_string(reported[1]) + " " +
					std::to_string(reported[2]) + "x" + std::to_string(reported[3]) + ") 与 C++ 独立 oracle (" +
					std::to_string(oracle.x) + "," + std::to_string(oracle.y) + " " + std::to_string(oracle.width) +
					"x" + std::to_string(oracle.height) + ") 不一致");
			}
		};
		for (int judged = 0; judged < 2; ++judged)
		{
			TwoSceneFrameSample sample;
			std::string sampleError;
			bool sampled = false;
			for (int attempt = 0; attempt < 3 && !sampled; ++attempt)
			{
				sampleError.clear();
				sampled = SampleTwoSceneFrame(ctx, setup, readings, captureRT, &sample, &sampleError);
				if (!sampled)
				{
					// 判据帧偶发落在 C# 侧重塑/排版过渡帧（旧句柄尚未被新帧读数覆盖）时重试；重试不静默，
					// 记录进 stdout，最终仍失败才判红。
					CA_LOG("TestImGuiDockingSceneView 5.2 采样第 {} 次失败，重试：{}", attempt + 1, sampleError);
					RunGatedDockingFrame(ctx);
				}
			}
			if (!sampled)
			{
				fail("E_SCENEVIEW2_SAMPLE", "双 SceneView 采样失败：" + sampleError);
			}
			if (sample.shared || sample.frameA != sample.frameB || sample.passesA != 1 || sample.passesB != 1)
			{
				fail("E_SCENEVIEW2_FRAME", "双 SceneView 帧号/pass 不对（shared=" +
					std::to_string(sample.shared ? 1 : 0) + "、frameA=" + std::to_string(sample.frameA) +
					"、frameB=" + std::to_string(sample.frameB) + "、passA=" + std::to_string(sample.passesA) +
					"、passB=" + std::to_string(sample.passesB) + "）");
			}
			DockingRGB const expectedA = HardcodedTwoSceneViewAColor(sample.frameA);
			DockingRGB const expectedB = HardcodedTwoSceneViewBColor(sample.frameB);
			if (expectedA.r == expectedB.r && expectedA.g == expectedB.g && expectedA.b == expectedB.b)
			{
				fail("E_SCENEVIEW2_EXPECT", "两窗当帧期望颜色相同，判据失效");
			}
			if (!sample.dockedA || !sample.dockedB)
			{
				fail("E_SCENEVIEW2_DOCK", "双 SceneView 没有都 dock（SceneView docked=" +
					std::to_string(sample.dockedA ? 1 : 0) + "、SceneView2 docked=" +
					std::to_string(sample.dockedB ? 1 : 0) + "）");
			}
			checkReportedRect("SceneView", sample.contentA, sample.reportedA);
			checkReportedRect("SceneView2", sample.contentB, sample.reportedB);
			// 两窗必须左右分开（同屏各自可见），不是同一个节点里的页签（页签只有选中那个真渲染）。
			if (sample.contentA.x + sample.contentA.width > sample.contentB.x + 2.0f)
			{
				fail("E_SCENEVIEW2_SPLIT", "两个 SceneView 没有左右分栏（SceneView 右沿 " +
					std::to_string(sample.contentA.x + sample.contentA.width) + "、SceneView2 左沿 " +
					std::to_string(sample.contentB.x) + "）");
			}
			if (std::abs(sample.rtWidthA - static_cast<long long>(sample.contentA.width)) > 4 ||
			    std::abs(sample.rtHeightA - static_cast<long long>(sample.contentA.height)) > 4 ||
			    std::abs(sample.rtWidthB - static_cast<long long>(sample.contentB.width)) > 4 ||
			    std::abs(sample.rtHeightB - static_cast<long long>(sample.contentB.height)) > 4)
			{
				fail("E_SCENEVIEW2_RT_SIZE", "两窗 RT 尺寸没有各自对齐内容区：A " +
					std::to_string(sample.rtWidthA) + "x" + std::to_string(sample.rtHeightA) + " / 内容区 " +
					std::to_string(sample.contentA.width) + "x" + std::to_string(sample.contentA.height) + "、B " +
					std::to_string(sample.rtWidthB) + "x" + std::to_string(sample.rtHeightB) + " / 内容区 " +
					std::to_string(sample.contentB.width) + "x" + std::to_string(sample.contentB.height));
			}
			// 各自 RT 的中心 = 各自当帧色；两张 RT 的哈希/句柄互异（独立 RT）。
			if (!SameRGBA(sample.rtCenterA, expectedA, 255))
			{
				fail("E_SCENEVIEW2_RT_A", "SceneView 的 RT 中心 " + DescribeRGBA(sample.rtCenterA) + "，期望当帧色 (" +
					std::to_string(expectedA.r) + "," + std::to_string(expectedA.g) + "," +
					std::to_string(expectedA.b) + ",255)");
			}
			if (!SameRGBA(sample.rtCenterB, expectedB, 255))
			{
				fail("E_SCENEVIEW2_RT_B", "SceneView2 的 RT 中心 " + DescribeRGBA(sample.rtCenterB) + "，期望当帧色 (" +
					std::to_string(expectedB.r) + "," + std::to_string(expectedB.g) + "," +
					std::to_string(expectedB.b) + ",255)");
			}
			if (sample.handleA == sample.handleB)
			{
				fail("E_SCENEVIEW2_RT_SHARED", "两窗的 RT 句柄相同（" + std::to_string(sample.handleA) +
					"）—— 不是各自独立的外部纹理");
			}
			if (sample.hashA == sample.hashB)
			{
				fail("E_SCENEVIEW2_RT_HASH", "两张 RT 的哈希相同（" + std::to_string(sample.hashA) +
					"）—— RT 内容没有各自独立渲染");
			}
			// 整帧捕获按各自内容区中心取像素：两窗各自显示自己的当帧色，且两窗互异。
			if (!SameRGBA(sample.captureA, expectedA, 255))
			{
				fail("E_SCENEVIEW2_PIXEL_A", "SceneView 捕获中心 " + DescribeRGBA(sample.captureA) + "，期望当帧色 (" +
					std::to_string(expectedA.r) + "," + std::to_string(expectedA.g) + "," +
					std::to_string(expectedA.b) + ",255)");
			}
			if (!SameRGBA(sample.captureB, expectedB, 255))
			{
				fail("E_SCENEVIEW2_PIXEL_B", "SceneView2 捕获中心 " + DescribeRGBA(sample.captureB) +
					"，期望当帧色 (" + std::to_string(expectedB.r) + "," + std::to_string(expectedB.g) + "," +
					std::to_string(expectedB.b) + ",255)");
			}
			if (sample.captureA[0] == sample.captureB[0] && sample.captureA[1] == sample.captureB[1] &&
			    sample.captureA[2] == sample.captureB[2])
			{
				fail("E_SCENEVIEW2_SAME_COLOR", "两窗捕获中心同色（" + DescribeRGBA(sample.captureA) + " vs " +
					DescribeRGBA(sample.captureB) + "）—— 两个 SceneView 没有各自独立显示");
			}
			twoSceneReading = "two-scenes(frame=" + std::to_string(sample.frameA) + "，SceneView rect=" +
				std::to_string(sample.contentA.x) + "," + std::to_string(sample.contentA.y) + " " +
				std::to_string(sample.contentA.width) + "x" + std::to_string(sample.contentA.height) + " center=" +
				DescribeRGBA(sample.captureA) + " rtHash=" + std::to_string(sample.hashA) + "；SceneView2 rect=" +
				std::to_string(sample.contentB.x) + "," + std::to_string(sample.contentB.y) + " " +
				std::to_string(sample.contentB.width) + "x" + std::to_string(sample.contentB.height) + " center=" +
				DescribeRGBA(sample.captureB) + " rtHash=" + std::to_string(sample.hashB) + "；docked=1/1)";
			CA_LOG("TestImGuiDockingSceneView 5.2 双 SceneView 帧 {}：SceneView rect=({:.1f},{:.1f} {:.1f}x{:.1f}) "
			       "capture={} rt={}x{} hash={:016X}；SceneView2 rect=({:.1f},{:.1f} {:.1f}x{:.1f}) capture={} rt={}x{} "
			       "hash={:016X}；docked=1/1",
			       sample.frameA, sample.contentA.x, sample.contentA.y, sample.contentA.width, sample.contentA.height,
			       DescribeRGBA(sample.captureA), sample.rtWidthA, sample.rtHeightA, sample.hashA, sample.contentB.x,
			       sample.contentB.y, sample.contentB.width, sample.contentB.height, DescribeRGBA(sample.captureB),
			       sample.rtWidthB, sample.rtHeightB, sample.hashB);
		}
	}
	CA_LOG("TestImGuiDockingSceneView 5.2 双 SceneView 通过：{}", twoSceneReading);
	CA_LOG("TestImGuiDockingSceneView 通过：绿态 SceneView 见当帧真实像素、返回矩形=C++ 独立 oracle、RT 尺寸对齐；"
	       "未渲/后渲/无 dockspace 三红态读数互异且异于绿态；双 SceneView 各自独立 RT 与当帧色、同屏左右分栏");
}

// ---- 多原生窗口（ImGui 多视口 / platform viewport）：独立进程用例 ----
// 机制（整条都在门控帧路径 `UpdateDockingFrame` 里）：
//   NewFrame → dockspace → OnFrame（C# 画 docked `SceneView` + `SceneView Float`）→ Render →
//   UpdatePlatformWindows。浮窗标题不在 DockBuilderDockWindow 名单里，保持浮动；C++ 侧测试门控
//   （`CASCADED_IMGUI_DOCKING_FLOAT_VIEWPORT`）在它的 Begin 之前 `SetNextWindowPos` 到主视口矩形
//   右边界之外 → ImGui 的 `WindowSelectViewport` 判定窗口 Rect 不被主视口 `GetMainRect()` 包含 →
//   `AddUpdateViewport` 建独立平台视口 → `UpdatePlatformWindows` 调 `Platform_CreateWindow`
//   （本模块的 ImGui_Impl_CreateWindow → IWindowSystem::NewWindow）开次级 OS 窗口。
// 本用例只按 `--test TestImGuiMultiViewport --headless N` 单跑（IMGUIContext 上下文只初始化一次）。
//
// 绿态判据：平台视口数 >= 2、绘制窗数 >= 2、OS 窗口数 = 基线 + 1、次级窗口标题 = "SceneView Float"、
// 浮窗矩形整体在主视口右边界之外、主视口捕获中心 = docked SceneView 当帧写死色、次级视口捕获中心 =
// 浮窗纹理当帧写死色（两者互异）、两窗 RT 句柄互异、dockspace 中央节点矩形与浮窗出现前一致。
// 红态判据：把浮窗放回主视口内（`..._INSIDE=1`）→ 合并回主视口，平台视口数/绘制窗数回到 1、
// 次级 OS 窗口被销毁（OS 窗口数回到基线）；再放回外面 → 又回到 2。多窗口读数不是恒真。
void TestImGuiMultiViewport(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		throw std::runtime_error(code);
	};
	DockingEnvGuard envGuard;
	std::filesystem::path const readings =
		cacore::CascadedTemp::Root() / "cascaded_multiviewport_readings.txt";
	{
		std::error_code ignored;
		std::filesystem::remove(readings, ignored);
	}
	// 与 DockingFrameProbe.SceneViewFloatWindow / IMGUIContext.cpp 的 kSceneViewFloatWindow 逐字相同。
	char const* const kFloatSceneWindow = "SceneView Float";
	DockingProbeSetup setup = PrepareDockingProbe(ctx, readings, "scene");
	ctx.pIMGUIContext->SetFrameCallback(setup.ui);

	// 每个平台视口的读数：ImGui 坐标 / OS 窗口坐标与尺寸 / 后台缓冲（捕获 RT 的真实尺寸）与窗口标题。
	auto logViewports = [&](char const* stage) {
		ImGuiPlatformIO& platformIO = ImGui::GetPlatformIO();
		CA_LOG("TestImGuiMultiViewport[{}]：平台视口 {} 个、绘制窗 {} 个、OS 窗口 {} 个", stage,
		       platformIO.Viewports.Size, ctx.pIMGUIContext->GetWindowHandles().size(),
		       ctx.pWindowSystem->GetWindowCount());
		for (int i = 0; i < platformIO.Viewports.Size; ++i)
		{
			ImGuiViewport* viewport = platformIO.Viewports[i];
			auto* pUserData = static_cast<imgui_display::IMGUIViewportContext*>(viewport->PlatformUserData);
			int windowPosX = 0, windowPosY = 0, windowSizeX = 0, windowSizeY = 0;
			std::string title = "(没有平台窗口句柄)";
			uint32_t backbufferWidth = 0, backbufferHeight = 0;
			if (pUserData != nullptr && pUserData->pWindowHandle)
			{
				pUserData->pWindowHandle->GetWindowPos(windowPosX, windowPosY);
				pUserData->pWindowHandle->GetWindowSize(windowSizeX, windowSizeY);
				title = std::string(pUserData->pWindowHandle->GetWindowName());
			}
			if (pUserData != nullptr && pUserData->pWindowSurface)
			{
				GPUTextureDescriptor const& descriptor = pUserData->pWindowSurface->GetBackbufferDescriptor();
				backbufferWidth = descriptor.width;
				backbufferHeight = descriptor.height;
			}
			CA_LOG("TestImGuiMultiViewport[{}] 视口[{}]：main={} 标题=\"{}\" imguipos=({:.0f},{:.0f}) "
			       "imguisize=({:.0f}x{:.0f}) windowpos=({},{}) windowsize=({}x{}) backbuffer={}x{}",
			       stage, i, (viewport->Flags & ImGuiViewportFlags_CanHostOtherWindows) ? 1 : 0, title.c_str(),
			       viewport->Pos.x, viewport->Pos.y, viewport->Size.x, viewport->Size.y, windowPosX, windowPosY,
			       windowSizeX, windowSizeY, backbufferWidth, backbufferHeight);
		}
	};

	// 交互模式（任务 4）：主窗与次级 OS 窗口都持续渲染，供 PrintWindow 分别抓两个窗口（标题见日志）。
	if (ctx.headlessFrames == 0)
	{
		SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_MODE", "floating-scene-windows");
		SetEnvA("CASCADED_IMGUI_DOCKING_FLOAT_VIEWPORT", kFloatSceneWindow);
		CA_LOG("TestImGuiMultiViewport：交互模式（未带 --headless）—— 主窗「{}」与次级 OS 窗口「{}」持续渲染，"
		       "关主窗即退出（次级窗口标题就是 ImGui 窗口名，可作 PrintWindow 的定位键）",
		       std::string(setup.window->GetWindowName()).c_str(), kFloatSceneWindow);
		int loggedFrames = 0;
		while (!setup.window->WindowShouldClose())
		{
			RunGatedDockingFrame(ctx);
			if (loggedFrames < 2)
			{
				logViewports(loggedFrames == 0 ? "交互首帧" : "交互第二帧");
				++loggedFrames;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(16));
		}
		ctx.pGPUBackend->WaitIdle();
		return;
	}

	// ---- 阶段一：浮窗出现前的 docking 布局基线（mode=scene：只有 docked SceneView）----
	for (int frame = 0; frame < 3; ++frame)
	{
		RunGatedDockingFrame(ctx);
	}
	cacore::Rect<float> dockNodeBefore{};
	if (!ctx.pIMGUIContext->GetDockNodeRect(&dockNodeBefore))
	{
		fail("E_MULTIVIEW_LAYOUT", "浮窗出现前没有 dockspace 中央节点（门控帧路径没建布局？）");
	}
	if (!ctx.pIMGUIContext->IsWindowDocked("SceneView"))
	{
		fail("E_MULTIVIEW_DOCK", "浮窗出现前 SceneView 没有 dock 进中央节点");
	}
	int const baseWindowCount = ctx.pWindowSystem->GetWindowCount();
	CA_LOG("TestImGuiMultiViewport 基线：OS 窗口 {} 个、中央节点 ({:.0f},{:.0f} {:.0f}x{:.0f})、SceneView docked=1",
	       baseWindowCount, dockNodeBefore.x, dockNodeBefore.y, dockNodeBefore.width, dockNodeBefore.height);

	// ---- 阶段二：画浮动 SceneView（主视口右边界之外）----
	SetEnvA("CASCADED_IMGUI_DOCKING_PROBE_MODE", "floating-scene");
	SetEnvA("CASCADED_IMGUI_DOCKING_FLOAT_VIEWPORT", kFloatSceneWindow);
	for (int frame = 0; frame < 4; ++frame)
	{
		RunGatedDockingFrame(ctx);
	}
	ImGuiPlatformIO& platformIO = ImGui::GetPlatformIO();
	ImGuiViewport* mainViewport = ImGui::GetMainViewport();
	int const viewportCount = platformIO.Viewports.Size;
	size_t const drawnWindowCount = ctx.pIMGUIContext->GetWindowHandles().size();
	int const osWindowCount = ctx.pWindowSystem->GetWindowCount();
	logViewports("绿态（浮窗在主视口外）");
	ctx.pIMGUIContext->LogViewports();  // 任务要求：每个视口的几何读数落 stderr
	if (viewportCount < 2)
	{
		fail("E_MULTIVIEW_VIEWPORTS", "平台视口数 " + std::to_string(viewportCount) +
		                                  "，期望 >= 2（浮窗没有拿到自己的平台视口：位置没生效 / 被合并回主视口？）");
	}
	if (drawnWindowCount < 2)
	{
		fail("E_MULTIVIEW_DRAWN", "绘制窗（GetWindowHandles）数 " + std::to_string(drawnWindowCount) +
		                              "，期望 >= 2（次级视口没有被 PrepareDrawData/Draw 覆盖）");
	}
	if (osWindowCount != baseWindowCount + 1)
	{
		fail("E_MULTIVIEW_OSWINDOW", "OS 窗口数 " + std::to_string(osWindowCount) + "，期望基线 " +
		                                 std::to_string(baseWindowCount) + " + 1（没有真的开次级 OS 窗口）");
	}
	if ((platformIO.Viewports[0]->Flags & ImGuiViewportFlags_CanHostOtherWindows) == 0)
	{
		fail("E_MULTIVIEW_MAIN", "Viewports[0] 不是主视口（没有 CanHostOtherWindows）");
	}
	// 次级视口按平台窗口标题定位（不赌下标）：标题来自 ImGui 的 Platform_SetWindowTitle →
	// IWindow::SetWindowName，正好顺带核对 PrintWindow 用的那个标题。
	ImGuiViewport* floatViewport = nullptr;
	for (int i = 1; i < platformIO.Viewports.Size; ++i)
	{
		ImGuiViewport* const candidate = platformIO.Viewports[i];
		auto* pUserData = static_cast<imgui_display::IMGUIViewportContext*>(candidate->PlatformUserData);
		if (pUserData == nullptr || !pUserData->pWindowHandle)
		{
			continue;
		}
		if (std::string(pUserData->pWindowHandle->GetWindowName()) == kFloatSceneWindow)
		{
			floatViewport = candidate;
			break;
		}
	}
	if (floatViewport == nullptr)
	{
		fail("E_MULTIVIEW_TITLE", "没有找到标题为 \"" + std::string(kFloatSceneWindow) +
		                              "\" 的次级平台视口（平台窗口没建 / 标题没设？）");
	}
	if (floatViewport->Flags & ImGuiViewportFlags_CanHostOtherWindows)
	{
		fail("E_MULTIVIEW_MAIN", "标题为浮窗的那个视口带着 CanHostOtherWindows（不是次级视口）");
	}
	auto* floatUserData = static_cast<imgui_display::IMGUIViewportContext*>(floatViewport->PlatformUserData);
	if (floatUserData == nullptr || !floatUserData->pWindowHandle || !floatUserData->pWindowSurface)
	{
		fail("E_MULTIVIEW_OSWINDOW", "次级视口没有平台窗口（PlatformUserData / pWindowHandle / pWindowSurface 有空）");
	}
	std::string const floatWindowTitle(floatUserData->pWindowHandle->GetWindowName());
	if (floatWindowTitle != kFloatSceneWindow)
	{
		fail("E_MULTIVIEW_TITLE", "次级 OS 窗口标题是 \"" + floatWindowTitle + "\"，期望 \"" +
		                              std::string(kFloatSceneWindow) + "\"（PrintWindow 按标题定位）");
	}
	cacore::Rect<float> floatWindowRect{};
	if (!ctx.pIMGUIContext->GetWindowRect(kFloatSceneWindow, &floatWindowRect))
	{
		fail("E_MULTIVIEW_RECT", "读不到浮窗矩形（C# 没画 \"" + std::string(kFloatSceneWindow) + "\"？）");
	}
	if (floatWindowRect.x < mainViewport->Pos.x + mainViewport->Size.x)
	{
		fail("E_MULTIVIEW_RECT", "浮窗没有被放到主视口右边界之外：浮窗 x=" +
		                             std::to_string(floatWindowRect.x) + "、主视口右边界=" +
		                             std::to_string(mainViewport->Pos.x + mainViewport->Size.x));
	}
	if (ctx.pIMGUIContext->IsWindowDocked(kFloatSceneWindow))
	{
		fail("E_MULTIVIEW_DOCK", "浮窗被 dock 进了节点（它不在 DockBuilderDockWindow 名单里，应保持浮动）");
	}
	if (std::abs(floatViewport->Pos.x - floatWindowRect.x) > 2.0f ||
	    std::abs(floatViewport->Pos.y - floatWindowRect.y) > 2.0f)
	{
		fail("E_MULTIVIEW_GEOMETRY", "次级视口坐标与 OS 窗口坐标不一致：imguipos=(" +
		                                 std::to_string(floatViewport->Pos.x) + "," +
		                                 std::to_string(floatViewport->Pos.y) + ")、windowpos=(" +
		                                 std::to_string(floatWindowRect.x) + "," +
		                                 std::to_string(floatWindowRect.y) + ")");
	}
	GPUTextureDescriptor const floatBackbuffer = floatUserData->pWindowSurface->GetBackbufferDescriptor();
	if (std::abs(static_cast<float>(floatBackbuffer.width) - floatViewport->Size.x) > 2.0f ||
	    std::abs(static_cast<float>(floatBackbuffer.height) - floatViewport->Size.y) > 2.0f)
	{
		fail("E_MULTIVIEW_GEOMETRY", "次级视口后台缓冲尺寸 " + std::to_string(floatBackbuffer.width) + "x" +
		                                 std::to_string(floatBackbuffer.height) + " 与视口尺寸 " +
		                                 std::to_string(floatViewport->Size.x) + "x" +
		                                 std::to_string(floatViewport->Size.y) + " 不一致");
	}
	CA_LOG("TestImGuiMultiViewport 绿态几何：次级 OS 窗口 \"{}\" {}x{} @ ({},{})、后台缓冲 {}x{}",
	       floatWindowTitle.c_str(), static_cast<int>(floatViewport->Size.x),
	       static_cast<int>(floatViewport->Size.y), static_cast<int>(floatViewport->Pos.x),
	       static_cast<int>(floatViewport->Pos.y), floatBackbuffer.width, floatBackbuffer.height);

	// ---- 按视口 1:1 捕获：每个绘制视口一张与它后台缓冲同尺寸的可读回 RT，再逐张读回 ----
	struct ViewportCapture
	{
		int viewportCount = 0;
		std::vector<std::pair<uint32_t, uint32_t>> dimensions;
		std::vector<std::vector<uint8_t>> pixels;
	};
	auto runCapturedFrame = [&](ViewportCapture* out) {
		ctx.pWindowSystem->UpdateSystem();
		ctx.pIMGUIContext->UpdateIMGUI();
		out->viewportCount = ImGui::GetPlatformIO().Viewports.Size;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->PrepareDrawData(graph.get());
		auto const& surfaces = ctx.pIMGUIContext->GetWindowHandles();
		castl::vector<ImageHandle> captureTargets;
		out->dimensions.clear();
		for (auto const& surface : surfaces)
		{
			GPUTextureDescriptor const& descriptor = surface->GetBackbufferDescriptor();
			out->dimensions.push_back(std::make_pair(descriptor.width, descriptor.height));
			captureTargets.push_back(CreateCaptureRT(ctx, descriptor.width, descriptor.height));
		}
		ctx.pIMGUIContext->Draw(graph.get(), captureTargets);
		for (auto const& surface : surfaces)
		{
			graph->Present(ImageHandle(surface));
		}
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);
		out->pixels.clear();
		for (size_t index = 0; index < captureTargets.size(); ++index)
		{
			bool ok = false;
			out->pixels.push_back(ReadbackRGBA(ctx, captureTargets[index], out->dimensions[index].first,
			                                   out->dimensions[index].second, &ok));
			if (!ok)
			{
				fail("E_MULTIVIEW_READBACK", "第 " + std::to_string(index) + " 个绘制视口的捕获读回失败");
			}
			// 同一份像素落一张 PNG：次级视口那张就是"独立 OS 窗口里场景渲染正确"的直观证据
			// （test_output/TestImGuiMultiViewport_viewport<序号>_<后端>.png），不用只信数字。
			char pngPath[160] = {};
			std::snprintf(pngPath, sizeof(pngPath), "test_output/TestImGuiMultiViewport_viewport%zu_%s.png", index,
			              ctx.backendName.c_str());
			if (stbi_write_png(pngPath, static_cast<int>(out->dimensions[index].first),
			                   static_cast<int>(out->dimensions[index].second), 4, out->pixels[index].data(),
			                   static_cast<int>(out->dimensions[index].first) * 4) != 0)
			{
				++ctx.captureWrites;
				CA_LOG("TestImGuiMultiViewport 捕获图[{}]：{}（{}x{}）", index, pngPath,
				       out->dimensions[index].first, out->dimensions[index].second);
			}
		}
	};
	ViewportCapture capture;
	runCapturedFrame(&capture);
	if (capture.viewportCount < 2 || capture.dimensions.size() != 2 || capture.pixels.size() != 2)
	{
		fail("E_MULTIVIEW_CAPTURE", "捕获帧的视口/捕获张数不对：平台视口 " +
		                                std::to_string(capture.viewportCount) + "、捕获 " +
		                                std::to_string(capture.dimensions.size()) + " 张（期望 2 / 2）");
	}
	if (capture.dimensions[0].first != static_cast<uint32_t>(setup.width) ||
	    capture.dimensions[0].second != static_cast<uint32_t>(setup.height))
	{
		fail("E_MULTIVIEW_CAPTURE", "主视口捕获尺寸 " + std::to_string(capture.dimensions[0].first) + "x" +
		                                std::to_string(capture.dimensions[0].second) + "，期望主窗 " +
		                                std::to_string(setup.width) + "x" + std::to_string(setup.height));
	}
	if (capture.dimensions[1].first != floatBackbuffer.width || capture.dimensions[1].second != floatBackbuffer.height)
	{
		fail("E_MULTIVIEW_CAPTURE", "次级视口捕获尺寸 " + std::to_string(capture.dimensions[1].first) + "x" +
		                                std::to_string(capture.dimensions[1].second) + "，期望后台缓冲 " +
		                                std::to_string(floatBackbuffer.width) + "x" +
		                                std::to_string(floatBackbuffer.height));
	}

	// 本帧读数（C# 每帧追加；取最后一次 = 捕获帧的读数）。
	auto readInt = [&readings](char const* key) -> long long {
		return std::strtoll(ReadProbeValue(readings, key).c_str(), nullptr, 10);
	};
	auto readU64 = [&readings](char const* key) -> uint64_t {
		return std::strtoull(ReadProbeValue(readings, key).c_str(), nullptr, 10);
	};
	int const sceneFrame = static_cast<int>(readInt("rendered_frame"));
	int const floatFrame = static_cast<int>(readInt("float_rendered_frame"));
	if (sceneFrame <= 0 || floatFrame != sceneFrame)
	{
		fail("E_MULTIVIEW_FRAME", "两侧当帧帧号不一致：docked 场景帧 " + std::to_string(sceneFrame) +
		                              "、浮窗场景帧 " + std::to_string(floatFrame));
	}
	if (readInt("scene_passes") != 1 || readInt("float_scene_passes") != 1)
	{
		fail("E_MULTIVIEW_FRAME", "场景 pass 数不是 1/1：" + std::to_string(readInt("scene_passes")) + " / " +
		                              std::to_string(readInt("float_scene_passes")));
	}
	if (readInt("float_scene_index") != 7)
	{
		fail("E_MULTIVIEW_FRAME", "浮窗 scene index 是 " + std::to_string(readInt("float_scene_index")) + "，期望 7");
	}
	// 内容区矩形：C# 自报（float_rect / rect）与 C++ 独立 oracle（按 scene id 存的）逐字段一致。
	cacore::Rect<float> sceneContent{};
	if (!ctx.pIMGUIContext->GetSceneViewContentRect(0, &sceneContent))
	{
		fail("E_MULTIVIEW_RECT", "C++ 侧没有 scene id 0 的内容区矩形（docked SceneView 没被调？）");
	}
	cacore::Rect<float> floatContent{};
	if (!ctx.pIMGUIContext->GetSceneViewContentRect(7, &floatContent))
	{
		fail("E_MULTIVIEW_RECT", "C++ 侧没有 scene id 7 的内容区矩形（浮窗 SceneView 没被调？）");
	}
	auto checkReportedRect = [&fail, &readings](char const* name, char const* key, cacore::Rect<float> const& oracle) {
		std::array<float, 4> reported{ 0.0f, 0.0f, 0.0f, 0.0f };
		if (!ReadReportedRect(readings, key, &reported))
		{
			fail("E_MULTIVIEW_RECT", std::string("读数文件里没有 ") + key);
		}
		if (std::abs(reported[0] - oracle.x) > 1.0f || std::abs(reported[1] - oracle.y) > 1.0f ||
		    std::abs(reported[2] - oracle.width) > 1.0f || std::abs(reported[3] - oracle.height) > 1.0f)
		{
			fail("E_MULTIVIEW_RECT", std::string(name) + " 的 C# 自报矩形 (" + std::to_string(reported[0]) + "," +
			                             std::to_string(reported[1]) + " " + std::to_string(reported[2]) + "x" +
			                             std::to_string(reported[3]) + ") 与 C++ 独立 oracle (" +
			                             std::to_string(oracle.x) + "," + std::to_string(oracle.y) + " " +
			                             std::to_string(oracle.width) + "x" + std::to_string(oracle.height) +
			                             ") 不一致");
		}
	};
	checkReportedRect("docked SceneView", "rect", sceneContent);
	checkReportedRect("浮动 SceneView", "float_rect", floatContent);
	if (sceneContent.width <= 0.0f || floatContent.width <= 0.0f)
	{
		fail("E_MULTIVIEW_RECT", "内容区宽高不是正数：docked " + std::to_string(sceneContent.width) + "、浮窗 " +
		                             std::to_string(floatContent.width));
	}
	// 两张外部纹理必须是各自独立的对象（浮窗自己的 GPUTexture）。
	uint64_t const sceneTextureHandle = readU64("rt_handle");
	uint64_t const floatTextureHandle = readU64("float_rt_handle");
	if (sceneTextureHandle == 0 || floatTextureHandle == 0 || sceneTextureHandle == floatTextureHandle)
	{
		fail("E_MULTIVIEW_RT", "两窗的外部纹理句柄不对（docked " + std::to_string(sceneTextureHandle) +
		                           "、浮窗 " + std::to_string(floatTextureHandle) + "）—— 浮窗没有自己的纹理");
	}
	// 主视口捕获：docked SceneView 内容区中心 = 当帧写死色。
	DockingRGB const expectedScene = HardcodedSceneColor(sceneFrame);
	std::array<uint8_t, 4> const mainCenter = SampleRectCenterRGBA(
		capture.pixels[0], capture.dimensions[0].first, capture.dimensions[0].second, sceneContent);
	if (!SameRGBA(mainCenter, expectedScene, 255))
	{
		fail("E_MULTIVIEW_MAIN_PIXEL", "主视口捕获的 docked SceneView 中心 " + DescribeRGBA(mainCenter) +
		                                   "，期望第 " + std::to_string(sceneFrame) + " 帧场景色 (" +
		                                   std::to_string(expectedScene.r) + "," +
		                                   std::to_string(expectedScene.g) + "," +
		                                   std::to_string(expectedScene.b) + ",255)");
	}
	// 次级视口捕获：浮窗内容区中心 = 它自己纹理的当帧写死色。
	// 内容区矩形是"相对主视口 Pos"的（DrawExternalTextureInCurrentWindow 的既有口径），先换回绝对
	// 桌面坐标，再减次级视口 Pos 得到该视口后台缓冲里的局部像素坐标。
	float const absoluteCenterX = mainViewport->Pos.x + floatContent.x + floatContent.width * 0.5f;
	float const absoluteCenterY = mainViewport->Pos.y + floatContent.y + floatContent.height * 0.5f;
	float const localCenterX = absoluteCenterX - floatViewport->Pos.x;
	float const localCenterY = absoluteCenterY - floatViewport->Pos.y;
	DockingRGB const expectedFloat = HardcodedFloatSceneColor(floatFrame);
	std::array<uint8_t, 4> const floatCenter =
		PixelAtRGBA(capture.pixels[1], capture.dimensions[1].first, capture.dimensions[1].second, localCenterX,
		            localCenterY);
	if (!SameRGBA(floatCenter, expectedFloat, 255))
	{
		fail("E_MULTIVIEW_FLOAT_PIXEL", "次级视口捕获的浮窗中心 " + DescribeRGBA(floatCenter) + "，期望第 " +
		                                    std::to_string(floatFrame) + " 帧浮窗色 (" +
		                                    std::to_string(expectedFloat.r) + "," +
		                                    std::to_string(expectedFloat.g) + "," +
		                                    std::to_string(expectedFloat.b) + ",255)；局部坐标 (" +
		                                    std::to_string(localCenterX) + "," + std::to_string(localCenterY) + ")");
	}
	if (SamePixel(mainCenter, floatCenter))
	{
		fail("E_MULTIVIEW_SAME_PIXEL", "主视口与次级视口的捕获中心同色 " + DescribeRGBA(mainCenter) +
		                                   " —— 浮窗没有显示自己的纹理");
	}
	// 主视口其余 docking 布局不受影响：中央节点矩形与浮窗出现前一致、docked 标记不变。
	cacore::Rect<float> dockNodeAfter{};
	if (!ctx.pIMGUIContext->GetDockNodeRect(&dockNodeAfter) || !ctx.pIMGUIContext->IsWindowDocked("SceneView"))
	{
		fail("E_MULTIVIEW_LAYOUT", "浮窗出现后 dockspace 中央节点或 SceneView 的 dock 状态丢了");
	}
	if (std::abs(dockNodeAfter.x - dockNodeBefore.x) > 1.0f || std::abs(dockNodeAfter.y - dockNodeBefore.y) > 1.0f ||
	    std::abs(dockNodeAfter.width - dockNodeBefore.width) > 1.0f ||
	    std::abs(dockNodeAfter.height - dockNodeBefore.height) > 1.0f)
	{
		fail("E_MULTIVIEW_LAYOUT", "浮窗出现后中央节点矩形变了：之前 (" + std::to_string(dockNodeBefore.x) + "," +
		                               std::to_string(dockNodeBefore.y) + " " +
		                               std::to_string(dockNodeBefore.width) + "x" +
		                               std::to_string(dockNodeBefore.height) + ")、现在 (" +
		                               std::to_string(dockNodeAfter.x) + "," + std::to_string(dockNodeAfter.y) + " " +
		                               std::to_string(dockNodeAfter.width) + "x" +
		                               std::to_string(dockNodeAfter.height) + ")");
	}
	CA_LOG("TestImGuiMultiViewport 绿态：平台视口 {} 个（主 {}x{} @ ({:.0f},{:.0f})、次级 {}x{} @ ({:.0f},{:.0f})）、"
	       "OS 窗口 {} 个（基线 {}）；主捕获中心 {} = 第 {} 帧场景色、次级捕获中心 {} = 第 {} 帧浮窗色；"
	       "浮窗 rect=({:.0f},{:.0f} {:.0f}x{:.0f})、docked=0；中央节点保持 ({:.0f},{:.0f} {:.0f}x{:.0f})",
	       viewportCount, static_cast<int>(mainViewport->Size.x), static_cast<int>(mainViewport->Size.y),
	       mainViewport->Pos.x, mainViewport->Pos.y, static_cast<int>(floatViewport->Size.x),
	       static_cast<int>(floatViewport->Size.y), floatViewport->Pos.x, floatViewport->Pos.y, osWindowCount,
	       baseWindowCount, DescribeRGBA(mainCenter), sceneFrame, DescribeRGBA(floatCenter), floatFrame,
	       floatWindowRect.x, floatWindowRect.y, floatWindowRect.width, floatWindowRect.height, dockNodeAfter.x,
	       dockNodeAfter.y, dockNodeAfter.width, dockNodeAfter.height);

	// ---- 阶段三（红态）：把浮窗放回主视口内 → 合并回主视口，平台视口数回到 1、次级 OS 窗口被销毁 ----
	// 帧数 5 = 合并（1 帧）+ ImGui 销毁平台窗口（再 1 帧）+ WindowSystem 移除已关窗口（下一帧 UpdateSystem）
	// + 2 帧余量；销毁/移除的实际时序由 UpdatePlatformWindows / UpdateViewportsNewFrame / UpdateWindows 决定。
	SetEnvA("CASCADED_IMGUI_DOCKING_FLOAT_INSIDE", "1");
	for (int frame = 0; frame < 5; ++frame)
	{
		RunGatedDockingFrame(ctx);
	}
	int const redViewportCount = ImGui::GetPlatformIO().Viewports.Size;
	size_t const redDrawnCount = ctx.pIMGUIContext->GetWindowHandles().size();
	int const redWindowCount = ctx.pWindowSystem->GetWindowCount();
	logViewports("红态（浮窗放回主视口内）");
	if (redViewportCount != 1)
	{
		fail("E_MULTIVIEW_RED_VIEWPORTS", "浮窗放回主视口内后平台视口数 " + std::to_string(redViewportCount) +
		                                      "，期望 1（窗口应合并回主视口）");
	}
	if (redDrawnCount != 1)
	{
		fail("E_MULTIVIEW_RED_DRAWN", "浮窗放回主视口内后绘制窗数 " + std::to_string(redDrawnCount) + "，期望 1");
	}
	if (redWindowCount != baseWindowCount)
	{
		fail("E_MULTIVIEW_RED_OSWINDOW", "浮窗放回主视口内后 OS 窗口数 " + std::to_string(redWindowCount) +
		                                     "，期望回到基线 " + std::to_string(baseWindowCount) +
		                                     "（次级 OS 窗口应被销毁）");
	}
	// 读数下降不能是"浮窗被关掉了"造成的：窗口仍在、仍在画，只是位置在主视口内。
	cacore::Rect<float> const redFloatWindowRect = [&]() {
		cacore::Rect<float> rect{};
		if (!ctx.pIMGUIContext->GetWindowRect(kFloatSceneWindow, &rect))
		{
			fail("E_MULTIVIEW_RED_WINDOW", "红态里读不到浮窗矩形（窗口消失了，读数下降不成立）");
		}
		return rect;
	}();
	if (redFloatWindowRect.x < mainViewport->Pos.x || redFloatWindowRect.y < mainViewport->Pos.y ||
	    redFloatWindowRect.x + redFloatWindowRect.width > mainViewport->Pos.x + mainViewport->Size.x + 1.0f ||
	    redFloatWindowRect.y + redFloatWindowRect.height > mainViewport->Pos.y + mainViewport->Size.y + 1.0f)
	{
		fail("E_MULTIVIEW_RED_WINDOW", "红态里浮窗没有落在主视口矩形内：rect=(" +
		                                   std::to_string(redFloatWindowRect.x) + "," +
		                                   std::to_string(redFloatWindowRect.y) + " " +
		                                   std::to_string(redFloatWindowRect.width) + "x" +
		                                   std::to_string(redFloatWindowRect.height) + ")");
	}
	CA_LOG("TestImGuiMultiViewport 红态（浮窗在主视口内）：平台视口 {}、绘制窗 {}、OS 窗口 {}（基线 {}）、"
	       "浮窗 rect=({:.0f},{:.0f} {:.0f}x{:.0f}) 仍在 —— 多窗口读数随窗口位置变化，不是恒真",
	       redViewportCount, redDrawnCount, redWindowCount, baseWindowCount, redFloatWindowRect.x,
	       redFloatWindowRect.y, redFloatWindowRect.width, redFloatWindowRect.height);

	// ---- 阶段四：放回主视口外 → 次级 OS 窗口重新出现（2 → 1 → 2 的往返）----
	SetEnvA("CASCADED_IMGUI_DOCKING_FLOAT_INSIDE", "");
	for (int frame = 0; frame < 4; ++frame)
	{
		RunGatedDockingFrame(ctx);
	}
	int const restoredViewportCount = ImGui::GetPlatformIO().Viewports.Size;
	size_t const restoredDrawnCount = ctx.pIMGUIContext->GetWindowHandles().size();
	int const restoredWindowCount = ctx.pWindowSystem->GetWindowCount();
	logViewports("恢复（浮窗又放到主视口外）");
	if (restoredViewportCount < 2 || restoredDrawnCount < 2 || restoredWindowCount != baseWindowCount + 1)
	{
		fail("E_MULTIVIEW_RESTORE", "浮窗又放到主视口外后读数没有恢复：平台视口 " +
		                                std::to_string(restoredViewportCount) + "、绘制窗 " +
		                                std::to_string(restoredDrawnCount) + "、OS 窗口 " +
		                                std::to_string(restoredWindowCount) + "（期望 >=2 / >=2 / " +
		                                std::to_string(baseWindowCount + 1) + "）");
	}
	CA_LOG("TestImGuiMultiViewport 通过：浮窗外置 → 平台视口 {} 个、次级 OS 窗口 \"{}\" 真实存在且捕获到当帧浮窗色；"
	       "内置（红态）→ 视口 1 个、OS 窗口回到基线；再外置 → 恢复 {} 个视口 / {} 个 OS 窗口",
	       viewportCount, floatWindowTitle.c_str(), restoredViewportCount, restoredWindowCount);
}

// ---- imgui-webview-spike 1.1 / 2.1 / 3.1：ImGui 窗内嵌 WebView2 ----
// 链路：C# 探针（`Scripting/Managed/WebViewPanelProbe.cs` + `Editor/WebViewSpikeHost.cs`）把窗口模式 WebView2
// 挂到**主窗 HWND**、子窗摆屏外，`CapturePreviewAsync(PNG)` 取像素 → 纯 C# 解码 → 上传 480x320 外部纹理 →
// `IImGui.SceneView("WebView", 0, tex)` 画进 ImGui 窗；输入走 **CDP** `Input.dispatchMouseEvent`
//（Puppeteer 同款通道；PostMessage 合成鼠标消息实测对 WebView2 无效，见 tasks 3.1 修订记录）；页面真值
// （按钮矩形 + 点击计数）走 `ExecuteScriptAsync` 独立 oracle。
//
// **独立进程用例**：`IMGUIContext` 的 ImGui 上下文只初始化一次 + 门控帧路径独占，所以不进全量顺序跑。
// 跑法：`--test TestImGuiWebViewPanel --headless 8`
// 红态变体（各自单独跑一次；"通过" = 红态被正确判出来，读数进 evidence）：
//   `CASCADED_IMGUI_WEBVIEW_RED=no-host`    → 红态①：门控不建 WebView2 ⇒ ImGui 窗区域 = 窗背景 (17,17,17,240)；
//   `CASCADED_IMGUI_WEBVIEW_RED=no-runtime` → 运行时缺失自检 ⇒ 显式错误（错误码 + 门控名），不静默黑屏。
// 默认跑法里还在同一个进程里依次构造：只移动不点击（防「只转发 move 假绿」）、红态②（不转发）、
// 红态③（显式白底负控页 —— 不用 about:blank：它跟随浏览器深色模式渲成 #121212）。
void TestImGuiWebViewPanel(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		CA_LOG("[TestImGuiWebViewPanel 失败] {}: {}", code, detail.c_str());
		throw std::runtime_error(code);
	};
	DockingEnvGuard envGuard;
	std::filesystem::path const readings =
		cacore::CascadedTemp::Root() / "cascaded_webview_spike_readings.txt";
	{
		std::error_code ignored;
		std::filesystem::remove(readings, ignored);
	}
	std::string const redVariant = EnvTextA("CASCADED_IMGUI_WEBVIEW_RED");
	bool const redNoHost = redVariant == "no-host";
	bool const redNoRuntime = redVariant == "no-runtime";
	if (!redVariant.empty() && !redNoHost && !redNoRuntime)
	{
		fail("E_WEBVIEW_RED_VALUE", "未知的红态变体 CASCADED_IMGUI_WEBVIEW_RED=" + redVariant +
		                                "（只认 no-host / no-runtime）");
	}

	// ---- 探针装配：门控帧路径 + C# 探针读数文件 + 反向实现句柄 → C++ 注入帧回调 ----
	cs_script::IScriptHost* host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (host == nullptr || !host->IsAvailable())
	{
		fail("E_WEBVIEW_HOST", "IScriptHost 取不到或托管侧不可用");
	}
	if (ctx.pIMGUIContext == nullptr)
	{
		fail("E_WEBVIEW_CONTEXT", "IMGUIContext 取不到");
	}
	std::string const probeMode = redNoHost ? "no-host" : (redNoRuntime ? "no-runtime" : "green");
	SetEnvA("CASCADED_IMGUI_DOCKING_FRAME", "1");
	SetEnvA("CASCADED_IMGUI_WEBVIEW_PROBE", readings.string());
	SetEnvA("CASCADED_IMGUI_WEBVIEW_PROBE_MODE", probeMode);
	auto newWindow = ctx.pWindowSystem->NewWindow(720, 480, "ImGui WebView Spike Test Window");
	auto window = newWindow.lock();
	if (!window)
	{
		fail("E_WEBVIEW_WINDOW", "IWindowSystem::NewWindow 返回空弱引用");
	}
	host->SetInterfaceInstance(1, kWindowInstanceName, window.get());
	host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
	int width = 0;
	int height = 0;
	{
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto initializeGraph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->Initialize(ctx.editorConfigPath, window, initializeGraph.get(), ctx.PrepareUiShader());
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), initializeGraph);
	}
	window->GetWindowSize(width, height);
	{
		// 跑前清 imgui.ini（spec「跑前 MUST 清 imgui.ini」；本批不做布局持久化）。
		std::error_code ignored;
		std::filesystem::remove("imgui.ini", ignored);
	}
	ImGui::GetIO().IniFilename = nullptr;
	// 注入通道从一开始就是确定的（否则探针会退到真实窗口鼠标，读数不可复现）：先放一个内容区之外的点。
	::SetEnvironmentVariableA("CASCADED_IMGUI_WEBVIEW_MOUSE", "0,0");
	::SetEnvironmentVariableA("CASCADED_IMGUI_WEBVIEW_MOUSE_BUTTON", "0");
	int32_t const firstTick = host->Tick(0.016);
	if (firstTick != 1)
	{
		fail("E_WEBVIEW_TICK", "首次 Tick 回值 " + std::to_string(firstTick) + "，期望 1");
	}
	uint64_t const uiHandle = std::strtoull(ReadProbeValue(readings, "ui_handle").c_str(), nullptr, 10);
	if (uiHandle == 0)
	{
		fail("E_WEBVIEW_UI_HANDLE", "C# 没有建 IImGuiUI 反向实现（ui_handle=0；webview_error=" +
		                                ReadProbeValue(readings, "webview_error") + "）");
	}
	std::vector<unsigned char> tableStorage;
	auto* uiTable = FetchReverseTable<imgui_display__IImGuiUIApi_v2>(
		host, kBindingInterfaceIdimgui_display__IImGuiUI, tableStorage);
	if (uiTable == nullptr)
	{
		fail("E_WEBVIEW_UI_TABLE", "取不到 IImGuiUI 反向函数表（kBindingPolicies / 登记表缺行？）");
	}
	imgui_display::IImGuiUI* ui = static_cast<imgui_display::IImGuiUI*>(uiTable->ResolveImpl(uiHandle));
	if (ui == nullptr)
	{
		fail("E_WEBVIEW_UI_RESOLVE", "ResolveImpl(句柄 " + std::to_string(uiHandle) + ") 返回空");
	}
	ctx.pIMGUIContext->SetFrameCallback(ui);
	CA_LOG("TestImGuiWebViewPanel：窗口 {}x{}、C# 反向实现句柄 {}、模式 {}、红态变体 {}", width, height,
	       static_cast<unsigned long long>(uiHandle), probeMode, redVariant.empty() ? "（默认）" : redVariant);

	auto readText = [&readings](char const* key) { return ReadProbeValue(readings, key); };
	auto readInt = [&readings](char const* key) -> long long {
		return std::strtoll(ReadProbeValue(readings, key).c_str(), nullptr, 10);
	};

	// ---- 每帧驱动：注入状态 → 泵窗口事件 + ImGui 输入事件 → 引擎 Tick（C# 探针推进 WebView2）→
	//      门控帧（NewFrame → dockspace → OnFrame 画 WebView 窗 → Render）→ 提交/呈现 → 5ms sleep。
	//      等待模式与既有编辑器用例同一口径（spec R1：40 秒上限 + 每帧 5ms sleep）。
	struct WebViewInject
	{
		// 默认就注入 (0,0)：确定性 + 一开始落在内容区之外（非悬停，不转发）。
		bool valid = true;
		float x = 0.0f;
		float y = 0.0f;
		bool down = false;
		int wheel = 0;
	};
	WebViewInject inject;
	// 交互模式（含 HOLD）把鼠标让给真实用户：不排合成鼠标事件（真实事件由 UpdateSystem 泵进 ImGui），
	// 同时清空注入通道 —— C# 探针读不到 MOUSE 时会退到窗口真实鼠标（GetMouseX/GetMouseY/IsMouseDown）
	// 再经 CDP 转发，悬停/点击网页仍走完整链。headless 保持原注入（判据依赖注入坐标）。
	// HOLD=green 自带的脚本化演示点击依赖注入，只在按下/释放那几帧临时把 syntheticMouse 打开。
	bool syntheticMouse = ctx.headlessFrames > 0;
	auto publishInjection = [&inject, &syntheticMouse]() {
		if (!syntheticMouse)
		{
			// 清成"未设置"必须走 Win32 API（本文件的 SetEnvA 第二参数是 std::string const&，传 nullptr 会崩）。
			::SetEnvironmentVariableA("CASCADED_IMGUI_WEBVIEW_MOUSE", nullptr);
			::SetEnvironmentVariableA("CASCADED_IMGUI_WEBVIEW_MOUSE_BUTTON", nullptr);
			::SetEnvironmentVariableA("CASCADED_IMGUI_WEBVIEW_MOUSE_WHEEL", nullptr);
			return;
		}
		::SetEnvironmentVariableA("CASCADED_IMGUI_WEBVIEW_MOUSE",
		                          inject.valid ? (std::to_string(inject.x) + "," + std::to_string(inject.y)).c_str()
		                                       : nullptr);
		::SetEnvironmentVariableA("CASCADED_IMGUI_WEBVIEW_MOUSE_BUTTON", inject.down ? "1" : "0");
		::SetEnvironmentVariableA("CASCADED_IMGUI_WEBVIEW_MOUSE_WHEEL",
		                          inject.wheel != 0 ? std::to_string(inject.wheel).c_str() : nullptr);
	};
	auto runFrame = [&](ImageHandle captureTarget) {
		publishInjection();
		// 先泵窗口事件、再排 ImGui 输入事件（泵事件可能覆盖 io.MousePos）。
		ctx.pWindowSystem->UpdateSystem();
		ImGuiIO& io = ImGui::GetIO();
		// 测试进程里的窗口可能没有真实前台焦点；每帧补一个"获得焦点"事件，注入的输入才算数。
		io.AddFocusEvent(true);
		if (syntheticMouse)
		{
			if (inject.valid)
			{
				io.AddMousePosEvent(inject.x, inject.y);
			}
			io.AddMouseButtonEvent(0, inject.down);
		}
		(void)host->Tick(0.016);
		ctx.pIMGUIContext->UpdateIMGUI();
		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->PrepareDrawData(graph.get());
		ctx.pIMGUIContext->Draw(graph.get(), captureTarget);
		for (auto& surface : ctx.pIMGUIContext->GetWindowHandles())
		{
			graph->Present(ImageHandle(surface));
		}
		if (graph->GetGraphStages().empty() && graph->GetFinalizePass().m_PresentBackBuffers.empty())
		{
			// 空图保护（后端对空 passDeps 会死循环）—— 与既有用例同一守卫。
			CA_LOG("TestImGuiWebViewPanel：本帧没有可渲染内容（空图保护，跳过 ExecuteGraph）");
			return;
		}
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);
	};
	auto pumpFrames = [&](int frames) {
		for (int index = 0; index < frames; ++index)
		{
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	// 等读数键达到阈值（每帧都跑一帧门控帧 + 5ms sleep，上限 timeoutMs 毫秒）。
	auto waitForReading = [&](char const* key, long long target, int timeoutMs) -> bool {
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			if (readInt(key) >= target)
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	// 等一次"重新导航"完整走完：先看到 webview_nav 掉回 0（新文档开始），再看到它回到 1（新文档完成）。
	// 单等 `nav==1` 会立刻被上一页的旧值骗过（读数文件里 nav 本来就还是 1）。
	auto waitForRenavigation = [&](int timeoutMs) -> bool {
		auto const startedAt = std::chrono::steady_clock::now();
		auto elapsedMs = [&startedAt]() {
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
		};
		bool restarted = false;
		while (elapsedMs() <= static_cast<double>(timeoutMs))
		{
			if (readInt("webview_nav") == 0)
			{
				restarted = true;
				break;
			}
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		if (!restarted)
		{
			return false;
		}
		while (elapsedMs() <= static_cast<double>(timeoutMs))
		{
			if (readInt("webview_nav") == 1)
			{
				return true;
			}
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return false;
	};
	// 等某个读数键等于期望值（每帧跑一帧门控帧 + 5ms sleep，上限 timeoutMs 毫秒）。
	auto waitForValue = [&](char const* key, std::string const& expected, int timeoutMs) -> bool {
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			if (readText(key) == expected)
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	// 抓一帧带捕获 RT 的画到 ImGui 捕获 RT 上，再读回整张像素（判据从这里取点）。
	auto captureFramePixels = [&](std::vector<uint8_t>* out, char const* what) {
		ImageHandle const captureRT = CreateCaptureRT(ctx, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
		runFrame(captureRT);
		bool readbackOk = false;
		*out = ReadbackRGBA(ctx, captureRT, static_cast<uint32_t>(width), static_cast<uint32_t>(height), &readbackOk);
		if (!readbackOk)
		{
			fail("E_WEBVIEW_READBACK", std::string(what) + "：ImGui 捕获 RT 读回失败");
		}
	};
	// 把网页 CSS 坐标换算成 ImGui 主视口坐标（内容区把整张网页纹理拉伸显示；DPI=1 时页面尺寸=480x320）。
	auto cssToImgui = [](cacore::Rect<float> const& rect, long long pageWidth, long long pageHeight, float cssX,
	                     float cssY) -> ImVec2 {
		ImVec2 point(0.0f, 0.0f);
		if (pageWidth <= 0 || pageHeight <= 0)
		{
			return point;
		}
		point.x = rect.x + cssX * rect.width / static_cast<float>(pageWidth);
		point.y = rect.y + cssY * rect.height / static_cast<float>(pageHeight);
		return point;
	};
	auto contentRect = [&](bool* ok) -> cacore::Rect<float> {
		cacore::Rect<float> rect{};
		*ok = ctx.pIMGUIContext->GetSceneViewContentRect(0, &rect);
		return rect;
	};
	// 窗背景判据 = **RGB + alpha 都要对**：实测 (17,17,17,240) —— ImGuiCol_WindowBg = 0.06/0.94
	// 混在 ImGui 自己画的空 dock 节点背景 51 上：15*0.94 + 51*0.06 ≈ 17，alpha = 0.94*255 ≈ 240。
	// 按 tasks 2.1「写死值以实测校准一次后锁定」校准；旧值 (14,14,14) 是 docking 批里"窗背景压在全透明
	// 图像上"的读数，不是本用例取样点。alpha 也进判据：只判 RGB 会把"网页半透明像素"混进来。
	// `static constexpr`（静态存储期）：不捕获的 lambda 里也能直接读，不需要 [&]。
	static constexpr int kWindowBackgroundRgba[4] = { 17, 17, 17, 240 };
	auto isWindowBackground = [](std::array<uint8_t, 4> const& rgba) {
		return rgba[0] == kWindowBackgroundRgba[0] && rgba[1] == kWindowBackgroundRgba[1] &&
		       rgba[2] == kWindowBackgroundRgba[2] && rgba[3] == kWindowBackgroundRgba[3];
	};
	// 空窗（没有纹理）的取样点：窗**中心偏下** —— 标题栏之下、文字行之间，远离边框与缩放手柄。
	// 取样点必须落在窗背景矩形内：窗口很小时贴边取样会拿到窗外的像素（实测踩过）。
	auto windowSamplePoint = [](cacore::Rect<float> const& rect) -> ImVec2 {
		return ImVec2(rect.x + rect.width * 0.5f, rect.y + rect.height * 0.55f);
	};
	// **坐标空间换算**：`IMGUIContext::GetWindowRect` 返回的是 `ImGuiWindow::Pos`（屏幕坐标）。
	// 实测主视口 Pos=(329,358)、窗矩形 (325,354)，换算到本地是 (−4,−4)；而捕获 RT 是**主视口本地
	// 坐标**。所以取样点 / 注入点都必须先减主视口 Pos（`SceneView` 返回的矩形本来就是本地坐标，不用换算）。
	auto toLocal = [](cacore::Rect<float> const& rect) -> cacore::Rect<float> {
		ImVec2 const viewportPos = ImGui::GetMainViewport()->Pos;
		return cacore::Rect<float>{ rect.x - viewportPos.x, rect.y - viewportPos.y, rect.width, rect.height };
	};

	// ---- 交互停留模式（4.2 截图视觉验收用）：`CASCADED_IMGUI_WEBVIEW_HOLD=red|green` ----
	// 只在**不带 --headless** 时生效：先跑到"网页像素已经画进 ImGui 窗"，green 档再经 CDP 注入一次点击、
	// 等页面计数==1 且按钮变绿，然后**停在那一帧画面上**持续渲染（16ms/帧），供 PrintWindow 抓窗
	//（不置前、不抢焦点），直到关窗。这条分支不做判据（判据只在 headless 跑），只核对并打出画面读数。
	if (ctx.headlessFrames == 0)
	{
		std::string const hold = EnvTextA("CASCADED_IMGUI_WEBVIEW_HOLD");
		if (!hold.empty() && hold != "red" && hold != "green")
		{
			fail("E_WEBVIEW_HOLD_VALUE", "未知的 CASCADED_IMGUI_WEBVIEW_HOLD=" + hold + "（只认 red / green）");
		}
		if (!hold.empty())
		{
			if (redNoHost || redNoRuntime)
			{
				fail("E_WEBVIEW_HOLD_VARIANT", "交互停留模式不能与 CASCADED_IMGUI_WEBVIEW_RED 同用（HOLD=" + hold +
				                                   "、RED=" + redVariant + "）");
			}
			if (!waitForReading("webview_nav", 1, 40000))
			{
				fail("E_WEBVIEW_HOLD_NAV", "交互停留：40 秒内导航没完成（webview_error=" + readText("webview_error") +
				                               "）");
			}
			if (!waitForReading("webview_capture_ok", 1, 40000))
			{
				fail("E_WEBVIEW_HOLD_CAPTURE", "交互停留：40 秒内没有抓到网页像素（capture_error=" +
				                                   readText("webview_capture_error") + "）");
			}
			pumpFrames(4);
			bool holdRectOk = false;
			cacore::Rect<float> holdContent = contentRect(&holdRectOk);
			if (!holdRectOk || holdContent.width <= 0.0f || holdContent.height <= 0.0f)
			{
				fail("E_WEBVIEW_HOLD_RECT", "交互停留：C++ 没有记录到非空内容区矩形（webview_rect=" +
				                                readText("webview_rect") + "）");
			}
			// 页面尺寸与按钮矩形都取 ExecuteScriptAsync 的页面真值（独立 oracle），再换算成 ImGui 点。
			std::string const holdPageSize = readText("webview_page_size");
			std::string const holdButtonRect = readText("webview_button_rect");
			long long holdPageW = 0;
			long long holdPageH = 0;
			float holdButtonX = 0.0f;
			float holdButtonY = 0.0f;
			float holdButtonW = 0.0f;
			float holdButtonH = 0.0f;
			{
				char const* const separator = std::strchr(holdPageSize.c_str(), 'x');
				holdPageW = std::strtoll(holdPageSize.c_str(), nullptr, 10);
				holdPageH = separator == nullptr ? 0 : std::strtoll(separator + 1, nullptr, 10);
				if (std::sscanf(holdButtonRect.c_str(), "%f,%f,%f,%f", &holdButtonX, &holdButtonY, &holdButtonW,
				                &holdButtonH) != 4)
				{
					fail("E_WEBVIEW_HOLD_BUTTON", "交互停留：读数里没有按钮矩形（webview_button_rect=" +
					                                  holdButtonRect + "）");
				}
				if (holdPageW <= 0 || holdPageH <= 0)
				{
					fail("E_WEBVIEW_HOLD_PAGE", "交互停留：页面尺寸解析失败（webview_page_size=" + holdPageSize + "）");
				}
			}
			ImVec2 const holdButtonCenter =
				cssToImgui(holdContent, holdPageW, holdPageH, holdButtonX + holdButtonW * 0.5f,
				           holdButtonY + holdButtonH * 0.5f);
			if (hold == "green")
			{
				if (readText("webview_click_count") != "0")
				{
					fail("E_WEBVIEW_HOLD_RESET", "交互停留(green)：注入点击前页面计数不是 0（" +
					                                 readText("webview_click_count") + "）");
				}
				long long const holdCaptureBefore = readInt("webview_capture_ok");
				// 演示点击依赖合成注入：只在这几帧临时打开，点完立刻还给真实鼠标。
				syntheticMouse = true;
				inject.valid = true;
				inject.x = holdButtonCenter.x;
				inject.y = holdButtonCenter.y;
				inject.down = true;
				pumpFrames(2);
				inject.down = false;
				pumpFrames(2);
				syntheticMouse = false;
				// 等页面计数变 1（CDP 注入与 ExecuteScript 是两条异步通道，按计数轮询，最长 15 秒）。
				bool holdClicked = false;
				auto const holdWaitStart = std::chrono::steady_clock::now();
				while (true)
				{
					if (readText("webview_click_count") == "1")
					{
						holdClicked = true;
						break;
					}
					double const elapsedMs =
						std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - holdWaitStart)
							.count();
					if (elapsedMs > 15000.0)
					{
						break;
					}
					runFrame(ImageHandle());
					std::this_thread::sleep_for(std::chrono::milliseconds(16));
				}
				if (!holdClicked)
				{
					fail("E_WEBVIEW_HOLD_CLICK", "交互停留(green)：CDP 点击后页面计数没变 1（" +
					                                 readText("webview_click_count") + "，input_error=" +
					                                 readText("webview_input_error") + "）");
				}
				// 点击之后至少跑满一轮抓窗周期（30 帧）：此刻**在飞**的那次抓窗可能抓的是点击前的画面，
				// 让它先完成，再跑一轮，保证屏上那张纹理一定是"点击后"的像素。
				pumpFrames(40);
				if (readInt("webview_capture_ok") <= holdCaptureBefore)
				{
					fail("E_WEBVIEW_HOLD_CAPTURE2", "交互停留(green)：点击后没有新抓窗（capture_error=" +
					                                    readText("webview_capture_error") + "）");
				}
				pumpFrames(2);
			}
			// 画面核对：从 ImGui 捕获 RT 取样按钮中心（与 headless 判据同一取点方式）。
			std::vector<uint8_t> holdPixels;
			captureFramePixels(&holdPixels, "交互停留");
			std::array<uint8_t, 4> const holdButtonPixel =
				PixelAtRGBA(holdPixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height),
				            holdButtonCenter.x, holdButtonCenter.y);
			if (hold == "green" ? !SameRGBA(holdButtonPixel, { 0, 255, 0 }, 255)
			                    : !SameRGBA(holdButtonPixel, { 255, 0, 0 }, 255))
			{
				fail("E_WEBVIEW_HOLD_PIXEL", "交互停留(" + hold + ")：按钮区 " + DescribeRGBA(holdButtonPixel) +
				                                 "，期望 " + (hold == "green" ? "(0,255,0,255)" : "(255,0,0,255)"));
			}
			CA_LOG("TestImGuiWebViewPanel 交互停留就绪（HOLD={}）：按钮区 {}、点击计数 {}、内容区 ({:.1f},{:.1f} "
			       "{:.1f}x{:.1f})、窗口标题 \"ImGui WebView Spike Test Window\" —— 可用 PrintWindow 抓窗核对"
			       "（蓝底红按钮 / 点击后绿按钮），关窗即结束",
			       hold, DescribeRGBA(holdButtonPixel), readText("webview_click_count"), holdContent.x, holdContent.y,
			       holdContent.width, holdContent.height);
			long long holdHeartbeat = 0;
			while (!window->WindowShouldClose())
			{
				runFrame(ImageHandle());
				std::this_thread::sleep_for(std::chrono::milliseconds(16));
				if ((++holdHeartbeat % 120) == 0)
				{
					CA_LOG("TestImGuiWebViewPanel 交互停留中：帧 {}、捕获 ok/fail/skip={}/{}/{}、点击计数 {}、"
					       "按钮点 {}",
					       readInt("webview_frame"), readInt("webview_capture_ok"), readInt("webview_capture_fail"),
					       readInt("webview_capture_skip"), readText("webview_click_count"),
					       readText("webview_png_button"));
				}
			}
			ctx.pGPUBackend->WaitIdle();
			CA_LOG("TestImGuiWebViewPanel 交互停留结束：窗口已关（HOLD={}）", hold);
			return;
		}
	}

	// ---- 变体：红态①（门控不建 WebView2）----
	if (redNoHost)
	{
		pumpFrames(6);
		if (readInt("webview_controller") != 0 || readInt("webview_display") != 0)
		{
			fail("E_WEBVIEW_RED1_HOST", "红态① 判据要求门控不建 WebView2，实际 controller=" +
			                                std::to_string(readInt("webview_controller")) + "、display=" +
			                                std::to_string(readInt("webview_display")));
		}
		if (readInt("webview_capture_ok") != 0)
		{
			fail("E_WEBVIEW_RED1_CAPTURE", "红态① 不该有任何捕获成功，实际 webview_capture_ok=" +
			                                   std::to_string(readInt("webview_capture_ok")));
		}
		if (readText("webview_capture_ok").empty() || readText("webview_capture_fail").empty() ||
		    readText("webview_capture_skip").empty() || readText("webview_capture_frame").empty())
		{
			fail("E_WEBVIEW_RED1_KEYS", "红态① 缺少捕获计数键（webview_capture_ok/fail/skip/capture_frame 缺一判红）");
		}
		cacore::Rect<float> windowRect{};
		if (!ctx.pIMGUIContext->GetWindowRect("WebView", &windowRect))
		{
			fail("E_WEBVIEW_RED1_WINDOW", "红态① 里 WebView 窗没有被提交（C# 探针没画空窗）");
		}
		std::vector<uint8_t> pixels;
		captureFramePixels(&pixels, "红态①");
		// 捕获帧之后**重读一次**窗矩形（与捕获帧同帧），再换算到捕获 RT 的主视口本地坐标
		//（屏幕坐标直接用会让取样点整段偏移，取到别的窗/节点背景）。
		if (!ctx.pIMGUIContext->GetWindowRect("WebView", &windowRect))
		{
			fail("E_WEBVIEW_RED1_WINDOW", "红态① 里 WebView 窗在捕获帧没有被提交（C# 探针没画空窗）");
		}
		windowRect = toLocal(windowRect);
		// 取样点 = 空窗中心偏下（标题栏之下、文字行留白处）。
		ImVec2 const samplePoint = windowSamplePoint(windowRect);
		std::array<uint8_t, 4> const background = PixelAtRGBA(
			pixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height), samplePoint.x, samplePoint.y);
		// 诊断（红态①的成因要能对着读数看）：窗矩形上的 3×3 网格 + 标题栏一点 + docked 标记。
		for (int gridRow = 0; gridRow < 3; ++gridRow)
		{
			std::string line;
			for (int gridCol = 0; gridCol < 3; ++gridCol)
			{
				float const sampleX = windowRect.x + windowRect.width * (0.12f + 0.38f * static_cast<float>(gridCol));
				float const sampleY = windowRect.y + windowRect.height * (0.12f + 0.38f * static_cast<float>(gridRow));
				line += "(" + std::to_string(static_cast<int>(sampleX)) + "," +
				        std::to_string(static_cast<int>(sampleY)) + ")=" +
				        DescribeRGBA(PixelAtRGBA(pixels, static_cast<uint32_t>(width),
				                                 static_cast<uint32_t>(height), sampleX, sampleY)) + " ";
			}
			CA_LOG("TestImGuiWebViewPanel 红态① 诊断网格 行{}：{}", gridRow, line);
		}
		CA_LOG("TestImGuiWebViewPanel 红态① 诊断：WebView docked={}、标题栏采样 {}、窗矩形 ({:.1f},{:.1f} {:.1f}x{:.1f})",
		       ctx.pIMGUIContext->IsWindowDocked("WebView") ? 1 : 0,
		       DescribeRGBA(PixelAtRGBA(pixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height),
		                                windowRect.x + windowRect.width * 0.5f, windowRect.y + 9.0f)),
		       windowRect.x, windowRect.y, windowRect.width, windowRect.height);
		if (!isWindowBackground(background))
		{
			fail("E_WEBVIEW_RED1_PIXEL", "红态① 的 ImGui 窗区域应等于窗背景 (17,17,17,240)，实际 " +
			                                 DescribeRGBA(background) + "（窗矩形 " +
			                                 std::to_string(windowRect.x) + "," + std::to_string(windowRect.y) + " " +
			                                 std::to_string(windowRect.width) + "x" +
			                                 std::to_string(windowRect.height) + "）");
		}
		CA_LOG("TestImGuiWebViewPanel 红态① 通过：门控不建 WebView2 → ImGui 窗区域 {} = 窗背景 (17,17,17,240)，"
		       "捕获计数 0/0/0（ok/fail/skip）",
		       DescribeRGBA(background));
		SetEnvA("CASCADED_IMGUI_WEBVIEW_PROBE_SHUTDOWN", "1");
		(void)waitForReading("webview_shutdown", 1, 8000);
		CA_LOG("TestImGuiWebViewPanel 红态①：UDF 收尾 = {}", readText("webview_udf_cleanup"));
		return;
	}

	// ---- 变体：运行时缺失自检 ----
	if (redNoRuntime)
	{
		pumpFrames(6);
		std::string const error = readText("webview_error");
		if (error.find("E_WEBVIEW_RUNTIME_MISSING") == std::string::npos)
		{
			fail("E_WEBVIEW_RED_RUNTIME_CODE", "运行时缺失自检没有显式错误码 E_WEBVIEW_RUNTIME_MISSING，实际 webview_error=" +
			                                       (error.empty() ? "（空）" : error));
		}
		if (error.find("CASCADED_IMGUI_WEBVIEW_PROBE_MODE") == std::string::npos)
		{
			fail("E_WEBVIEW_RED_RUNTIME_GATE", "运行时缺失的错误文本没有点名门控名，实际 webview_error=" + error);
		}
		if (readInt("webview_controller") != 0)
		{
			fail("E_WEBVIEW_RED_RUNTIME_CONTROLLER", "运行时缺失时不该建出控制器，实际 webview_controller=" +
			                                            std::to_string(readInt("webview_controller")));
		}
		std::vector<uint8_t> pixels;
		captureFramePixels(&pixels, "运行时缺失");
		cacore::Rect<float> windowRect{};
		if (!ctx.pIMGUIContext->GetWindowRect("WebView", &windowRect))
		{
			fail("E_WEBVIEW_RED_RUNTIME_WINDOW", "运行时缺失时 WebView 窗没有被提交（C# 探针没画空窗）");
		}
		windowRect = toLocal(windowRect);
		ImVec2 const runtimeSamplePoint = windowSamplePoint(windowRect);
		std::array<uint8_t, 4> const background = PixelAtRGBA(
			pixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height), runtimeSamplePoint.x,
			runtimeSamplePoint.y);
		if (!isWindowBackground(background))
		{
			fail("E_WEBVIEW_RED_RUNTIME_PIXEL", "运行时缺失时应是窗背景 (17,17,17,240)（不是静默黑屏/空白），实际 " +
			                                       DescribeRGBA(background) + "（取样点 " +
			                                       std::to_string(runtimeSamplePoint.x) + "," +
			                                       std::to_string(runtimeSamplePoint.y) + "，窗矩形 " +
			                                       std::to_string(windowRect.x) + "," +
			                                       std::to_string(windowRect.y) + " " +
			                                       std::to_string(windowRect.width) + "x" +
			                                       std::to_string(windowRect.height) + "）");
		}
		CA_LOG("TestImGuiWebViewPanel 运行时缺失自检通过：webview_error={}、控制器 0 个、窗区域 {}（不是静默黑屏）",
		       error, DescribeRGBA(background));
		SetEnvA("CASCADED_IMGUI_WEBVIEW_PROBE_SHUTDOWN", "1");
		(void)waitForReading("webview_shutdown", 1, 8000);
		CA_LOG("TestImGuiWebViewPanel 运行时缺失：UDF 收尾 = {}", readText("webview_udf_cleanup"));
		return;
	}

	// ---- 绿态：等宿主导航完成（40 秒上限，spec R1）+ 等到第一张网页像素 ----
	if (!waitForReading("webview_nav", 1, 40000))
	{
		fail("E_WEBVIEW_NAV", "40 秒内没有完成导航：webview_error=" + readText("webview_error") + "；host_error=" +
		                          readText("webview_host_error") + "；capture_error=" +
		                          readText("webview_capture_error"));
	}
	if (!waitForReading("webview_capture_ok", 1, 40000))
	{
		fail("E_WEBVIEW_FIRST_CAPTURE", "40 秒内没有抓到第一张网页像素：capture_error=" +
		                                    readText("webview_capture_error") + "；host_error=" +
		                                    readText("webview_host_error"));
	}
	// 再跑几帧让第一张纹理真的被 SceneView 提交（上传在 Tick、采样在同帧 ImGui pass）。
	pumpFrames(4);
	{
		// 先把整批读数打出来（哪怕后面有断言失败，证据里也留得住这一行）。
		CA_LOG("TestImGuiWebViewPanel 绿态读数：png={}（中心 {}、按钮点 {}）页面={} 按钮矩形={}、捕获 ok/fail/skip={}/{}/{}、"
		       "最后捕获帧={}、子窗={} @ {}",
		       readText("webview_png_size"), readText("webview_png_center"), readText("webview_png_button"),
		       readText("webview_page_size"), readText("webview_button_rect"), readText("webview_capture_ok"),
		       readText("webview_capture_fail"), readText("webview_capture_skip"), readText("webview_capture_frame"),
		       readText("webview_child_class"), readText("webview_child_rect"));
		// spec R1 / design D1：控制器固定 480x320；spec R2：外部纹理 RGBA8 480x320。
		if (readText("webview_png_size") != "480x320")
		{
			fail("E_WEBVIEW_PNG_SIZE", "CapturePreview PNG 尺寸 " + readText("webview_png_size") +
			                               "，spec 写死 480x320（DPI=1；非 1 说明 DPI 缩放进了捕获）");
		}
		if (readText("webview_png_center") != "0,0,255,255")
		{
			fail("E_WEBVIEW_PNG_CENTER", "解码后 PNG 中心 " + readText("webview_png_center") +
			                                 "，spec 写死 (0,0,255,255)（测试页蓝底）");
		}
		if (readText("webview_button_rect") != "20,20,120,60")
		{
			if (!waitForValue("webview_button_rect", "20,20,120,60", 20000))
			{
				fail("E_WEBVIEW_BUTTON_RECT", "ExecuteScript 读到的按钮矩形 " + readText("webview_button_rect") +
				                                  "，spec 写死 20,20,120,60（独立 oracle，不靠像素猜）");
			}
		}
		if (readText("webview_page_size") != "480x320")
		{
			fail("E_WEBVIEW_PAGE_SIZE", "页面视口尺寸 " + readText("webview_page_size") + "，spec/design 写死 480x320");
		}
		// 计数键：缺键判红（spec R2「计数可观测」）。
		if (readText("webview_capture_ok").empty() || readText("webview_capture_fail").empty() ||
		    readText("webview_capture_skip").empty() || readText("webview_capture_frame").empty())
		{
			fail("E_WEBVIEW_CAPTURE_KEYS",
			     "读数文件缺捕获计数键（webview_capture_ok/fail/skip/capture_frame 缺一判红）");
		}
		if (readInt("webview_capture_frame") <= 0)
		{
			fail("E_WEBVIEW_CAPTURE_FRAME", "最后捕获帧号不是正数（" + readText("webview_capture_frame") + "）");
		}
	}
	bool rectOk = false;
	cacore::Rect<float> webViewContent = contentRect(&rectOk);
	if (!rectOk || webViewContent.width <= 0.0f || webViewContent.height <= 0.0f)
	{
		fail("E_WEBVIEW_CONTENT_RECT",
		     "C++ 没有记录到非空的内容区矩形（scene id 0；webview_rect=" + readText("webview_rect") + "）");
	}
	// 重导航/切模式后重新读一次内容区矩形（窗口尺寸不变，但读数必须是当代值而不是上一阶段的）。
	auto refreshContentRect = [&](char const* what) {
		rectOk = false;
		webViewContent = contentRect(&rectOk);
		if (!rectOk || webViewContent.width <= 0.0f || webViewContent.height <= 0.0f)
		{
			fail("E_WEBVIEW_CONTENT_RECT", std::string(what) +
			                                     "：C++ 没有记录到非空的内容区矩形（webview_rect=" +
			                                     readText("webview_rect") + "）");
		}
	};
	long long const pageWidth = std::strtoll(readText("webview_page_size").c_str(), nullptr, 10);
	std::string const pageSizeText = readText("webview_page_size");
	char const* const pageSizeSeparator = std::strchr(pageSizeText.c_str(), 'x');
	long long const pageHeight =
		pageSizeSeparator == nullptr ? 0 : std::strtoll(pageSizeSeparator + 1, nullptr, 10);
	if (pageWidth <= 0 || pageHeight <= 0)
	{
		fail("E_WEBVIEW_PAGE_SIZE", "页面视口尺寸解析失败：" + pageSizeText);
	}
	ImVec2 const buttonCenter = cssToImgui(webViewContent, pageWidth, pageHeight, 80.0f, 50.0f);
	ImVec2 const pageCenter = cssToImgui(webViewContent, pageWidth, pageHeight, 240.0f, 160.0f);
	{
		// 绿态像素：按钮区 = (255,0,0)、底区 = (0,0,255)（spec R2 写死；红态红①/③ 用别的值）。
		std::vector<uint8_t> pixels;
		captureFramePixels(&pixels, "绿态");
		std::array<uint8_t, 4> const button = PixelAtRGBA(pixels, static_cast<uint32_t>(width),
		                                                  static_cast<uint32_t>(height), buttonCenter.x,
		                                                  buttonCenter.y);
		std::array<uint8_t, 4> const background = PixelAtRGBA(pixels, static_cast<uint32_t>(width),
		                                                     static_cast<uint32_t>(height), pageCenter.x,
		                                                     pageCenter.y);
		if (!SameRGBA(button, { 255, 0, 0 }, 255))
		{
			fail("E_WEBVIEW_BUTTON_PIXEL", "绿态按钮区 " + DescribeRGBA(button) + "，期望 (255,0,0,255)（内容区 " +
			                                  std::to_string(webViewContent.x) + "," +
			                                  std::to_string(webViewContent.y) + " " +
			                                  std::to_string(webViewContent.width) + "x" +
			                                  std::to_string(webViewContent.height) + "、注入点 " +
			                                  std::to_string(buttonCenter.x) + "," + std::to_string(buttonCenter.y) +
			                                  "）");
		}
		if (!SameRGBA(background, { 0, 0, 255 }, 255))
		{
			fail("E_WEBVIEW_BACKGROUND_PIXEL", "绿态底区 " + DescribeRGBA(background) + "，期望 (0,0,255,255)");
		}
		CA_LOG("TestImGuiWebViewPanel 绿态像素通过：按钮区 {}、底区 {}（内容区 ({:.1f},{:.1f} {:.1f}x{:.1f})）",
		       DescribeRGBA(button), DescribeRGBA(background), webViewContent.x, webViewContent.y,
		       webViewContent.width, webViewContent.height);
	}

	// ---- 只移动不点击（spec R3「只移动不变色」：防「只转发 move 假绿」）----
	{
		long long const countBefore = readInt("webview_click_count");
		long long const moveBefore = readInt("webview_forward_move");
		long long const downBefore = readInt("webview_forward_down");
		inject.valid = true;
		inject.x = buttonCenter.x;
		inject.y = buttonCenter.y;
		inject.down = false;
		inject.wheel = 0;
		pumpFrames(8);
		if (readInt("webview_hovered") != 1)
		{
			fail("E_WEBVIEW_HOVER", "鼠标落在内容区里却 hovered=" + std::to_string(readInt("webview_hovered")) +
			                            "（内容区 " + std::to_string(webViewContent.x) + "," +
			                            std::to_string(webViewContent.y) + " " +
			                            std::to_string(webViewContent.width) + "x" +
			                            std::to_string(webViewContent.height) + "、注入点 " +
			                            std::to_string(buttonCenter.x) + "," + std::to_string(buttonCenter.y) + "）");
		}
		if (readInt("webview_forward_move") <= moveBefore)
		{
			fail("E_WEBVIEW_MOVE_FORWARD", "悬停时没有注入 mouseMoved（forward_move " +
			                                   std::to_string(moveBefore) + " → " +
			                                   std::to_string(readInt("webview_forward_move")) + "，input_error=" +
			                                   readText("webview_input_error") + "）");
		}
		if (readInt("webview_forward_down") != downBefore)
		{
			fail("E_WEBVIEW_MOVE_DOWN", "没按下却注入了 mousePressed（forward_down " +
			                                std::to_string(downBefore) + " → " +
			                                std::to_string(readInt("webview_forward_down")) + "）");
		}
		if (readInt("webview_click_count") != countBefore)
		{
			fail("E_WEBVIEW_MOVE_CLICK", "只转发移动却让页面点击计数变了（" + std::to_string(countBefore) + " → " +
			                                 std::to_string(readInt("webview_click_count")) + "）");
		}
		std::vector<uint8_t> pixels;
		captureFramePixels(&pixels, "只移动不点击");
		std::array<uint8_t, 4> const button = PixelAtRGBA(pixels, static_cast<uint32_t>(width),
		                                                  static_cast<uint32_t>(height), buttonCenter.x,
		                                                  buttonCenter.y);
		if (!SameRGBA(button, { 255, 0, 0 }, 255))
		{
			fail("E_WEBVIEW_MOVE_PIXEL", "只移动不点击后按钮区 " + DescribeRGBA(button) +
			                                "，期望仍 (255,0,0,255)（hover 无样式，防「只转发 move 假绿」）");
		}
		CA_LOG("TestImGuiWebViewPanel 只移动不点击通过：hovered=1、forward_move {} → {}、点击计数仍 {}、按钮仍 {}",
		       moveBefore, readInt("webview_forward_move"), readInt("webview_click_count"), DescribeRGBA(button));
	}

	// ---- 点击（按 ExecuteScript 读到的按钮中心注入按下 + 释放）----
	long long releaseFrame = 0;
	{
		long long const downBefore = readInt("webview_forward_down");
		long long const upBefore = readInt("webview_forward_up");
		inject.down = true;
		pumpFrames(2);
		inject.down = false;
		pumpFrames(2);
		// 释放那一帧之后，探针会排一次页面握手与一次抓窗；这里记住"释放已发生"的帧号，
		// 后续只认这之后完成的新读数（否则会被点击之前的旧值骗过）。
		releaseFrame = readInt("webview_frame");
		if (readInt("webview_forward_down") <= downBefore || readInt("webview_forward_up") <= upBefore)
		{
			fail("E_WEBVIEW_CLICK_FORWARD", "点击没有完整注入网页（forward_down " +
			                                   std::to_string(downBefore) + "→" +
			                                   std::to_string(readInt("webview_forward_down")) + "、forward_up " +
			                                   std::to_string(upBefore) + "→" +
			                                   std::to_string(readInt("webview_forward_up")) + "、input_error=" +
			                                   readText("webview_input_error") + "）");
		}
		// 等页面点击计数变 1：CDP 注入与 ExecuteScriptAsync 是两条异步通道，谁先完成不保证 ——
		// 按"计数变 1"轮询（最长 15 秒），别把竞态读成"注入失败"。页面在这一步之前是初值（计数 0、
		// 只移动那一步已断言过仍是 0），所以"变 1"只可能来自这次点击。
		bool clicked = false;
		auto const clickWaitStart = std::chrono::steady_clock::now();
		while (true)
		{
			if (readText("webview_click_count") == "1")
			{
				clicked = true;
				break;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - clickWaitStart).count();
			if (elapsedMs > 15000.0)
			{
				break;
			}
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		if (!clicked)
		{
			// 注入不响应（旧 U1' 的同类判据，现在是 CDP 版）：坐标已确认命中按钮（注入点 = 按
			// ExecuteScript 读到的按钮中心换算，hovered=1，mousePressed/mouseReleased 都发出去了），
			// 但页面点击计数不变 —— 报主循环，不静默降级。
			fail("E_WEBVIEW_U1",
			     "CDP Input.dispatchMouseEvent 注入无响应：坐标已确认命中按钮（注入点 " +
			         std::to_string(buttonCenter.x) + "," + std::to_string(buttonCenter.y) +
			         "、hovered=" + std::to_string(readInt("webview_hovered")) + "、forward_down=" +
			         std::to_string(readInt("webview_forward_down")) + "、forward_up=" +
			         std::to_string(readInt("webview_forward_up")) + "、input_error=" +
			         readText("webview_input_error") + "），但页面点击计数仍 " + readText("webview_click_count") +
			         "（script_frame=" + readText("webview_script_frame") + "、释放帧 " +
			         std::to_string(releaseFrame) + "）—— 报主循环议其它注入通道，不静默降级");
		}
		CA_LOG("TestImGuiWebViewPanel 点击注入通过：页面点击计数 = {}（释放帧 {}）、forward_down/up = {}/{}",
		       readText("webview_click_count"), releaseFrame, readInt("webview_forward_down"),
		       readInt("webview_forward_up"));
	}
	// 点击后的像素：按钮区必须变绿（抓窗每 30 帧一轮，跑满一轮保证点击后完成的抓窗一定是新内容）。
	{
		long long const captureOkBefore = readInt("webview_capture_ok");
		pumpFrames(45);
		if (readInt("webview_capture_ok") <= captureOkBefore)
		{
			fail("E_WEBVIEW_CLICK_CAPTURE", "点击后 45 帧内没有新的抓窗完成（webview_capture_ok " +
			                                    std::to_string(captureOkBefore) + " → " +
			                                    std::to_string(readInt("webview_capture_ok")) + "，capture_error=" +
			                                    readText("webview_capture_error") + "）");
		}
		std::vector<uint8_t> pixels;
		captureFramePixels(&pixels, "点击后");
		std::array<uint8_t, 4> const button = PixelAtRGBA(pixels, static_cast<uint32_t>(width),
		                                                  static_cast<uint32_t>(height), buttonCenter.x,
		                                                  buttonCenter.y);
		if (!SameRGBA(button, { 0, 255, 0 }, 255))
		{
			fail("E_WEBVIEW_CLICK_PIXEL", "点击后按钮区 " + DescribeRGBA(button) + "，期望 (0,255,0,255)");
		}
		CA_LOG("TestImGuiWebViewPanel 点击后像素通过：按钮区 = {}（绿色 = 网页 click 处理真的跑了）",
		       DescribeRGBA(button));
	}

	// ---- 非悬停不转发（spec R3「其它窗点击计数不变」）----
	{
		// 切到 other-window：行为与绿态相同（不重载页面），只多画一个 `Inspector` 对照窗 ——
		// 这样像素判据阶段没有第二个窗遮住 WebView 浮窗的采样点。
		SetEnvA("CASCADED_IMGUI_WEBVIEW_PROBE_MODE", "other-window");
		pumpFrames(6);
		if (readText("webview_mode") != "other-window")
		{
			fail("E_WEBVIEW_OTHER_MODE", "模式没有切到 other-window（webview_mode=" + readText("webview_mode") + "）");
		}
		if (readInt("webview_nav") != 1)
		{
			fail("E_WEBVIEW_OTHER_NAV", "other-window 不该重载页面，却读到 nav=" +
			                                std::to_string(readInt("webview_nav")));
		}
		if (readInt("webview_click_count") != 1)
		{
			fail("E_WEBVIEW_OTHER_RESET", "切到 other-window 不该重置页面，点击计数变成 " +
			                                  readText("webview_click_count") + "（期望仍 1）");
		}
		cacore::Rect<float> inspectorRect{};
		if (!ctx.pIMGUIContext->GetWindowRect("Inspector", &inspectorRect))
		{
			fail("E_WEBVIEW_INSPECTOR", "Inspector 窗没有被提交（C# 探针没画对照窗）");
		}
		// 注入点要跟 `io.MousePos` / C# 探针的 hovered 判据同一个坐标空间：屏幕坐标 → 主视口本地。
		inspectorRect = toLocal(inspectorRect);
		// 在 Inspector 窗内找一个**落在 WebView 内容区之外**的点（两个矩形重叠时 ImGui 里鼠标可能同时
		// 命中两个窗，这里必须取内容区之外，否则测的是"悬停转发"而不是"非悬停不转发"）。
		ImVec2 const candidates[] = {
			ImVec2(inspectorRect.x + inspectorRect.width * 0.1f, inspectorRect.y + inspectorRect.height * 0.5f),
			ImVec2(inspectorRect.x + inspectorRect.width * 0.1f, inspectorRect.y + inspectorRect.height * 0.2f),
			ImVec2(inspectorRect.x + inspectorRect.width * 0.5f, inspectorRect.y + inspectorRect.height * 0.85f),
			ImVec2(inspectorRect.x + inspectorRect.width * 0.9f, inspectorRect.y + inspectorRect.height * 0.9f),
		};
		ImVec2 otherPoint(0.0f, 0.0f);
		bool found = false;
		for (ImVec2 const& candidate : candidates)
		{
			bool const insideWebView = candidate.x >= webViewContent.x && candidate.y >= webViewContent.y &&
			                           candidate.x < webViewContent.x + webViewContent.width &&
			                           candidate.y < webViewContent.y + webViewContent.height;
			if (!insideWebView)
			{
				otherPoint = candidate;
				found = true;
				break;
			}
		}
		if (!found)
		{
			fail("E_WEBVIEW_OTHER_POINT", "Inspector 窗与 WebView 内容区完全重叠，找不到「其它窗」注入点"
			                                  "（Inspector " + std::to_string(inspectorRect.x) + "," +
			                                  std::to_string(inspectorRect.y) + " " +
			                                  std::to_string(inspectorRect.width) + "x" +
			                                  std::to_string(inspectorRect.height) + "；WebView " +
			                                  std::to_string(webViewContent.x) + "," +
			                                  std::to_string(webViewContent.y) + " " +
			                                  std::to_string(webViewContent.width) + "x" +
			                                  std::to_string(webViewContent.height) + "）");
		}
		long long const countBefore = readInt("webview_click_count");
		long long const downBefore = readInt("webview_forward_down");
		long long const skipBefore = readInt("webview_forward_skip");
		inject.x = otherPoint.x;
		inject.y = otherPoint.y;
		inject.down = false;
		pumpFrames(3);
		inject.down = true;
		pumpFrames(2);
		inject.down = false;
		pumpFrames(3);
		if (readInt("webview_hovered") != 0)
		{
			fail("E_WEBVIEW_OTHER_HOVER", "鼠标在其它 ImGui 窗上却报 hovered=" +
			                                  std::to_string(readInt("webview_hovered")));
		}
		if (readInt("webview_forward_down") != downBefore)
		{
			fail("E_WEBVIEW_OTHER_FORWARD", "非悬停仍然把按下转发进了网页（forward_down " +
			                                    std::to_string(downBefore) + " → " +
			                                    std::to_string(readInt("webview_forward_down")) + "）");
		}
		if (readInt("webview_forward_skip") <= skipBefore)
		{
			fail("E_WEBVIEW_OTHER_SKIP", "非悬停没有记 skip（forward_skip " + std::to_string(skipBefore) + " → " +
			                                 std::to_string(readInt("webview_forward_skip")) + "）");
		}
		// 等一次"点击帧之后完成"的自主页面握手（30 帧一轮）再读计数，证明「没有新点击」是页面真值，
		// 不是读数文件里点击之前的旧值。
		long long const otherFrame = readInt("webview_frame");
		if (!waitForReading("webview_script_frame", otherFrame + 2, 20000))
		{
			fail("E_WEBVIEW_OTHER_SCRIPT", "其它窗点击后页面握手读数没有刷新（script_frame 停在 " +
			                                   readText("webview_script_frame") + "，点击帧 " +
			                                   std::to_string(otherFrame) + "）");
		}
		if (readInt("webview_click_count") != countBefore)
		{
			fail("E_WEBVIEW_OTHER_CLICK", "在其它 ImGui 窗上点击后页面点击计数变了（" + std::to_string(countBefore) +
			                                  " → " + std::to_string(readInt("webview_click_count")) + "）");
		}
		CA_LOG("TestImGuiWebViewPanel 非悬停不转发通过：注入点 ({:.1f},{:.1f})、hovered=0、forward_down 不变、"
		       "点击计数仍 {}",
		       otherPoint.x, otherPoint.y, readInt("webview_click_count"));
	}

	// ---- 红态②：不转发（no-forward）⇒ 点击计数 0 且按钮仍红 ----
	{
		long long const captureBefore = readInt("webview_capture_ok");
		SetEnvA("CASCADED_IMGUI_WEBVIEW_PROBE_MODE", "no-forward");
		// 模式切换会重新导航（新文档：计数/按钮色回到初值）—— 等导航真的走完一轮 + 新页面第一张像素。
		if (!waitForRenavigation(40000))
		{
			fail("E_WEBVIEW_RED2_NAV", "红态② 重新导航没有完成：webview_error=" + readText("webview_error"));
		}
		if (!waitForReading("webview_capture_ok", captureBefore + 1, 40000))
		{
			fail("E_WEBVIEW_RED2_CAPTURE", "红态② 重新导航后没有新捕获：capture_error=" +
			                                   readText("webview_capture_error"));
		}
		pumpFrames(6);
		if (readText("webview_button_rect") != "20,20,120,60")
		{
			fail("E_WEBVIEW_RED2_PAGE", "红态② 页面不是测试页（按钮矩形 " + readText("webview_button_rect") + "）");
		}
		if (readInt("webview_click_count") != 0)
		{
			// 重新导航后页面计数必须回 0；握手是异步的，给足一轮（最长 20 秒）再判。
			if (!waitForValue("webview_click_count", "0", 20000))
			{
				fail("E_WEBVIEW_RED2_RESET", "红态② 重新导航后点击计数不是 0（" + readText("webview_click_count") + "）");
			}
		}
		long long const downBefore = readInt("webview_forward_down");
		inject.valid = true;
		inject.x = buttonCenter.x;
		inject.y = buttonCenter.y;
		inject.down = true;
		pumpFrames(2);
		inject.down = false;
		pumpFrames(2);
		long long const red2Frame = readInt("webview_frame");
		if (!waitForReading("webview_script_frame", red2Frame + 2, 20000))
		{
			fail("E_WEBVIEW_RED2_SCRIPT", "红态② 点击后页面握手没有刷新（script_frame 停在 " +
			                                  readText("webview_script_frame") + "，点击帧 " +
			                                  std::to_string(red2Frame) + "）");
		}
		if (readInt("webview_forward_down") != downBefore)
		{
			fail("E_WEBVIEW_RED2_FORWARDED", "红态② 的构造要求不转发，实际转发了按下（forward_down " +
			                                     std::to_string(downBefore) + " → " +
			                                     std::to_string(readInt("webview_forward_down")) + "）");
		}
		if (readInt("webview_click_count") != 0)
		{
			fail("E_WEBVIEW_RED2_COUNT", "红态② 不转发却让点击计数变成 " + readText("webview_click_count") +
			                                 "（期望 0）—— 这条红态构造不成立，绿态判据也就不可信");
		}
		std::vector<uint8_t> pixels;
		refreshContentRect("红态②");
		captureFramePixels(&pixels, "红态②");
		std::array<uint8_t, 4> const button = PixelAtRGBA(pixels, static_cast<uint32_t>(width),
		                                                  static_cast<uint32_t>(height), buttonCenter.x,
		                                                  buttonCenter.y);
		if (!SameRGBA(button, { 255, 0, 0 }, 255))
		{
			fail("E_WEBVIEW_RED2_PIXEL", "红态② 按钮区 " + DescribeRGBA(button) + "，期望仍 (255,0,0,255)");
		}
		CA_LOG("TestImGuiWebViewPanel 红态② 通过：不转发 → 点击计数 0、按钮仍 {}、forward_down 不变（{}）",
		       DescribeRGBA(button), std::to_string(downBefore));
	}

	// ---- 红态③：显式白底负控页 ⇒ 区域 = 空白白 (255,255,255) ≠ 测试页蓝 ----
	{
		long long const captureBefore = readInt("webview_capture_ok");
		SetEnvA("CASCADED_IMGUI_WEBVIEW_PROBE_MODE", "blank");
		if (!waitForRenavigation(40000))
		{
			fail("E_WEBVIEW_RED3_NAV", "红态③ 白底负控页导航没有完成：webview_error=" + readText("webview_error"));
		}
		if (!waitForReading("webview_capture_ok", captureBefore + 1, 40000))
		{
			fail("E_WEBVIEW_RED3_CAPTURE", "红态③ 白底负控页没有新捕获：capture_error=" +
			                                   readText("webview_capture_error"));
		}
		pumpFrames(6);
		if (readText("webview_button_rect") != "none")
		{
			if (!waitForValue("webview_button_rect", "none", 20000))
			{
				fail("E_WEBVIEW_RED3_BUTTON", "白底负控页里竟然读到按钮（webview_button_rect=" +
				                                  readText("webview_button_rect") + "）");
			}
		}
		if (readText("webview_png_center") != "255,255,255,255")
		{
			if (!waitForValue("webview_png_center", "255,255,255,255", 20000))
			{
				fail("E_WEBVIEW_RED3_PNG", "白底负控页解码后中心 " + readText("webview_png_center") +
				                               "，期望 (255,255,255,255)（显式白底，与浏览器色彩方案无关）");
			}
		}
		std::vector<uint8_t> pixels;
		refreshContentRect("红态③");
		captureFramePixels(&pixels, "红态③");
		ImVec2 const center = cssToImgui(webViewContent, pageWidth, pageHeight, 240.0f, 160.0f);
		std::array<uint8_t, 4> const blank = PixelAtRGBA(pixels, static_cast<uint32_t>(width),
		                                                 static_cast<uint32_t>(height), center.x, center.y);
		if (!SameRGBA(blank, { 255, 255, 255 }, 255))
		{
			fail("E_WEBVIEW_RED3_PIXEL", "红态③ 白底负控页区域 " + DescribeRGBA(blank) +
			                                 "，期望 (255,255,255,255) ≠ 测试页蓝 (0,0,255)");
		}
		CA_LOG("TestImGuiWebViewPanel 红态③ 通过：白底负控页区域 = {}（空白白，≠ 测试页蓝）—— 像素确实来自网页",
		       DescribeRGBA(blank));
	}

	// ---- 收尾：关控制器 + UDF 残留检查（design D1；临时目录用后清理检查）----
	{
		SetEnvA("CASCADED_IMGUI_WEBVIEW_PROBE_SHUTDOWN", "1");
		if (!waitForReading("webview_shutdown", 1, 20000))
		{
			fail("E_WEBVIEW_SHUTDOWN", "设置 PROBE_SHUTDOWN=1 后 20 秒内没有关掉控制器");
		}
		std::string const udfPath = readText("webview_udf_path");
		if (udfPath.empty() || udfPath == "-")
		{
			fail("E_WEBVIEW_UDF_PATH", "读数里没有 WebView2 用户数据目录路径（MUST 在统一临时根下的 cascaded-imgui-webview-spike）");
		}
		std::string const expected =
			(cacore::CascadedTemp::Root() / "cascaded-imgui-webview-spike").string();
		if (udfPath != expected)
		{
			fail("E_WEBVIEW_UDF_VALUE", "WebView2 用户数据目录 " + udfPath + "，spec 写死 " + expected);
		}
		CA_LOG("TestImGuiWebViewPanel 收尾：UDF {} 的清理结果 = {}", udfPath, readText("webview_udf_cleanup"));
	}
	CA_LOG("TestImGuiWebViewPanel 通过：网页像素经 CapturePreview+纯 C# 解码+外部纹理进了 ImGui 窗（按钮区/底区写死色），"
	       "CDP 点击注入让页面计数==1 且按钮变绿，只移动不变色，非悬停不注入，不注入/白底负控页/无宿主三红态互异");
}

// ---- TestImGuiAssetBrowser（imgui-asset-browser 1.1 / 2.1 / 3.1 的验收用例）----
//
// **独立进程用例**（与 TestImGuiWebViewPanel 同一理由：`IMGUIContext` 的 ImGui 上下文只初始化一次 +
// 门控帧路径独占；且编辑器服务是进程级一次性状态机），不进全量顺序跑。
//
// 跑法：`GPUBackendTester.exe --backend vulkan --test TestImGuiAssetBrowser --headless 8`
//
// 覆盖：
//   1.1 仅后端模式：`CASCADED_EDITOR_SHELL=off` 起服务 —— 窗口计数不增（无壳窗）、读数 state=running 且
//       shell=off、objects=0、controller/nav/dockController/dockNav 全 0；HTTP /assets.html 200、
//       WS list-assets 返回真实工程内容及库模块。
//   2.1 资产浏览器窗：`asset_nav=1`、`asset_controller=1`、`asset_display=1`、内容区非空、页面 480x320；
//       oracle 顶层目录含 Shaders/Game/Images/Models、总数及 summary 与服务端清单一致、常规目录全展开
//       （details.open 全 1、可见行 30；32 个模块行在默认折叠的库目录里，不计入可见）；
//       计数键 `asset_capture_ok/fail/skip` 与 `webview_capture_ok/fail/skip` 都在（缺键判红）。
//   3.1 可点树（完整转发链）：按 oracle 的 Shaders summary 矩形 → 换算 ImGui 内容区坐标 → io 鼠标注入 →
//       探针 CDP 转发 ⇒ details.open true→false 且可见行 30→6（forward_down/up 增量 > 0；库目录默认折叠，
//       模块行不参与可见计数）；临时 fixture 根
//       （镜像结构）写 `Shaders/__probe__.slang` → 点刷新 → 条目 3→4（重列+广播端到端），删除 → 点刷新 →
//       回到 3；fixture 全在统一临时根下（仓库 CAResources 只读）。
//
// 红态变体（各单独跑一次；"通过" = 红态被正确判出来，读数进 evidence）：
//   `CASCADED_IMGUI_ASSET_BROWSER_RED=no-service` → 红①：无服务 ⇒ 导航失败 + 命名错误码
//                                                   `E_ASSETBROWSER_NAV_FAILED`（不是静默空窗）；
//   `CASCADED_IMGUI_ASSET_BROWSER_RED=nav-503`    → 红①附：503 自检页 ⇒ 宿主必须把 5xx 当失败
//                                                   （只判 IsSuccess 的旧实现会把错误页当成功：nav=1）；
//   `CASCADED_IMGUI_ASSET_BROWSER_RED=blank`      → 红③：显式白底页 ⇒ 区域像素=(255,255,255,255)
//                                                   且 oracle 读不到目录名（双条件）；
//   `CASCADED_IMGUI_ASSET_BROWSER_RED=no-forward` → 红②：不转发 ⇒ 点击后 details.open 不变。
// 1.1 门控红态（产品侧构造器，跑绿态用例应判红并点名）：
//   `CASCADED_EDITOR_SHELL_SELFTEST=ignore-off`    → off 仍建壳 ⇒ 窗口计数/controller 判红；
//   `CASCADED_EDITOR_SHELL_SELFTEST=stay-starting` → 就绪读数退回旧判据 ⇒ state=starting 判红。
//
// 交互 HOLD（4.2 截图视觉验收用，不带 --headless）：`CASCADED_IMGUI_ASSET_BROWSER_HOLD=1` 时跑到真实
// 资产树显示后停在那一帧持续渲染（16ms/帧），PrintWindow 抓窗核对，关窗结束。
namespace
{
	// 资产树 oracle 的 `名字=值` 列表（`|` 分隔）：取某名字的整数值，找不到返回 -1。
	int AssetListFlag(std::string const& list, std::string const& name)
	{
		std::size_t start = 0;
		while (start <= list.size())
		{
			std::size_t const end = list.find('|', start);
			std::string const item = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
			std::size_t const eq = item.find('=');
			if (eq != std::string::npos && item.substr(0, eq) == name)
			{
				return std::atoi(item.c_str() + eq + 1);
			}
			if (end == std::string::npos)
			{
				break;
			}
			start = end + 1;
		}
		return -1;
	}

	// Reveal the row first, then let the native click (and its open-state assertion) exercise input.
	constexpr char kRevealShadersRow[] = R"JS((()=>{
		const row = document.querySelector('details[data-path="Shaders"] > summary');
		if (!row) return 'missing';
		row.scrollIntoView({block:'center', behavior:'instant'});
		const r = row.getBoundingClientRect();
		if (!row.contains(document.elementFromPoint(r.x+r.width/2, r.y+r.height/2))) return 'clipped';
		return [r.x,r.y,r.width,r.height].join(',');
	})())JS";

	// `名字=l,t,w,h` 列表：取某名字的矩形。
	bool AssetListRect(std::string const& list, std::string const& name, float* x, float* y, float* width,
	                   float* height)
	{
		std::size_t start = 0;
		while (start <= list.size())
		{
			std::size_t const end = list.find('|', start);
			std::string const item = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
			std::size_t const eq = item.find('=');
			if (eq != std::string::npos && item.substr(0, eq) == name)
			{
				return std::sscanf(item.c_str() + eq + 1, "%f,%f,%f,%f", x, y, width, height) == 4;
			}
			if (end == std::string::npos)
			{
				break;
			}
			start = end + 1;
		}
		return false;
	}

	// `a|b|c` 列表是否含某个名字（逐字相等，不做子串匹配）。
	bool AssetListHas(std::string const& list, std::string const& name)
	{
		if (list.empty() || list == "-")
		{
			return false;
		}
		std::size_t start = 0;
		while (start <= list.size())
		{
			std::size_t const end = list.find('|', start);
			std::string const item = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
			if (item == name)
			{
				return true;
			}
			if (end == std::string::npos)
			{
				break;
			}
			start = end + 1;
		}
		return false;
	}
}

void TestImGuiAssetBrowser(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		CA_LOG("[TestImGuiAssetBrowser 失败] {}: {}", code, detail.c_str());
		throw std::runtime_error(code);
	};

	// ---- 0. 环境清理 + 两条读数文件 + 临时 fixture 根 ----
	struct ImGuiAssetBrowserEnvGuard
	{
		// 临时 fixture 根（用例开始时建、结束时 remove_all）：写测试只在统一临时根里，仓库 CAResources 只读。
		std::filesystem::path workspacePath;
		// 探针读数文件（统一临时根下）：用例结束删掉，不留临时文件。
		std::filesystem::path readingsPath;
		~ImGuiAssetBrowserEnvGuard()
		{
			for (char const* name : { "CASCADED_EDITOR", "CASCADED_EDITOR_SHELL", "CASCADED_EDITOR_SHELL_SELFTEST",
				// editor-imgui-shell：UI 门控 / 捕获间隔（透传用例也清，避免外部残留改变编辑器模式）。
				"CASCADED_EDITOR_UI", "CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL",
				"CASCADED_EDITOR_PORT", "CASCADED_EDITOR_READINGS_FILE", "CASCADED_EDITOR_STOP",
				"CASCADED_EDITOR_SELFTEST", "CASCADED_EDITOR_SOURCE_DISPLAY", "CASCADED_EDITOR_PROJECT_ROOT",
				"CASCADED_EDITOR_WEBVIEW2_DATA", "CASCADED_EDITOR_PANEL_WIDTH", "CASCADED_EDITOR_DOCK_HEIGHT",
				"CASCADED_IMGUI_DOCKING_FRAME", "CASCADED_IMGUI_DOCKING_FRAME_INDEX",
				"CASCADED_IMGUI_DOCKING_TRACE", "CASCADED_IMGUI_DOCKING_PROBE",
				"CASCADED_IMGUI_ASSET_BROWSER", "CASCADED_IMGUI_ASSET_BROWSER_MODE",
				"CASCADED_IMGUI_ASSET_BROWSER_MOUSE", "CASCADED_IMGUI_ASSET_BROWSER_MOUSE_BUTTON",
				"CASCADED_IMGUI_ASSET_BROWSER_MOUSE_WHEEL", "CASCADED_IMGUI_ASSET_BROWSER_SHUTDOWN",
				"CASCADED_IMGUI_ASSET_BROWSER_RED", "CASCADED_IMGUI_ASSET_BROWSER_HOLD",
				"CASCADED_IMGUI_CJK_FONT",
				// editor-agent-control 1.1：agent 门控与进程内通道的四个变量（门控默认关，
				// 残留会让后续用例的 agent 命令意外可用；通道变量残留会留下待处理旗标）。
				"CASCADED_EDITOR_AGENT", "CASCADED_AGENT_REQUEST_ID", "CASCADED_AGENT_READY",
				"CASCADED_AGENT_TICK" })
			{
				::SetEnvironmentVariableA(name, nullptr);
			}
			if (!workspacePath.empty())
			{
				std::error_code ignored;
				std::filesystem::remove_all(workspacePath, ignored);
			}
			if (!readingsPath.empty())
			{
				std::error_code ignored;
				std::filesystem::remove(readingsPath, ignored);
			}
		}
	} envGuard;

	std::string const redVariant = EnvTextA("CASCADED_IMGUI_ASSET_BROWSER_RED");
	if (!redVariant.empty() && redVariant != "no-service" && redVariant != "nav-503" && redVariant != "blank" &&
	    redVariant != "no-forward")
	{
		fail("E_ASSETBROWSER_RED_VALUE", "未知的红态变体 CASCADED_IMGUI_ASSET_BROWSER_RED=" + redVariant +
			"（只认 no-service / nav-503 / blank / no-forward）");
	}
	std::string const probeMode = redVariant.empty() ? "green" : redVariant;
	bool const needsService = redVariant.empty() || redVariant == "no-forward" || redVariant == "blank";
	// 服务端口新选 18490（避开既有 18390-18396 与 18397-18399；低于动态端口起点 49152）。
	int const port = 18490;

	// 统一临时根（temp-dirs-to-workspace 2.2）：fixture 的根与断言都以解析出的临时根为准。
	std::filesystem::path const tmpRoot = cacore::CascadedTemp::Root();
	std::filesystem::path const workspace = tmpRoot / "CascadedImGuiAssetBrowser";
	// 交给守卫：用例结束（含异常路径）remove_all，临时 fixture 不留在临时根里。
	envGuard.workspacePath = workspace;
	std::filesystem::path const fixtureProjectRoot = workspace / "project";
	std::filesystem::path const fixtureContentRoot = fixtureProjectRoot / "CAResources";
	std::filesystem::path const fixtureResourceRoot = fixtureProjectRoot / "CAAssets";
	std::filesystem::path const realProjectRoot = std::filesystem::path(ctx.resourcePath).parent_path();
	std::filesystem::path const realResourceRoot = std::filesystem::path(ctx.assetPath);
	std::error_code filesystemError;
	std::filesystem::remove_all(workspace, filesystemError);
	for (char const* relative : { "Game/GameEntry.cs", "Shaders/Preset.slang", "Images/Preset.png" })
	{
		std::filesystem::path const fullPath = fixtureContentRoot / relative;
		std::filesystem::create_directories(fullPath.parent_path(), filesystemError);
		std::ofstream out(fullPath, std::ios::binary | std::ios::trunc);
		if (!out)
		{
			fail("E_ASSETBROWSER_FIXTURE", std::string("写临时 fixture 失败：") + fullPath.string());
		}
		char const payload[8] = { 'f', 'i', 'x', 't', 'u', 'r', 'e', '\n' };
		out.write(payload, static_cast<std::streamsize>(sizeof(payload)));
		out.close();
	}
	std::filesystem::create_directories(fixtureResourceRoot, filesystemError);
	// fixture 必须落在解析出的临时根下（写测试不碰仓库 CAResources；判据见 3.1 的收尾断言）。
	if (workspace.string().rfind(tmpRoot.string(), 0) != 0)
	{
		fail("E_ASSETBROWSER_FIXTURE_ROOT", "临时 fixture 根不在解析出的临时根（" + tmpRoot.string() + "）下：" + workspace.string());
	}

	std::filesystem::path const readings = tmpRoot / "cascaded_imguibrowser_readings.txt";
	envGuard.readingsPath = readings;
	{
		std::error_code ignored;
		std::filesystem::remove(readings, ignored);
	}
	std::filesystem::create_directories("test_output");
	char const* const editorReadingsPath = "test_output/imgui_asset_browser_editor.txt";
	{
		std::error_code ignored;
		std::filesystem::remove(editorReadingsPath, ignored);
	}

	// ---- 1. 编辑器（仅后端模式）+ 资产浏览器探针门控 ----
	if (ctx.pIMGUIContext == nullptr)
	{
		fail("E_ASSETBROWSER_CONTEXT", "IMGUIContext 取不到");
	}
	cs_script::IScriptHost* host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (host == nullptr || !host->IsAvailable())
	{
		fail("E_ASSETBROWSER_HOST", "IScriptHost 取不到或托管侧不可用");
	}
	if (needsService)
	{
		::SetEnvironmentVariableA("CASCADED_EDITOR", "1");
	}
	else
	{
		::SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);
	}
	// 1.1：仅后端模式（不建 WebView2 壳；监听/协议/源显示照常）。
	::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL", "off");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", std::to_string(port).c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", editorReadingsPath);
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", nullptr);
	// 显示判据口径：SOURCE_DISPLAY=on（含源码和 source-omitted）。
	::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", "on");
	// 真实工程根（只读显示）；资源根给真实的 CAAssets（shLib 在那里，源显示注册要能读到它）。
	::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", realProjectRoot.string().c_str());
	if (needsService)
	{
		ctx.pResourceManagingSystem->SetResourceRootPath(realResourceRoot.generic_string());
	}

	int baselineWindowCount = 0;
	auto newWindow = ctx.pWindowSystem->NewWindow(720, 480, "ImGui Asset Browser Test Window");
	auto window = newWindow.lock();
	if (!window)
	{
		fail("E_ASSETBROWSER_WINDOW", "IWindowSystem::NewWindow 返回空弱引用");
	}
	host->SetInterfaceInstance(1, kWindowInstanceName, window.get());
	host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
	// 中文窗标题（「资产浏览器」）与树里的中文需要 CJK 字体：IMGUIContext 在 Initialize 时读这个门控，
	// 不开的话标题渲成「?????」（4.2 截图实测）。与 TestImGuiBinding 的中文字体路径同一门控。
	::SetEnvironmentVariableA("CASCADED_IMGUI_CJK_FONT", "1");
	int width = 0;
	int height = 0;
	{
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto initializeGraph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->Initialize(ctx.editorConfigPath, window, initializeGraph.get(), ctx.PrepareUiShader());
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), initializeGraph);
	}
	window->GetWindowSize(width, height);
	{
		// 跑前清 imgui.ini（与 spike 用例同一口径；本批不做布局持久化）。
		std::error_code ignored;
		std::filesystem::remove("imgui.ini", ignored);
	}
	ImGui::GetIO().IniFilename = nullptr;
	// 注入通道从一开始就确定（否则探针会退到真实窗口鼠标，读数不可复现）：先放在内容区之外。
	::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE", "0,0");
	::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE_BUTTON", "0");
	::SetEnvironmentVariableA("CASCADED_IMGUI_DOCKING_FRAME", "1");
	::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER", readings.string().c_str());
	::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MODE", probeMode.c_str());
	int32_t const firstTick = host->Tick(0.016);
	if (firstTick != 1)
	{
		fail("E_ASSETBROWSER_TICK", "首次 Tick 回值 " + std::to_string(firstTick) + "，期望 1");
	}
	// 记录启动窗口数，供后续检查资产面板是否额外建窗。
	baselineWindowCount = ctx.pWindowSystem->GetWindowCount();
	CA_LOG("TestImGuiAssetBrowser：窗口计数基线 {}（启动时已有窗口；SHELL={}）", baselineWindowCount,
	       EnvTextA("CASCADED_EDITOR_SHELL"));
	uint64_t const uiHandle = std::strtoull(ReadProbeValue(readings, "ui_handle").c_str(), nullptr, 10);
	if (uiHandle == 0)
	{
		fail("E_ASSETBROWSER_UI_HANDLE", "C# 没有建 IImGuiUI 反向实现（ui_handle=0；asset_error=" +
			ReadProbeValue(readings, "asset_error") + "）");
	}
	std::vector<unsigned char> tableStorage;
	auto* uiTable = FetchReverseTable<imgui_display__IImGuiUIApi_v2>(
		host, kBindingInterfaceIdimgui_display__IImGuiUI, tableStorage);
	if (uiTable == nullptr)
	{
		fail("E_ASSETBROWSER_UI_TABLE", "取不到 IImGuiUI 反向函数表（kBindingPolicies / 登记表缺行？）");
	}
	imgui_display::IImGuiUI* ui = static_cast<imgui_display::IImGuiUI*>(uiTable->ResolveImpl(uiHandle));
	if (ui == nullptr)
	{
		fail("E_ASSETBROWSER_UI_RESOLVE", "ResolveImpl(句柄 " + std::to_string(uiHandle) + ") 返回空");
	}
	ctx.pIMGUIContext->SetFrameCallback(ui);
	CA_LOG("TestImGuiAssetBrowser：窗口 {}x{}、C# 反向实现句柄 {}、探针模式 {}、红态变体 {}", width, height,
	       static_cast<unsigned long long>(uiHandle), probeMode, redVariant.empty() ? "（默认）" : redVariant);

	auto readText = [&readings](char const* key) { return ReadProbeValue(readings, key); };
	auto readInt = [&readings](char const* key) -> long long {
		return std::strtoll(ReadProbeValue(readings, key).c_str(), nullptr, 10);
	};

	// ---- 2. 每帧驱动（与 TestImGuiWebViewPanel 同一口径）----
	struct AssetInject
	{
		bool valid = true;
		float x = 0.0f;
		float y = 0.0f;
		bool down = false;
		int wheel = 0;
	};
	AssetInject inject;
	// 交互模式（含 HOLD）把鼠标让给真实用户：不排合成鼠标事件（真实事件由 UpdateSystem 泵进 ImGui），
	// 同时清空注入通道 —— C# 探针读不到 MOUSE 时会退到窗口真实鼠标（GetMouseX/GetMouseY/IsMouseDown）
	// 再经 CDP 转发，悬停/点击资产页仍走完整链。headless 保持原注入（判据依赖注入坐标）。
	// 交互 HOLD 的「点 Shaders 折叠」这一小段仍要注入（不折叠则截图里看不到 Game/Images/Models），
	// 只在那一小段临时把 syntheticMouse 打开，进 HOLD 前还给真实鼠标。
	bool syntheticMouse = ctx.headlessFrames > 0;
	auto publishInjection = [&inject, &syntheticMouse]() {
		if (!syntheticMouse)
		{
			// 清成"未设置"必须走 Win32 API（本文件的 SetEnvA 第二参数是 std::string const&，传 nullptr 会崩）。
			::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE", nullptr);
			::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE_BUTTON", nullptr);
			::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE_WHEEL", nullptr);
			return;
		}
		::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE",
		                          inject.valid ? (std::to_string(inject.x) + "," + std::to_string(inject.y)).c_str()
		                                       : nullptr);
		::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE_BUTTON", inject.down ? "1" : "0");
		::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE_WHEEL",
		                          inject.wheel != 0 ? std::to_string(inject.wheel).c_str() : nullptr);
	};
	auto runFrame = [&](ImageHandle captureTarget) {
		publishInjection();
		ctx.pWindowSystem->UpdateSystem();
		ImGuiIO& io = ImGui::GetIO();
		// 测试进程里的窗口可能没有真实前台焦点；每帧补一个"获得焦点"事件，注入的输入才算数。
		io.AddFocusEvent(true);
		if (syntheticMouse)
		{
			if (inject.valid)
			{
				io.AddMousePosEvent(inject.x, inject.y);
			}
			io.AddMouseButtonEvent(0, inject.down);
		}
		(void)host->Tick(0.016);
		ctx.pIMGUIContext->UpdateIMGUI();
		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->PrepareDrawData(graph.get());
		ctx.pIMGUIContext->Draw(graph.get(), captureTarget);
		for (auto& surface : ctx.pIMGUIContext->GetWindowHandles())
		{
			graph->Present(ImageHandle(surface));
		}
		if (graph->GetGraphStages().empty() && graph->GetFinalizePass().m_PresentBackBuffers.empty())
		{
			// 空图保护（后端对空 passDeps 会死循环）—— 与既有用例同一守卫。
			return;
		}
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);
	};
	auto pumpFrames = [&](int frames) {
		for (int index = 0; index < frames; ++index)
		{
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	auto waitForReading = [&](char const* key, long long target, int timeoutMs) -> bool {
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			if (readInt(key) >= target)
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	auto waitForValue = [&](char const* key, std::string const& expected, int timeoutMs) -> bool {
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			if (readText(key) == expected)
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	auto waitForTextContains = [&](char const* key, std::string const& needle, int timeoutMs) -> bool {
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			if (readText(key).find(needle) != std::string::npos)
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	auto captureFramePixels = [&](std::vector<uint8_t>* out, char const* what) {
		ImageHandle const captureRT = CreateCaptureRT(ctx, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
		runFrame(captureRT);
		bool readbackOk = false;
		*out = ReadbackRGBA(ctx, captureRT, static_cast<uint32_t>(width), static_cast<uint32_t>(height), &readbackOk);
		if (!readbackOk)
		{
			fail("E_ASSETBROWSER_READBACK", std::string(what) + "：ImGui 捕获 RT 读回失败");
		}
	};
	auto cssToImgui = [](cacore::Rect<float> const& rect, long long pageWidth, long long pageHeight, float cssX,
	                     float cssY) -> ImVec2 {
		ImVec2 point(0.0f, 0.0f);
		if (pageWidth <= 0 || pageHeight <= 0)
		{
			return point;
		}
		point.x = rect.x + cssX * rect.width / static_cast<float>(pageWidth);
		point.y = rect.y + cssY * rect.height / static_cast<float>(pageHeight);
		return point;
	};
	auto contentRect = [&](bool* ok) -> cacore::Rect<float> {
		cacore::Rect<float> rect{};
		// 资产浏览器探针的 scene id 是 1（0 留给 spike 的 WebView）。
		*ok = ctx.pIMGUIContext->GetSceneViewContentRect(1, &rect);
		return rect;
	};
	// 等一个 "WxH" 读数与期望尺寸在容差内一致（内容区是浮点数，取整边界差 1px 不算错）。
	auto waitForSizeNear = [&](char const* key, int expectedWidth, int expectedHeight, int timeoutMs) -> bool {
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			int widthValue = 0;
			int heightValue = 0;
			if (std::sscanf(readText(key).c_str(), "%dx%d", &widthValue, &heightValue) == 2 &&
			    std::abs(widthValue - expectedWidth) <= 1 && std::abs(heightValue - expectedHeight) <= 1)
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	auto parsePageSize = [&](long long* pageWidth, long long* pageHeight) -> bool {
		std::string const text = readText("asset_page_size");
		char const* const separator = std::strchr(text.c_str(), 'x');
		if (separator == nullptr)
		{
			return false;
		}
		*pageWidth = std::strtoll(text.c_str(), nullptr, 10);
		*pageHeight = std::strtoll(separator + 1, nullptr, 10);
		return *pageWidth > 0 && *pageHeight > 0;
	};
	// 点一下（按下 2 帧、释放 2 帧）；返回释放后释放那一帧的帧号。
	auto clickPoint = [&](ImVec2 const& point) -> long long {
		inject.valid = true;
		inject.x = point.x;
		inject.y = point.y;
		inject.wheel = 0;
		inject.down = true;
		pumpFrames(2);
		inject.down = false;
		pumpFrames(2);
		return readInt("asset_frame");
	};
	// 关宿主 + UDF 收尾检查（三条红态与绿态共用）。
	auto shutdownProbe = [&]() {
		SetEnvA("CASCADED_IMGUI_ASSET_BROWSER_SHUTDOWN", "1");
		if (!waitForReading("asset_shutdown", 1, 20000))
		{
			fail("E_ASSETBROWSER_SHUTDOWN", "设置 ASSET_BROWSER_SHUTDOWN=1 后 20 秒内没有关掉控制器（asset_error=" +
				readText("asset_error") + "；host_error=" + readText("asset_host_error") + "）");
		}
		std::string const udfPath = readText("asset_udf_path");
		if (udfPath.empty() || udfPath == "-")
		{
			fail("E_ASSETBROWSER_UDF_PATH", "读数里没有 WebView2 用户数据目录路径（MUST 在统一临时根下的 cascaded-imgui-asset-browser）");
		}
		std::string const expectedUdf =
			(cacore::CascadedTemp::Root() / "cascaded-imgui-asset-browser").string();
		if (udfPath != expectedUdf)
		{
			fail("E_ASSETBROWSER_UDF_VALUE", "WebView2 用户数据目录 " + udfPath + "，本 change 写死 " + expectedUdf);
		}
		CA_LOG("TestImGuiAssetBrowser 收尾：UDF {} 的清理结果 = {}", udfPath, readText("asset_udf_cleanup"));
		// 停仅后端服务（no-service / nav-503 变体没起服务，STOP 是空操作）。
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
		pumpFrames(4);
		// 清回"未设置"必须用 Win32 API：本文件的 SetEnvA 第二参数是 std::string const&，
		// 传 nullptr 会构造 std::string(nullptr) → strlen(NULL) 崩（实测 nosvc/503 的 ACCESS_VIOLATION）。
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	};

	// ---- 变体：红①（无服务 ⇒ 导航失败显式报错）----
	if (redVariant == "no-service")
	{
		if (!waitForTextContains("asset_error", "E_ASSETBROWSER_NAV_FAILED", 30000))
		{
			fail("E_ASSETBROWSER_RED1_ERROR",
			     "无服务时 30 秒内没有显式导航失败（asset_error=" + readText("asset_error") +
			         "；asset_nav=" + std::to_string(readInt("asset_nav")) + "；host_error=" +
			         readText("asset_host_error") + "）—— 静默空窗不算显式报错");
		}
		if (readInt("asset_nav") != 0)
		{
			fail("E_ASSETBROWSER_RED1_NAV", "无服务却读到 asset_nav=" + std::to_string(readInt("asset_nav")));
		}
		if (readText("asset_error").find("E_ASSETBROWSER_NAV_FAILED") == std::string::npos)
		{
			fail("E_ASSETBROWSER_RED1_CODE", "导航失败错误没有命名错误码 E_ASSETBROWSER_NAV_FAILED：" +
				readText("asset_error"));
		}
		CA_LOG("TestImGuiAssetBrowser 红① 通过：无服务 ⇒ 显式 {}、nav=0、controller={}", readText("asset_error"),
		       readText("asset_controller"));
		shutdownProbe();
		return;
	}

	// ---- 变体：红①附（503 自检页必须判失败）----
	if (redVariant == "nav-503")
	{
		if (!waitForTextContains("asset_error", "E_ASSETBROWSER_NAV_FAILED", 30000))
		{
			fail("E_ASSETBROWSER_RED503_ERROR",
			     "503 页 30 秒内没有显式导航失败（asset_error=" + readText("asset_error") +
			         "；asset_nav=" + std::to_string(readInt("asset_nav")) + "；nav_http=" +
			         std::to_string(readInt("asset_nav_http")) + "）—— 只判 IsSuccess 会把它当成功");
		}
		if (readInt("asset_nav") != 0)
		{
			fail("E_ASSETBROWSER_RED503_NAV", "503 页被当成导航成功（asset_nav=" + std::to_string(readInt("asset_nav")) +
				"、nav_http=" + std::to_string(readInt("asset_nav_http")) + "）");
		}
		if (readInt("asset_nav_http") != 503)
		{
			fail("E_ASSETBROWSER_RED503_HTTP", "读数里没有 503（asset_nav_http=" +
				std::to_string(readInt("asset_nav_http")) + "；asset_error=" + readText("asset_error") + "）");
		}
		if (readText("asset_error").find("503") == std::string::npos)
		{
			fail("E_ASSETBROWSER_RED503_TEXT", "导航失败文本没有点名 HTTP 503：" + readText("asset_error"));
		}
		CA_LOG("TestImGuiAssetBrowser 红①附 通过：503 错误页被判导航失败（{}、nav_http=503）", readText("asset_error"));
		shutdownProbe();
		return;
	}

	// ---- 服务就绪（1.1）：state=running + shell=off，且无壳窗无控制器 ----
	HostProbeReadings editorReadings;
	{
		auto const startedAt = std::chrono::steady_clock::now();
		bool ready = false;
		bool stuckStarting = false;
		while (true)
		{
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (ReadEditorReadings(editorReadingsPath, &editorReadings))
			{
				if (editorReadings.Get("state") == "running" && editorReadings.Get("shell") == "off")
				{
					ready = true;
					break;
				}
				// 停在 starting（shell=off 却永远不是 running）是 1.1 的红态（`stay-starting` 构造器）：
				// 5 秒还停在 starting 就判红并点名，不干等 40 秒。
				if (elapsedMs > 5000.0 && editorReadings.Get("state") == "starting" &&
				    editorReadings.Get("shell") == "off")
				{
					stuckStarting = true;
					break;
				}
			}
			if (elapsedMs > 40000.0)
			{
				break;
			}
			runFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		if (!ready)
		{
			fail("E_ASSETBROWSER_EDITOR_READY",
			     std::string("40 秒内没有拿到仅后端正就绪读数（state=running + shell=off）：state=") +
			         editorReadings.Get("state") + "、shell=" + editorReadings.Get("shell") + "、error=" +
			         editorReadings.Get("error") +
			         (stuckStarting ? "；读数停在 starting —— 1.1 的红态（读数没有正就绪）" : "") +
			         "；asset_error=" + readText("asset_error"));
		}
	}
	// 无壳窗：窗口计数**不超过**基线（基线取自第一次 Tick 之后）；控制器/对象全 0。
	// 用 `>` 而不是 `!=`：宿主的临时探针窗（ProbeTargetDispose）若晚一帧销毁，计数会短暂低于基线，
	// 那不是"建了壳窗"，不该判红；壳窗只会让计数**增加**。
	{
		int const windowCount = ctx.pWindowSystem->GetWindowCount();
		if (windowCount > baselineWindowCount)
		{
			fail("E_ASSETBROWSER_SHELL_WINDOW",
			     "仅后端模式（SHELL=off）不该建壳窗：窗口计数 " + std::to_string(windowCount) + " > 基线 " +
			         std::to_string(baselineWindowCount) +
			         "（基线 = 第一次 Tick 后取；SHELL_SELFTEST=" +
			         EnvTextA("CASCADED_EDITOR_SHELL_SELFTEST") + "）");
		}
		struct ExpectedZero
		{
			char const* key;
			char const* why;
		};
		for (ExpectedZero const& expected : { ExpectedZero{ "objects", "对象（壳窗）" },
			ExpectedZero{ "controller", "第一控制器" }, ExpectedZero{ "nav", "第一控制器导航" },
			ExpectedZero{ "dockController", "dock 控制器" }, ExpectedZero{ "dockNav", "dock 导航" } })
		{
			if (editorReadings.Get(expected.key) != "0")
			{
				fail("E_ASSETBROWSER_SHELL_STATE",
				     std::string("仅后端模式（SHELL=off）却建了") + expected.why + "：" + expected.key + "=" +
				         editorReadings.Get(expected.key));
			}
		}
		if (editorReadings.Get("port") != std::to_string(port))
		{
			fail("E_ASSETBROWSER_EDITOR_PORT", "编辑器读数端口 " + editorReadings.Get("port") + " ≠ " +
				std::to_string(port));
		}
		CA_LOG("TestImGuiAssetBrowser 仅后端模式通过：state={} shell={} objects={} controller={} nav={} "
		       "dockController={} dockNav={} port={}（窗口计数 {} = 基线 {}，不增）",
		       editorReadings.Get("state"), editorReadings.Get("shell"), editorReadings.Get("objects"),
		       editorReadings.Get("controller"), editorReadings.Get("nav"), editorReadings.Get("dockController"),
		       editorReadings.Get("dockNav"), editorReadings.Get("port"), ctx.pWindowSystem->GetWindowCount(),
		       baselineWindowCount);
	}

	// ---- 变体：红③（显式白底页 ⇒ 像素白 且 读不到目录名，双条件）----
	if (redVariant == "blank")
	{
		if (!waitForReading("asset_nav", 1, 40000))
		{
			fail("E_ASSETBROWSER_RED3_NAV", "白底负控页 40 秒内导航没完成：asset_error=" + readText("asset_error"));
		}
		if (!waitForReading("asset_capture_ok", 1, 40000))
		{
			fail("E_ASSETBROWSER_RED3_CAPTURE", "白底负控页没有抓到像素：capture_error=" +
				readText("asset_capture_error"));
		}
		pumpFrames(6);
		if (readText("asset_tree_present") != "0" || readText("asset_tree_file_count") != "0")
		{
			fail("E_ASSETBROWSER_RED3_TREE", "白底负控页竟然读到了资产树（present=" + readText("asset_tree_present") +
				"、条目=" + readText("asset_tree_file_count") + "）");
		}
		if (readText("asset_tree_top_dirs") != "-")
		{
			fail("E_ASSETBROWSER_RED3_DIRS", "白底负控页读到了目录名（top=[" + readText("asset_tree_top_dirs") + "]）");
		}
		bool blankRectOk = false;
		cacore::Rect<float> const blankContent = contentRect(&blankRectOk);
		if (!blankRectOk || blankContent.width <= 0.0f || blankContent.height <= 0.0f)
		{
			fail("E_ASSETBROWSER_RED3_RECT", "白底负控页没有非空内容区（asset_rect=" + readText("asset_rect") + "）");
		}
		std::vector<uint8_t> pixels;
		captureFramePixels(&pixels, "红③");
		ImVec2 const blankCenter(blankContent.x + blankContent.width * 0.5f,
		                         blankContent.y + blankContent.height * 0.5f);
		std::array<uint8_t, 4> const blankSample = PixelAtRGBA(
			pixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height), blankCenter.x, blankCenter.y);
		if (!SameRGBA(blankSample, { 255, 255, 255 }, 255))
		{
			fail("E_ASSETBROWSER_RED3_PIXEL", "白底负控页区域 " + DescribeRGBA(blankSample) +
				"，期望 (255,255,255,255)（显式白底 data: URL）");
		}
		CA_LOG("TestImGuiAssetBrowser 红③ 通过：白底页区域 {} 且 oracle 读不到目录名（present=0、top=-）",
		       DescribeRGBA(blankSample));
		shutdownProbe();
		return;
	}

	// ---- 变体：红②（不转发 ⇒ 点击后 details.open 不变）----
	if (redVariant == "no-forward")
	{
		if (!waitForReading("asset_nav", 1, 40000))
		{
			fail("E_ASSETBROWSER_RED2_NAV", "红② 40 秒内导航没完成：asset_error=" + readText("asset_error"));
		}
		if (!waitForReading("asset_capture_ok", 1, 40000))
		{
			fail("E_ASSETBROWSER_RED2_CAPTURE", "红② 没有抓到像素：capture_error=" + readText("asset_capture_error"));
		}
		if (!waitForReading("asset_tree_file_count", 1, 20000)) fail("E_ASSETBROWSER_TREE_COUNT", "Missing asset rows");
		auto const counts = ReadPublishedAssetCounts(editorReadingsPath);
		if (!waitForValue("asset_tree_file_count", counts.total, 20000))
		{
			fail("E_ASSETBROWSER_RED2_TREE", "红② 资产树条目数 " + readText("asset_tree_file_count") + " 与 list-assets 不一致");
		}
		bool red2RectOk = false;
		cacore::Rect<float> const red2Content = contentRect(&red2RectOk);
		if (!red2RectOk || red2Content.width <= 0.0f || red2Content.height <= 0.0f)
		{
			fail("E_ASSETBROWSER_RED2_RECT", "红② 没有非空内容区（asset_rect=" + readText("asset_rect") + "）");
		}
		long long red2PageWidth = 0;
		long long red2PageHeight = 0;
		if (!parsePageSize(&red2PageWidth, &red2PageHeight))
		{
			fail("E_ASSETBROWSER_RED2_PAGE", "红② 页面尺寸解析失败：" + readText("asset_page_size"));
		}
		float red2X = 0.0f;
		float red2Y = 0.0f;
		float red2W = 0.0f;
		float red2H = 0.0f;
		if (!AssetListRect(readText("asset_tree_dir_rects"), "Shaders", &red2X, &red2Y, &red2W, &red2H) ||
		    red2W <= 0.0f || red2H <= 0.0f)
		{
			fail("E_ASSETBROWSER_RED2_SHADERS", "红② oracle 没有给出 Shaders 矩形（dir_rects=[" +
				readText("asset_tree_dir_rects") + "]）");
		}
		long long const red2DownBefore = readInt("asset_forward_down");
		long long const red2ScriptBefore = readInt("asset_script_frame");
		ImVec2 const red2Point = cssToImgui(red2Content, red2PageWidth, red2PageHeight, red2X + red2W * 0.5f,
		                                    red2Y + red2H * 0.5f);
		clickPoint(red2Point);
		if (!waitForReading("asset_script_frame", red2ScriptBefore + 2, 20000))
		{
			fail("E_ASSETBROWSER_RED2_SCRIPT", "红② 点击后页面握手没有刷新（script_frame 停在 " +
				readText("asset_script_frame") + "，点击前 " + std::to_string(red2ScriptBefore) + "）");
		}
		if (readInt("asset_forward_down") != red2DownBefore)
		{
			fail("E_ASSETBROWSER_RED2_FORWARDED", "红② 的构造要求不转发，实际转发了按下（forward_down " +
				std::to_string(red2DownBefore) + " → " + std::to_string(readInt("asset_forward_down")) + "）");
		}
		if (AssetListFlag(readText("asset_tree_open_dirs"), "Shaders") != 1)
		{
			fail("E_ASSETBROWSER_RED2_OPEN", "红② 不转发却让 Shaders details.open 变了（open=[" +
				readText("asset_tree_open_dirs") + "]）—— 这条红态构造不成立，绿态判据也就不可信");
		}
		if (readText("asset_tree_visible_files") != counts.visible)
		{
			fail("E_ASSETBROWSER_RED2_VISIBLE", "红② 不转发却让可见行数变了（" +
				readText("asset_tree_visible_files") + "，期望 " + counts.visible + "）");
		}
		CA_LOG("TestImGuiAssetBrowser 红② 通过：不转发 → Shaders open 仍 1、可见仍 30、forward_down 不变（{}）",
		       red2DownBefore);
		shutdownProbe();
		return;
	}

	// ---- 1.1：HTTP 静态页 + WS list-assets 返回真实条目 ----
	{
		int status = 0;
		std::string body;
		std::string httpError;
		if (!HttpGet(port, "/assets.html", status, body, httpError))
		{
			fail("E_ASSETBROWSER_HTTP", "GET /assets.html 失败：" + httpError);
		}
		if (status != 200 || body.find("资产浏览器") == std::string::npos)
		{
			fail("E_ASSETBROWSER_HTTP", "GET /assets.html 状态 " + std::to_string(status) +
				"、body 里没有「资产浏览器」（仅后端模式的静态服务必须照常）");
		}
		WsClient client;
		std::string wsError;
		if (!client.Connect(port, wsError))
		{
			fail("E_ASSETBROWSER_WS", wsError);
		}
		std::vector<std::string> events;
		auto sendText = [&](std::string const& json) {
			std::string sendError;
			if (!client.SendText(json, sendError))
			{
				fail("E_ASSETBROWSER_WS_SEND", sendError);
			}
		};
		sendText("{\"type\":\"hello\",\"protocolVersion\":1}");
		{
			bool welcomed = false;
			auto const startedAt = std::chrono::steady_clock::now();
			while (true)
			{
				double const elapsedMs =
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
				if (elapsedMs > 5000.0)
				{
					break;
				}
				std::string message;
				std::string receiveError;
				if (client.ReceiveText(message, 100, receiveError))
				{
					if (message.find("\"type\":\"welcome\"") != std::string::npos &&
					    message.find("\"protocolVersion\":1") != std::string::npos)
					{
						welcomed = true;
						break;
					}
					continue;
				}
				if (receiveError.find("超时") == std::string::npos)
				{
					fail("E_ASSETBROWSER_WS_CLOSED", "握手期间连接被关闭：" + receiveError);
				}
				runFrame(ImageHandle());
			}
			if (!welcomed)
			{
				fail("E_ASSETBROWSER_WELCOME", "5 秒内没有收到 welcome(protocolVersion=1)");
			}
		}
		int const requestId = 301;
		sendText("{\"type\":\"command\",\"requestId\":" + std::to_string(requestId) + ",\"command\":\"list-assets\"}");
		std::string result;
		if (!PumpUntilResult(host, ctx, client, requestId, result, events, 10000))
		{
			fail("E_ASSETBROWSER_LIST", "仅后端服务的 list-assets 10 秒内没有 result（监听线程/协议不照常？）");
		}
		if (result.find("\"ok\":true") == std::string::npos)
		{
			fail("E_ASSETBROWSER_LIST", "list-assets 不是 ok：" + result);
		}
		std::vector<std::string> const entries = JsonAssetObjects(result);
		if (std::to_string(entries.size()) != ReadPublishedAssetCounts(editorReadingsPath).total)
			fail("E_ASSETBROWSER_LIST", "WebSocket result count disagrees with the published asset list");
		bool sawShaders = false;
		bool sawGame = false;
		bool sawImages = false;
		bool sawOmitted = false;
		for (std::string const& entry : entries)
		{
			std::string path;
			std::string kind;
			JsonFieldOf(entry, "path", path);
			JsonFieldOf(entry, "kind", kind);
			sawShaders = sawShaders || path == "Shaders/FinalBlit.slang";
			sawGame = sawGame || path == "Game/GameEntry.cs";
			sawImages = sawImages || path == "Images/test.png";
			sawOmitted = sawOmitted || kind == "source-omitted";
		}
		if (!sawShaders || !sawGame || !sawImages || !sawOmitted)
		{
			fail("E_ASSETBROWSER_LIST",
			     std::string("真实根 list-assets 缺条目（Shaders/FinalBlit.slang=") + (sawShaders ? "有" : "无") +
			         "、Game/GameEntry.cs=" + (sawGame ? "有" : "无") + "、Images/test.png=" +
			         (sawImages ? "有" : "无") + "、source-omitted=" + (sawOmitted ? "有" : "无") + "）");
		}
		client.Close();
		CA_LOG("TestImGuiAssetBrowser 仅后端供数通过：HTTP /assets.html 200、WS list-assets {} 条（含 Shaders/Game/Images "
		       "与 1 条 source-omitted）",
		       entries.size());
	}

	// ---- 2.1：等资产浏览器窗显示真实树 ----
	if (!waitForReading("asset_nav", 1, 40000))
	{
		fail("E_ASSETBROWSER_NAV", "40 秒内资产浏览器导航没完成：asset_error=" + readText("asset_error") +
			"；host_error=" + readText("asset_host_error"));
	}
	if (!waitForReading("asset_capture_ok", 1, 40000))
	{
		fail("E_ASSETBROWSER_CAPTURE", "40 秒内没有抓到网页像素：capture_error=" + readText("asset_capture_error") +
			"；host_error=" + readText("asset_host_error"));
	}
	pumpFrames(4);
	{
		CA_LOG("TestImGuiAssetBrowser 早期读数（尺寸/资产树还没收敛，仅作启动诊断）：nav={} controller={} display={} png={} "
		       "页面={} 目录=[{}] 条目={} 可见={} open=[{}] summary={} 连接={} 捕获 ok/fail/skip={}/{}/{} 子窗 {} @ {}",
		       readText("asset_nav"), readText("asset_controller"), readText("asset_display"), readText("asset_png_size"),
		       readText("asset_page_size"), readText("asset_tree_top_dirs"), readText("asset_tree_file_count"),
		       readText("asset_tree_visible_files"), readText("asset_tree_open_dirs"),
		       readText("asset_tree_summary"), readText("asset_connection_status"), readText("asset_capture_ok"),
		       readText("asset_capture_fail"), readText("asset_capture_skip"), readText("asset_child_class"),
		       readText("asset_child_rect"));
		if (readText("asset_controller") != "1" || readText("asset_display") != "1")
		{
			fail("E_ASSETBROWSER_DISPLAY", "控制器/显示没就绪：controller=" + readText("asset_controller") +
				"、display=" + readText("asset_display") + "、error=" + readText("asset_error"));
		}
		// 计数键：缺键判红（tasks 2.1 点名 asset_* 与 webview_capture_* 两套都要在）。
		for (char const* key : { "asset_capture_ok", "asset_capture_fail", "asset_capture_skip",
			"webview_capture_ok", "webview_capture_fail", "webview_capture_skip" })
		{
			if (!readings.empty() && ReadProbeValue(readings, key).empty())
			{
				fail("E_ASSETBROWSER_CAPTURE_KEYS", std::string("读数文件缺计数键 ") + key + "（缺键判红）");
			}
		}
	}
	cacore::Rect<float> assetContent{};
	{
		bool rectOk = false;
		assetContent = contentRect(&rectOk);
		if (!rectOk || assetContent.width <= 0.0f || assetContent.height <= 0.0f)
		{
			fail("E_ASSETBROWSER_CONTENT_RECT",
			     "C++ 没有记录到非空的内容区矩形（scene id 1；asset_rect=" + readText("asset_rect") + "）");
		}
		// DockBuilder 名单判据（tasks 2.1：IMGUIContext.cpp 必须把「资产浏览器」登记进默认布局）：
		// 漏登记时 C# 按标题 Begin 出来的是**浮动窗**，这里判红。Console 在本用例不画，
		// 「不与 Console 同页签」由 C++ 把 bottom 拆成两个节点（Console 左 / 资产浏览器右）的结构保证。
		if (!ctx.pIMGUIContext->IsWindowDocked("资产浏览器"))
		{
			fail("E_ASSETBROWSER_DOCK", "资产浏览器窗没有 dock 进节点（IMGUIContext.cpp 的 DockBuilder 名单漏登记？"
			                              "窗口变成浮动窗）");
		}
		// 「底部独立节点」的几何判据：内容区在窗口下部（y > 25% 窗口高）且高度 ≥ 200
		// （480 高的测试窗下底部带 55% ⇒ 内容区约 230px；30% 时只有 109px，资产树被压扁不可读，4.2 实测）。
		if (assetContent.y < static_cast<float>(height) * 0.25f || assetContent.height < 200.0f)
		{
			fail("E_ASSETBROWSER_DOCK_BOTTOM",
			     "资产浏览器内容区不在窗口下部或高度不足 200（y=" + std::to_string(assetContent.y) + "、高=" +
			         std::to_string(assetContent.height) + "、窗口高 " + std::to_string(height) +
			         "）—— 底部独立节点没生效或被压扁");
		}
	}
	// 尺寸判据（1:1 不糊）：纹理 PNG = 网页视口 = 内容区取整尺寸（容差 1px 浮点取整边界）。
	// 控制器/纹理跟随 dock 节点内容区 —— SceneView 是**拉伸绘制**，固定 480x320 被压进宽扁内容区会糊。
	{
		int const contentWidth = static_cast<int>(std::lround(assetContent.width));
		int const contentHeight = static_cast<int>(std::lround(assetContent.height));
		if (!waitForSizeNear("asset_png_size", contentWidth, contentHeight, 20000))
		{
			fail("E_ASSETBROWSER_PNG_SIZE", "CapturePreview PNG 尺寸 " + readText("asset_png_size") + "，期望 " +
				std::to_string(contentWidth) + "x" + std::to_string(contentHeight) +
				"（= 内容区尺寸；控制器跟随内容区，SceneView 不拉伸）");
		}
		if (!waitForSizeNear("asset_page_size", contentWidth, contentHeight, 20000))
		{
			fail("E_ASSETBROWSER_PAGE_SIZE", "页面视口尺寸 " + readText("asset_page_size") + "，期望 " +
				std::to_string(contentWidth) + "x" + std::to_string(contentHeight) + "（= 内容区尺寸）");
		}
		CA_LOG("TestImGuiAssetBrowser 尺寸收敛通过：png={} 页面={} 内容区 {}x{}（初始控制器 480x320 起，"
		       "跟随 dock 内容区 1:1 —— SceneView 不拉伸、文字不糊）",
		       readText("asset_png_size"), readText("asset_page_size"), contentWidth, contentHeight);
	}
	// 资产树 oracle：条目数 30 / 顶层目录 / 全展开 / 可见 30 / summary。
	if (!waitForReading("asset_tree_file_count", 1, 20000)) fail("E_ASSETBROWSER_TREE_COUNT", "Missing asset rows");
	auto const counts = ReadPublishedAssetCounts(editorReadingsPath);
	if (!waitForValue("asset_tree_file_count", counts.total, 20000))
	{
		fail("E_ASSETBROWSER_TREE_COUNT",
		     "资产树条目数 " + readText("asset_tree_file_count") + " 与 list-assets 不一致（真实根只读；口径 34 文件 + 1 source-omitted + "
		         "shader-module，SOURCE_DISPLAY=on）；top=[" + readText("asset_tree_top_dirs") + "] summary=" +
		         readText("asset_tree_summary") + " 连接=" + readText("asset_connection_status") +
		         " script_error=" + readText("asset_script_error"));
	}
	for (char const* dir : { "Shaders", "Game", "Images" })
	{
		if (!AssetListHas(readText("asset_tree_top_dirs"), dir))
		{
			fail("E_ASSETBROWSER_TREE_DIRS", std::string("资产树顶层目录列表里没有 ") + dir + "（实际 [" +
				readText("asset_tree_top_dirs") + "]）");
		}
	}
	if (readText("asset_tree_present") != "1")
	{
		fail("E_ASSETBROWSER_TREE_PRESENT", "资产树没显示（asset_tree_present=" + readText("asset_tree_present") + "）");
	}
	if (readText("asset_tree_summary") != counts.Summary())
	{
		fail("E_ASSETBROWSER_TREE_SUMMARY", "summary 文本 \"" + readText("asset_tree_summary") + "\"，与 list-assets 的总数不一致");
	}
	if (readText("asset_tree_visible_files") != counts.visible)
	{
		fail("E_ASSETBROWSER_TREE_VISIBLE", "初始可见行数 " + readText("asset_tree_visible_files") +
			"，期望 " + counts.visible + "（常规目录默认全展开；shader-module 在默认折叠的库目录里，不计可见）");
	}
	for (char const* dir : { "Shaders", "Game", "Images", "Models" })
	{
		int const flag = AssetListFlag(readText("asset_tree_open_dirs"), dir);
		if (flag != 1)
		{
			fail("E_ASSETBROWSER_TREE_OPEN", std::string("顶层目录 ") + dir + " 的 details.open 不是 1（实际 " +
				std::to_string(flag) + "；open=[" + readText("asset_tree_open_dirs") + "]）");
		}
	}
	if (readText("asset_connection_status") != "已连接")
	{
		fail("E_ASSETBROWSER_TREE_STATUS", "资产页连接状态 \"" + readText("asset_connection_status") +
			"\"，期望「已连接」");
	}
	CA_LOG("TestImGuiAssetBrowser 真实资产树通过：{} 条、top=[{}]、summary={}、可见 {} 行、内容区 ({:.1f},{:.1f} "
	       "{:.1f}x{:.1f})",
	       readText("asset_tree_file_count"), readText("asset_tree_top_dirs"), readText("asset_tree_summary"),
	       readText("asset_tree_visible_files"), assetContent.x, assetContent.y, assetContent.width,
	       assetContent.height);

	// ---- 3.1：点 Shaders 折叠（oracle 矩形 → ImGui 坐标 → io 注入 → CDP 转发）----
	// 注入驱动的判据只在 headless 跑；交互 HOLD 下为了让截图里看到 Shaders 收起后的 Game/Images/Models，
	// 只在折叠这一小段临时打开合成注入（块结束立刻还给真实鼠标）。
	bool const interactiveHold = ctx.headlessFrames == 0 && !EnvTextA("CASCADED_IMGUI_ASSET_BROWSER_HOLD").empty();
	if (ctx.headlessFrames > 0 || interactiveHold)
	{
		if (interactiveHold)
		{
			syntheticMouse = true;
		}
		long long pageWidth = 0;
		long long pageHeight = 0;
		if (!parsePageSize(&pageWidth, &pageHeight))
		{
			fail("E_ASSETBROWSER_PAGE_PARSE", "页面尺寸解析失败：" + readText("asset_page_size"));
		}
		float shadersX = 0.0f;
		float shadersY = 0.0f;
		float shadersW = 0.0f;
		float shadersH = 0.0f;
		if (!AssetListRect(readText("asset_tree_dir_rects"), "Shaders", &shadersX, &shadersY, &shadersW, &shadersH) ||
		    shadersW <= 0.0f || shadersH <= 0.0f)
		{
			fail("E_ASSETBROWSER_SHADERS_RECT", "oracle 没有给出 Shaders summary 矩形（dir_rects=[" +
				readText("asset_tree_dir_rects") + "]）");
		}
		// 69 条条目下树内容高于可视区：先把 Shaders summary 滚进树容器可视区（真实滚轮 → CDP 转发），
		// 否则点击坐标会落在树容器外（命中不到 summary，折叠判据不可执行）。
		for (int attempt = 0; attempt < 12; ++attempt)
		{
			float treeX = 0.0f;
			float treeY = 0.0f;
			float treeW = 0.0f;
			float treeH = 0.0f;
			if (std::sscanf(readText("asset_tree_rect").c_str(), "%f,%f,%f,%f", &treeX, &treeY, &treeW, &treeH) != 4 ||
			    treeW <= 0.0f || treeH <= 0.0f)
			{
				break;
			}
			bool const inside = shadersY >= treeY && shadersY + shadersH <= treeY + treeH;
			if (inside)
			{
				break;
			}
			inject.valid = true;
			auto treeCenter = cssToImgui(assetContent, pageWidth, pageHeight,
				treeX + treeW * 0.5f, treeY + treeH * 0.5f);
			inject.x = treeCenter.x;
			inject.y = treeCenter.y;
			inject.down = false;
			inject.wheel = shadersY < treeY ? -120 : 120;
			pumpFrames(2);
			inject.wheel = 0;
			// 资产探针的 oracle 每 30 tick 跑一次：推到下一次读数（40 帧 > 30）后再判是否已滚到位。
			pumpFrames(40);
			if (!AssetListRect(readText("asset_tree_dir_rects"), "Shaders", &shadersX, &shadersY, &shadersW,
			                   &shadersH) ||
			    shadersW <= 0.0f || shadersH <= 0.0f)
			{
				break;
			}
		}
		CA_LOG("TestImGuiAssetBrowser 折叠前：Shaders summary 矩形 {} {} {}x{}（树容器 {}）", shadersX, shadersY,
		       shadersW, shadersH, readText("asset_tree_rect"));
		// 可点性前提：summary 必须落在页面视口内（否则 CDP 坐标会被夹到别处，点击不是"点 Shaders"）。
		if (shadersY < 0.0f || shadersY >= static_cast<float>(pageHeight))
		{
			fail("E_ASSETBROWSER_SHADERS_VISIBLE", "Shaders summary 不在页面视口内（top=" +
				std::to_string(shadersY) + "、页面高 " + std::to_string(pageHeight) + "）—— 折叠判据不可执行");
		}
		long long const downBefore = readInt("asset_forward_down");
		long long const upBefore = readInt("asset_forward_up");
		ImVec2 const shadersPoint =
			cssToImgui(assetContent, pageWidth, pageHeight, shadersX + shadersW * 0.5f, shadersY + shadersH * 0.5f);
		long long const releaseFrame = clickPoint(shadersPoint);
		if (readInt("asset_forward_down") <= downBefore || readInt("asset_forward_up") <= upBefore)
		{
			fail("E_ASSETBROWSER_FORWARD",
			     "点击没有走完整转发链：forward_down " + std::to_string(downBefore) + "→" +
			         std::to_string(readInt("asset_forward_down")) + "、forward_up " + std::to_string(upBefore) +
			         "→" + std::to_string(readInt("asset_forward_up")) + "（input_error=" +
			         readText("asset_input_error") + "、注入点 " + std::to_string(shadersPoint.x) + "," +
			         std::to_string(shadersPoint.y) + "）");
		}
		// 点后页面握手：details.open true→false。
		bool collapsed = false;
		{
			auto const startedAt = std::chrono::steady_clock::now();
			while (true)
			{
				if (AssetListFlag(readText("asset_tree_open_dirs"), "Shaders") == 0)
				{
					collapsed = true;
					break;
				}
				double const elapsedMs =
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
				if (elapsedMs > 20000.0)
				{
					break;
				}
				runFrame(ImageHandle());
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
		}
		if (!collapsed)
		{
			fail("E_ASSETBROWSER_COLLAPSE",
			     "点击 Shaders 后 details.open 没有 true→false（open=[" + readText("asset_tree_open_dirs") +
			         "]、释放帧 " + std::to_string(releaseFrame) + "、forward_down/up=" +
			         std::to_string(readInt("asset_forward_down")) + "/" + std::to_string(readInt("asset_forward_up")) +
			         "、script_error=" + readText("asset_script_error") + "）");
		}
		if (!waitForValue("asset_tree_visible_files", counts.outsideShaders, 20000))
		{
			fail("E_ASSETBROWSER_COLLAPSE_VISIBLE", "折叠 Shaders 后可见行数 " + readText("asset_tree_visible_files") +
				"，期望 " + counts.outsideShaders);
		}
		CA_LOG("TestImGuiAssetBrowser 折叠通过：Shaders open 1→0、可见行 {}、forward_down/up 增量 {}"
		       "（oracle 矩形 {} {} {}x{} → ImGui 点 {:.1f},{:.1f}）",
		       readText("asset_tree_visible_files"), readInt("asset_forward_down") - downBefore, shadersX, shadersY,
		       shadersW, shadersH, shadersPoint.x, shadersPoint.y);
		if (interactiveHold)
		{
			syntheticMouse = false;
		}
	}

	// ---- 交互 HOLD（4.2 截图视觉验收）：不带 --headless + HOLD 非空 ----
	// 只在**真实根阶段**停留（fixture 段会把页面切到 3 条，不适合截图核对真实树）。
	if (ctx.headlessFrames == 0)
	{
		std::string const hold = EnvTextA("CASCADED_IMGUI_ASSET_BROWSER_HOLD");
		if (!hold.empty())
		{
			if (!redVariant.empty())
			{
				fail("E_ASSETBROWSER_HOLD_VARIANT", "交互停留模式不能与 CASCADED_IMGUI_ASSET_BROWSER_RED 同用（HOLD=" +
					hold + "、RED=" + redVariant + "）");
			}
			pumpFrames(6);
			if (readText("asset_tree_present") != "1" || readText("asset_tree_file_count") != counts.total)
			{
				fail("E_ASSETBROWSER_HOLD_TREE", "交互停留：真实资产树没有就绪（present=" +
					readText("asset_tree_present") + "、条目=" + readText("asset_tree_file_count") + "）");
			}
			CA_LOG("TestImGuiAssetBrowser 交互停留就绪（HOLD={}）：顶层目录 [{}]、条目 {}、summary {}、内容区 "
			       "({:.1f},{:.1f} {:.1f}x{:.1f})、窗口标题 \"ImGui Asset Browser Test Window\" —— 可用 PrintWindow 抓窗核对"
			       "（Shaders/Game/Images 目录与 GameEntry.cs），关窗即结束",
			       hold, readText("asset_tree_top_dirs"), readText("asset_tree_file_count"),
			       readText("asset_tree_summary"), assetContent.x, assetContent.y, assetContent.width,
			       assetContent.height);
			long long heartbeat = 0;
			while (!window->WindowShouldClose())
			{
				runFrame(ImageHandle());
				std::this_thread::sleep_for(std::chrono::milliseconds(16));
				if ((++heartbeat % 120) == 0)
				{
					CA_LOG("TestImGuiAssetBrowser 交互停留中：帧 {}、捕获 ok/fail/skip={}/{}/{}、条目 {}、可见 {}、"
					       "open=[{}]",
					       readInt("asset_frame"), readInt("asset_capture_ok"), readInt("asset_capture_fail"),
					       readInt("asset_capture_skip"), readText("asset_tree_file_count"),
					       readText("asset_tree_visible_files"), readText("asset_tree_open_dirs"));
				}
			}
			ctx.pGPUBackend->WaitIdle();
			CA_LOG("TestImGuiAssetBrowser 交互停留结束：窗口已关（HOLD={}）", hold);
			shutdownProbe();
			return;
		}
	}

	// ---- 3.1：临时 fixture 根 —— 写文件 → 点刷新 → 条目出现；删 → 点刷新 → 消失 ----
	// 同上：点刷新链依赖合成注入，只在 headless 判。
	if (ctx.headlessFrames > 0)
	{
		// 切到 fixture 根（运行中切环境变量：枚举每次重读工程根与源显示门控）。
		::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", fixtureProjectRoot.string().c_str());
		::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", "off");
		ctx.pResourceManagingSystem->SetResourceRootPath(fixtureResourceRoot.generic_string());
		// 点击刷新（oracle 给按钮矩形；页面 requestAssets → WS list-assets → 重列）。
		auto clickRefresh = [&]() {
			float rectX = 0.0f;
			float rectY = 0.0f;
			float rectW = 0.0f;
			float rectH = 0.0f;
			if (std::sscanf(readText("asset_tree_refresh_rect").c_str(), "%f,%f,%f,%f", &rectX, &rectY, &rectW,
			                &rectH) != 4 ||
			    rectW <= 0.0f || rectH <= 0.0f)
			{
				fail("E_ASSETBROWSER_REFRESH_RECT", "oracle 没有给出刷新按钮矩形（refresh_rect=" +
					readText("asset_tree_refresh_rect") + "）");
			}
			long long pageWidth = 0;
			long long pageHeight = 0;
			if (!parsePageSize(&pageWidth, &pageHeight))
			{
				fail("E_ASSETBROWSER_PAGE_PARSE", "页面尺寸解析失败：" + readText("asset_page_size"));
			}
			ImVec2 const point =
				cssToImgui(assetContent, pageWidth, pageHeight, rectX + rectW * 0.5f, rectY + rectH * 0.5f);
			long long const downBefore = readInt("asset_forward_down");
			clickPoint(point);
			if (readInt("asset_forward_down") <= downBefore)
			{
				fail("E_ASSETBROWSER_REFRESH_FORWARD", "刷新点击没有转发进网页（forward_down 不变，input_error=" +
					readText("asset_input_error") + "）");
			}
		};
		// 第一次刷新：让页面把真实根换成 fixture 根（3 条）。
		clickRefresh();
		if (!waitForValue("asset_tree_file_count", "3", 30000))
		{
			fail("E_ASSETBROWSER_FIXTURE_LIST", "切到临时 fixture 根后条目数 " +
				readText("asset_tree_file_count") + " ≠ 3（top=[" + readText("asset_tree_top_dirs") +
				"]；error=" + readText("asset_error") + "；list 失败时页面显示内容根不可用）");
		}
		if (!AssetListHas(readText("asset_tree_top_dirs"), "Shaders") ||
		    !AssetListHas(readText("asset_tree_top_dirs"), "Game") ||
		    !AssetListHas(readText("asset_tree_top_dirs"), "Images"))
		{
			fail("E_ASSETBROWSER_FIXTURE_DIRS", "fixture 根顶层目录不是镜像结构（top=[" +
				readText("asset_tree_top_dirs") + "]）");
		}
		// 写入新文件 → 点刷新 → 条目出现（重列 + 广播端到端）。
		{
			std::filesystem::path const probeFile = fixtureContentRoot / "Shaders" / "__probe__.slang";
			std::ofstream out(probeFile, std::ios::binary | std::ios::trunc);
			if (!out)
			{
				fail("E_ASSETBROWSER_FIXTURE_WRITE", "写 " + probeFile.string() + " 失败");
			}
			char const payload[8] = { 'p', 'r', 'o', 'b', 'e', '\n', '\n', '\n' };
			out.write(payload, static_cast<std::streamsize>(sizeof(payload)));
			out.close();
		}
		clickRefresh();
		if (!waitForValue("asset_tree_file_count", "4", 30000))
		{
			fail("E_ASSETBROWSER_REFRESH_ADDED", "写 Shaders/__probe__.slang 并点刷新后条目数 " +
				readText("asset_tree_file_count") + " ≠ 4（summary=" + readText("asset_tree_summary") +
				"；没有出现新条目 = 刷新没有走「点刷新 → 重列」的真实链路）");
		}
		if (!AssetListHas(readText("asset_tree_top_dirs"), "Shaders"))
		{
			fail("E_ASSETBROWSER_REFRESH_TOP", "刷新后 Shaders 目录消失（top=[" + readText("asset_tree_top_dirs") + "]）");
		}
		// 删除 → 点刷新 → 消失。
		{
			std::error_code removeError;
			std::filesystem::remove(fixtureContentRoot / "Shaders" / "__probe__.slang", removeError);
		}
		clickRefresh();
		if (!waitForValue("asset_tree_file_count", "3", 30000))
		{
			fail("E_ASSETBROWSER_REFRESH_REMOVED", "删除 __probe__.slang 并点刷新后条目数 " +
				readText("asset_tree_file_count") + " ≠ 3（条目没有消失）");
		}
		CA_LOG("TestImGuiAssetBrowser 刷新通过：临时根 {} 下 写 Shaders/__probe__.slang → 条目 3→4 → 删除 → 3（点刷新链）",
		       fixtureContentRoot.string());
	}

	// 绿态收尾：关探针宿主（shutdownProbe 里同时停仅后端服务）。
	shutdownProbe();
	CA_LOG("TestImGuiAssetBrowser 通过：仅后端模式供数（state=running/shell=off、无壳窗、list-assets 成功）、"
	       "资产浏览器窗显示真实树（Shaders/Game/Images）、点 Shaders 折叠（open 1→0、可见条目与后端一致、CDP 转发）、"
	       "临时根写文件点刷新条目出现/消失、红①/红③/红② 三红态互异");
}

// ---- TestEditorImGuiShell（editor-imgui-shell 1.1 / 2.1 / 3.1 / 4.2 的编辑器载体验收用例）----
//
// **这是 C++ 侧的编辑器 ImGui 帧宿主**（design D1）：`CASCADED_EDITOR_UI=imgui` 时本用例建窗、登记窗口实例、
// 初始化 IMGUIContext（同时开 `CASCADED_IMGUI_DOCKING_FRAME=1`），然后每帧照 RunGatedDockingFrame 的序列驱动：
//   UpdateSystem → 宿主 Tick（EditorService → ImGui 壳的 C# IImGuiUI 反向实现建好并写句柄）
//   → 读到句柄就 SetFrameCallback（**这一步是帧宿主**；没有它 OnFrame 永不被调、五窗不存在）
//   → UpdateIMGUI（NewFrame → dockspace → OnFrame → Render → UpdatePlatformWindows）
//   → PrepareDrawData → Draw → Present → ExecuteGraph。
//
// 覆盖（tasks 1.1 / 2.1 / 4.2）：
//   * 1.1：OnFrame 每帧递增、五窗 + dock 主机存在、窗口计数不增（无 WebView2 壳窗）、state=running + shell=off；
//   * 2.1：SceneView 内容区背景 (0,128,0)、三角 (255,0,0)（容差 ±2、四点背景 + 中心多点采样，**不是**
//          探针的 (0,255,0)）；资产树真实 69 条含 Shaders/Game/Images（34 个模块行在默认折叠的库目录里）；
//          窗口尺寸变化后场景纹理 1:1 重建；
//   * 4.2（**语义保持、机制换血**，cef-realtime-web-panel）：资产面板的六组快照链断言换成 CEF 链等价物 ——
//          D1a 页帧计数 10 宿主帧内前进且不超宿主帧数（旧「捕获 40 秒成功 + 10 帧不增」）、帧计数连续
//          前进 ≥100（旧「捕获帧差 ≥30」）、`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 设了也不再出读数
//          （旧「配置 8 / 300」两组随键退役删除）、CEF 原生点击 Shaders 折叠 + 输入帧号差 ≤2（旧「补捕 ≤1」）、
//          连续 6 秒交互 `IsHungAppWindow==0` 且泵计数/OnFrame 增长、关停读 cef_closed/cef_browser_closed
//          （旧 asset_closed）。换锚登记见本 change evidence/4.2-换血对照.txt。
//
// 自检变体（`CASCADED_EDITOR_SHELL_SELFTEST`，只为构造可失败证据）：
//   * `no-ui`        —— 负控：不设 `CASCADED_EDITOR_UI`、显式 SHELL=off 起仅后端服务并跑帧 ⇒ ImGui 壳 MUST NOT
//                       被创建（无 `shell_*` 读数、窗口计数不增）；
//   * `no-frame-host` —— 红态：UI=imgui 但**不注入帧回调**（等价于"没有帧宿主"）⇒ 用例必须失败并点名
//                       `E_EDITORSHELL_NO_ONFRAME`（OnFrame 不调 ⇒ 五窗不存在）。
namespace
{
	// 本用例每帧有四路写入（C# 壳 / 资产探针 / 编辑器服务行 / C++ 帧宿主），读数文件会到数 MB 级；
	// 等待循环里每帧全量扫描会把判据拖成 IO 抖动。这里只读**尾部** 512KB 并取同名键的最后一次出现 ——
	// 所有被读的键都在每帧/关停块里持续写出，尾部窗口足够覆盖（`shell_ui_handle` 只在启动时写一次，
	// 那时文件还远小于尾部窗口，仍是全量）。
	std::string ReadProbeValueTail(std::filesystem::path const& path, char const* key)
	{
		std::ifstream in(path, std::ios::in | std::ios::binary);
		if (!in)
		{
			return std::string();
		}
		in.seekg(0, std::ios::end);
		std::streamoff const size = in.tellg();
		if (size <= 0)
		{
			return std::string();
		}
		constexpr std::streamoff kTailBytes = 512 * 1024;
		std::streamoff const start = size > kTailBytes ? size - kTailBytes : 0;
		in.seekg(start, std::ios::beg);
		std::string text;
		text.resize(static_cast<std::size_t>(size - start));
		in.read(text.data(), static_cast<std::streamsize>(text.size()));
		std::size_t begin = 0;
		if (start > 0)
		{
			std::size_t const newline = text.find('\n');
			if (newline == std::string::npos)
			{
				return std::string();
			}
			begin = newline + 1;
		}
		std::string value;
		std::string const prefix = std::string(key) + "=";
		std::size_t lineStart = begin;
		while (lineStart < text.size())
		{
			std::size_t const lineEnd = text.find('\n', lineStart);
			std::string line = text.substr(lineStart, lineEnd == std::string::npos ? std::string::npos :
				lineEnd - lineStart);
			if (!line.empty() && line.back() == '\r')
			{
				line.pop_back();
			}
			if (line.rfind(prefix, 0) == 0)
			{
				value = line.substr(prefix.size());
			}
			if (lineEnd == std::string::npos)
			{
				break;
			}
			lineStart = lineEnd + 1;
		}
		return value;
	}

	// 编辑器 ImGui 帧宿主（design D1 的 C++ 侧）：建窗 + 登记 + Initialize 一次，之后每帧 RunFrame。
	struct EditorImGuiFrameHost
	{
		TestContext* ctx = nullptr;
		cs_script::IScriptHost* host = nullptr;
		castl::shared_ptr<IWindow> window;
		imgui_display::IImGuiUI* ui = nullptr;
		std::filesystem::path readings;
		std::string windowTitle = "ImGui Editor Shell Test Window";
		int width = 0;
		int height = 0;
		int frames = 0;
		int pumps = 0;
		HWND hwnd = nullptr;
		bool callbackSet = false;
		bool allowCallback = true;
		// editor-imgui-shell 交互验收反馈（白窗定位）：每帧的呈现/执行计数与「Present 前 backbuffer 回读」证明。
		// 用来区分「根本没渲染」与「渲染了但 PrintWindow 抓不到」（flip 内容抓取限制）。
		int presentItems = 0;
		int executedFrames = 0;
		int skippedGraphs = 0;
		std::string presentProof = "-";
		// 测试用合成鼠标通道（`CASCADED_IMGUI_ASSET_BROWSER_MOUSE*`）：headless 下判据依赖写死坐标；
		// 交互模式关掉它，探针退到主窗真实鼠标（3.1 的「真实鼠标透传」在交互模式可人工验证）。
		bool syntheticMouse = false;
		float mouseX = 0.0f;
		float mouseY = 0.0f;
		bool mouseDown = false;
		int wheel = 0;

		bool Initialize(std::string* error)
		{
			*error = std::string();
			if (ctx == nullptr || host == nullptr || ctx->pIMGUIContext == nullptr)
			{
				*error = "上下文 / IScriptHost / IMGUIContext 取不到";
				return false;
			}
			// design D1：UI=imgui 必须同时开门控 docking 帧路径（否则 UpdateIMGUI 走后摇的 demo 路径、
			// OnFrame 永不被调）。测试已显式设过，这里再钉一次，防调用顺序变化漏设。
			if (EnvTextA("CASCADED_EDITOR_UI") == "imgui")
			{
				::SetEnvironmentVariableA("CASCADED_IMGUI_DOCKING_FRAME", "1");
			}
			auto newWindow = ctx->pWindowSystem->NewWindow(720, 480, windowTitle);
			window = newWindow.lock();
			if (!window)
			{
				*error = "IWindowSystem::NewWindow 返回空弱引用";
				return false;
			}
			host->SetInterfaceInstance(1, kWindowInstanceName, window.get());
			host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx->pWindowSystem);
			{
				auto scheduler = ctx->pThreadManager->NewScheduler();
				auto initializeGraph = castl::make_shared<GPUGraph>();
				ctx->pIMGUIContext->Initialize(ctx->editorConfigPath, window, initializeGraph.get(), ctx->PrepareUiShader());
				ctx->pGPUBackend->ExecuteGraph(scheduler.get(), initializeGraph);
			}
			window->GetWindowSize(width, height);
			{
				// 跑前清 imgui.ini（与既有用例同一口径；本批不做布局持久化）。
				std::error_code ignored;
				std::filesystem::remove("imgui.ini", ignored);
			}
			ImGui::GetIO().IniFilename = nullptr;
			void* handle = window->GetNativeWindowHandle();
			hwnd = handle == nullptr ? nullptr : *static_cast<HWND*>(handle);
			if (hwnd == nullptr)
			{
				*error = "主窗 HWND 为空（IsHungAppWindow 判据不可执行）";
				return false;
			}
			CA_LOG("TestEditorImGuiShell：窗口 {}x{}（HWND 0x{:X}）、IMGUIContext 已初始化、门控帧已开"
			       "（CASCADED_IMGUI_DOCKING_FRAME={}）",
			       width, height, reinterpret_cast<uintptr_t>(hwnd), EnvTextA("CASCADED_IMGUI_DOCKING_FRAME"));
			return true;
		}

		// 合成鼠标 → 探针读数通道（与 TestImGuiAssetBrowser 同一注入约定：连坐标带按钮一起给）。
		void PublishInjection() const
		{
			if (!syntheticMouse)
			{
				::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE", nullptr);
				::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE_BUTTON", nullptr);
				::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE_WHEEL", nullptr);
				return;
			}
			::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE",
			                          (std::to_string(mouseX) + "," + std::to_string(mouseY)).c_str());
			::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE_BUTTON", mouseDown ? "1" : "0");
			::SetEnvironmentVariableA("CASCADED_IMGUI_ASSET_BROWSER_MOUSE_WHEEL",
			                          wheel != 0 ? std::to_string(wheel).c_str() : nullptr);
		}

		bool TrySetFrameCallback()
		{
			if (callbackSet)
			{
				return true;
			}
			uint64_t const handle = std::strtoull(ReadProbeValueTail(readings, "shell_ui_handle").c_str(), nullptr, 10);
			if (handle == 0)
			{
				return false;
			}
			std::vector<unsigned char> tableStorage;
			auto* table = FetchReverseTable<imgui_display__IImGuiUIApi_v2>(
				host, kBindingInterfaceIdimgui_display__IImGuiUI, tableStorage);
			if (table == nullptr)
			{
				CA_LOG_ERR("TestEditorImGuiShell：取不到 IImGuiUI 反向函数表，无法注入帧回调");
				return false;
			}
			ui = static_cast<imgui_display::IImGuiUI*>(table->ResolveImpl(handle));
			if (ui == nullptr)
			{
				CA_LOG_ERR("TestEditorImGuiShell：ResolveImpl(句柄 {}) 返回空，无法注入帧回调",
				           static_cast<unsigned long long>(handle));
				return false;
			}
			ctx->pIMGUIContext->SetFrameCallback(ui);
			callbackSet = true;
			CA_LOG("TestEditorImGuiShell：C++ 帧宿主已把 IImGuiUI（句柄 {}）注入 SetFrameCallback —— OnFrame 从本帧起每帧被调",
			       static_cast<unsigned long long>(handle));
			return true;
		}

		void RunFrame(ImageHandle captureTarget = ImageHandle())
		{
			++frames;
			PublishInjection();
			ctx->pWindowSystem->UpdateSystem();
			++pumps;
			ImGuiIO& io = ImGui::GetIO();
			// 测试进程的窗口可能没有真实前台焦点；每帧补一个"获得焦点"事件，注入的输入才算数。
			io.AddFocusEvent(true);
			if (syntheticMouse)
			{
				io.AddMousePosEvent(mouseX, mouseY);
				io.AddMouseButtonEvent(0, mouseDown);
			}
			(void)host->Tick(0.016);
			if (!callbackSet && allowCallback)
			{
				(void)TrySetFrameCallback();
			}
			ctx->pIMGUIContext->UpdateIMGUI();
			auto scheduler = ctx->pThreadManager->NewScheduler();
			castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
			ctx->pIMGUIContext->PrepareDrawData(graph.get());
			ctx->pIMGUIContext->Draw(graph.get(), captureTarget);
			presentItems = static_cast<int>(ctx->pIMGUIContext->GetWindowHandles().size());
			for (auto& surface : ctx->pIMGUIContext->GetWindowHandles())
			{
				graph->Present(ImageHandle(surface));
			}
			if (!graph->GetGraphStages().empty() || !graph->GetFinalizePass().m_PresentBackBuffers.empty())
			{
				ctx->pGPUBackend->ExecuteGraph(scheduler.get(), graph);
				++executedFrames;
			}
			else
			{
				++skippedGraphs;
			}
			WriteHostReadings();
		}

		// 呈现证明（交互诊断）：按既有编辑器用例同一机制，登记「下一帧 Present 前捕获」窗口 backbuffer，
		// 跑一帧含 Present 的图，读回并采样 SceneView 内容区中心（三角红 / 清屏绿都算渲染成功）。
		// 结果写进 `shell_present_proof`（ok=1/0 + 采样点 + 字节 + 色序 + backbuffer 尺寸）。
		// 若没有可呈现的窗口句柄、Readback 被拒绝或 3 秒内捕获不到，都写成显式原因（不静默、不无限等）。
		void CaptureWindowPresentProof()
		{
			if (ctx == nullptr || window == nullptr || ctx->pIMGUIContext == nullptr)
			{
				presentProof = "no-context";
				return;
			}
			if (presentItems <= 0)
			{
				presentProof = "no-present-items";
				return;
			}
			auto const handles = ctx->pIMGUIContext->GetWindowHandles();
			if (handles.empty())
			{
				presentProof = "no-window-handle";
				return;
			}
			auto surface = handles.front();
			auto const& descriptor = surface->GetBackbufferDescriptor();
			if (descriptor.width == 0u || descriptor.height == 0u)
			{
				presentProof = "bad-backbuffer";
				return;
			}
			uint64_t const bytes = GetImageByteSize(descriptor.width, descriptor.height, descriptor.format);
			if (bytes == 0u)
			{
				presentProof = "unsupported-format";
				return;
			}
			std::vector<uint8_t> pixels(static_cast<std::size_t>(bytes), 0u);
			auto token = ctx->pGPUBackend->Readback(ImageHandle(surface), pixels);
			if (!token)
			{
				presentProof = "readback-rejected";
				return;
			}
			RunFrame();
			auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
			while (!token->IsReady() && std::chrono::steady_clock::now() < deadline)
			{
				RunFrame();
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			if (!token->IsReady())
			{
				presentProof = "capture-timeout";
				return;
			}
			cacore::Rect<float> content{};
			int clientWidth = 0;
			int clientHeight = 0;
			window->GetWindowSize(clientWidth, clientHeight);
			if (clientWidth <= 0 || clientHeight <= 0)
			{
				presentProof = "bad-client";
				return;
			}
			if (!ctx->pIMGUIContext->GetSceneViewContentRect(0, &content) || content.width <= 0.0f ||
			    content.height <= 0.0f)
			{
				presentProof = "no-content-rect";
				return;
			}
			uint32_t const sampleX = static_cast<uint32_t>((content.x + content.width * 0.5f) *
				static_cast<float>(descriptor.width) / static_cast<float>(clientWidth));
			uint32_t const sampleY = static_cast<uint32_t>((content.y + content.height * 0.5f) *
				static_cast<float>(descriptor.height) / static_cast<float>(clientHeight));
			if (sampleX >= descriptor.width || sampleY >= descriptor.height)
			{
				presentProof = "sample-out-of-range";
				return;
			}
			bool const bgra = descriptor.format == ETextureFormat::E_B8G8R8A8_UNORM;
			// 多点取样：SceneView 中心（判渲染）+ 左上角 / 右下角 / 底边中点。
			// 「交换链里画面正确但屏幕白」时，这四个点能区分「整张图都没画」与「只画了上半部分」。
			struct ProofPoint
			{
				char const* name;
				uint32_t x;
				uint32_t y;
			};
			ProofPoint const points[] = {
				{ "scene", sampleX, sampleY },
				{ "tl", 10u, 10u },
				{ "br", descriptor.width > 20u ? descriptor.width - 10u : 0u,
					descriptor.height > 20u ? descriptor.height - 10u : 0u },
				{ "bc", descriptor.width / 2u, descriptor.height > 20u ? descriptor.height - 10u : 0u },
			};
			std::string sampleText;
			bool rendered = false;
			for (ProofPoint const& point : points)
			{
				std::size_t const index =
					(static_cast<std::size_t>(point.y) * descriptor.width + point.x) * 4u;
				if (point.x >= descriptor.width || point.y >= descriptor.height || index + 3u >= pixels.size())
				{
					sampleText += std::string(" ") + point.name + "=oob";
					continue;
				}
				uint8_t const b0 = pixels[index];
				uint8_t const b1 = pixels[index + 1];
				uint8_t const b2 = pixels[index + 2];
				uint8_t const b3 = pixels[index + 3];
				int const red = bgra ? b2 : b0;
				int const green = b1;
				int const blue = bgra ? b0 : b2;
				// SceneView 内容区中心在三角形里（设计 D4 写死红 255,0,0）；若中心落在清屏 (0,128,0) 也算渲染成功
				// （布局异常时中心可能是背景，但画面仍是壳的）。
				if (std::string(point.name) == "scene")
				{
					rendered = (red == 255 && green == 0 && blue == 0 && b3 == 255) ||
						(red == 0 && green == 127 && blue == 0);
				}
				sampleText += std::string(" ") + point.name + "=(" + std::to_string(point.x) + "," +
					std::to_string(point.y) + ":" + std::to_string(b0) + "," + std::to_string(b1) + "," +
					std::to_string(b2) + "," + std::to_string(b3) + ")";
			}
			ImGuiIO& proofIo = ImGui::GetIO();
			presentProof = std::string("ok=") + (rendered ? "1" : "0") + sampleText + " order=" +
				(bgra ? "BGRA" : "RGBA") + " backbuffer=" + std::to_string(descriptor.width) + "x" +
				std::to_string(descriptor.height) + " client=" + std::to_string(clientWidth) + "x" +
				std::to_string(clientHeight) + " display=" + std::to_string(static_cast<int>(proofIo.DisplaySize.x)) +
				"x" + std::to_string(static_cast<int>(proofIo.DisplaySize.y)) + " fbscale=" +
				std::to_string(proofIo.DisplayFramebufferScale.x) + "x" +
				std::to_string(proofIo.DisplayFramebufferScale.y);
			CA_LOG("TestEditorImGuiShell 呈现证明（Present 前窗口 backbuffer 回读）：{}", presentProof);
		}

		// C++ 侧才有的读数（ImGui 平台视口 / Win32 消息泵 / 窗矩形与 dock 状态）写进壳的读数文件：
		// 六窗、内容区、平台视口数、泵计数、hung 判据都从这一份文件核（design D7）。
		void WriteHostReadings() const
		{
			if (readings.empty())
			{
				return;
			}
			std::ofstream out(readings, std::ios::app);
			if (!out)
			{
				return;
			}
			out << "shell_frame=" << frames << "\n";
			out << "shell_pump=" << pumps << "\n";
			out << "shell_platform_viewports=" << ImGui::GetPlatformIO().Viewports.Size << "\n";
			out << "shell_hung=" << (hwnd != nullptr && ::IsHungAppWindow(hwnd) ? 1 : 0) << "\n";
			// 交互白窗定位读数：每帧是否组了图、执行了几次、跳过几次、窗口是否最小化、客户区尺寸。
			out << "shell_present_items=" << presentItems << "\n";
			out << "shell_executed_frames=" << executedFrames << "\n";
			out << "shell_skipped_graphs=" << skippedGraphs << "\n";
			out << "shell_present_proof=" << presentProof << "\n";
			out << "shell_minimized=" << (window != nullptr && window->GetWindowMinimized() ? 1 : 0) << "\n";
			// ImGui 本节产生的顶点/索引数：0 = 壳这一帧没画东西（m_Draw=false ⇒ 无窗口 pass ⇒ 无 Present）。
			{
				ImDrawData* drawData = ImGui::GetDrawData();
				out << "shell_imgui_vtx=" << (drawData != nullptr ? drawData->TotalVtxCount : -1) << "\n";
				out << "shell_imgui_idx=" << (drawData != nullptr ? drawData->TotalIdxCount : -1) << "\n";
			}
			{
				int clientWidth = 0;
				int clientHeight = 0;
				if (window != nullptr)
				{
					window->GetWindowSize(clientWidth, clientHeight);
				}
				out << "shell_client=" << clientWidth << "x" << clientHeight << "\n";
				// 交换链实际尺寸：与客户区不等 = 交换链没跟着 resize，右侧会出现未上屏黑带。
				if (window != nullptr)
				{
					auto surface = ctx->pGPUBackend->GetWindowHandle(window);
					if (surface != nullptr)
					{
						auto const& descriptor = surface->GetBackbufferDescriptor();
						out << "shell_backbuffer=" << descriptor.width << "x" << descriptor.height << "\n";
					}
					else
					{
						out << "shell_backbuffer=-\n";
					}
				}
			}
			// 4.1 拖回诊断（只在拖动/拖放期间写）：ImGui 的跨视口停靠要两件事同时成立——① 被拖窗口
			// 是 g.MovingWindow 且点击偏移落在标题栏内（才会 SetDragDropPayload(WINDOW)）；② 目标宿主
			// 窗口的 DockNodeUpdate 里 AcceptDragDropPayload 看到这个载荷。读数分开记，卡在哪步一眼能看。
			{
				ImGuiContext* imguiContext = ImGui::GetCurrentContext();
				if (imguiContext != nullptr &&
				    (imguiContext->MovingWindow != nullptr || imguiContext->DragDropActive))
				{
					out << "shell_drag_moving="
					    << (imguiContext->MovingWindow != nullptr ? imguiContext->MovingWindow->Name : "-") << "\n";
					out << "shell_drag_payload="
					    << (imguiContext->DragDropActive &&
					                imguiContext->DragDropPayload.IsDataType(IMGUI_PAYLOAD_TYPE_WINDOW)
					            ? 1
					            : 0)
					    << "\n";
					out << "shell_drag_clickoffset=" << imguiContext->ActiveIdClickOffset.x << ","
					    << imguiContext->ActiveIdClickOffset.y << "\n";
					out << "shell_drag_mouse=" << imguiContext->IO.MousePos.x << "," << imguiContext->IO.MousePos.y
					    << "\n";
					out << "shell_drag_hovered="
					    << (imguiContext->HoveredWindow != nullptr ? imguiContext->HoveredWindow->Name : "-") << "\n";
				}
			}
			cacore::Rect<float> dockRoot{};
			if (ctx->pIMGUIContext->GetDockSpaceRootRect(&dockRoot))
			{
				out << "shell_dock_root=" << dockRoot.x << "," << dockRoot.y << "," << dockRoot.width << ","
				    << dockRoot.height << "\n";
			}
			else
			{
				out << "shell_dock_root=-\n";
			}
			struct NamedWindow
			{
				char const* key;
				char const* title;
			};
			NamedWindow const windows[] = {
				{ "sceneview", "SceneView" },
				{ "asset", "资产浏览器" },
				{ "hierarchy", "Hierarchy" },
				{ "console", "Console" },
				// editor-unity-layout 1.1/1.2：右栏 Inspector 占位窗的矩形读数（值断言在 TestEditorImGuiShell）。
				{ "inspector", "Inspector" },
			};
			for (NamedWindow const& named : windows)
			{
				cacore::Rect<float> rect{};
				if (ctx->pIMGUIContext->GetWindowRect(named.title, &rect))
				{
					out << "shell_winrect_" << named.key << "=" << rect.x << "," << rect.y << "," << rect.width << ","
					    << rect.height << "\n";
				}
				else
				{
					out << "shell_winrect_" << named.key << "=-\n";
				}
				out << "shell_windocked_" << named.key << "="
				    << (ctx->pIMGUIContext->IsWindowDocked(named.title) ? 1 : 0) << "\n";
			}
			// dock-drop-retarget 1.2 / design D5：两窗**当前**节点 ID。节点 ID 事后从 ImGui 状态读回
			//（`GetWindowDockNodeId`），不取任何动作分支自报 —— 分支写什么都不会让这两个键跟着变。
			// 页签合并后两 ID 必须相等（3.1 交互验收逐条核）。
			{
				uint32_t assetNodeId = 0;
				bool const assetNodeOk = ctx->pIMGUIContext->GetWindowDockNodeId("资产浏览器", &assetNodeId);
				out << "shell_dock_node_asset=" << (assetNodeOk ? std::to_string(assetNodeId) : "-") << "\n";
				uint32_t consoleNodeId = 0;
				bool const consoleNodeOk = ctx->pIMGUIContext->GetWindowDockNodeId("Console", &consoleNodeId);
				out << "shell_dock_node_console=" << (consoleNodeOk ? std::to_string(consoleNodeId) : "-") << "\n";
			}
		}
	};

	struct EditorImGuiShellEnvGuard
	{
		~EditorImGuiShellEnvGuard()
		{
			for (char const* name : { "CASCADED_EDITOR", "CASCADED_EDITOR_SHELL", "CASCADED_EDITOR_UI",
				"CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", "CASCADED_EDITOR_SHELL_SELFTEST",
				"CASCADED_EDITOR_PORT", "CASCADED_EDITOR_READINGS_FILE", "CASCADED_EDITOR_STOP",
				"CASCADED_EDITOR_SELFTEST", "CASCADED_EDITOR_SOURCE_DISPLAY", "CASCADED_EDITOR_PROJECT_ROOT",
				"CASCADED_EDITOR_WEBVIEW2_DATA", "CASCADED_IMGUI_DOCKING_FRAME", "CASCADED_IMGUI_CJK_FONT",
				"CASCADED_IMGUI_ASSET_BROWSER", "CASCADED_IMGUI_ASSET_BROWSER_MODE",
				"CASCADED_IMGUI_ASSET_BROWSER_MOUSE", "CASCADED_IMGUI_ASSET_BROWSER_MOUSE_BUTTON",
				"CASCADED_IMGUI_ASSET_BROWSER_MOUSE_WHEEL", "CASCADED_CEF_PANEL_URL", "CASCADED_CEF_PANEL_MOUSE",
				"CASCADED_CEF_PANEL_MOUSE_BUTTON", "CASCADED_CEF_PANEL_MOUSE_WHEEL", "CASCADED_CEF_CDP_PORT",
				"CASCADED_CEF_GATE",
				// editor-agent-control 1.1：agent 门控与进程内通道变量（与 ImGuiAssetBrowserEnvGuard 同口径）。
				"CASCADED_EDITOR_AGENT", "CASCADED_AGENT_REQUEST_ID", "CASCADED_AGENT_READY",
				"CASCADED_AGENT_TICK" })
			{
				::SetEnvironmentVariableA(name, nullptr);
			}
		}
	};
}

void TestEditorImGuiShell(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		CA_LOG("[TestEditorImGuiShell 失败] {}: {}", code, detail.c_str());
		throw std::runtime_error(code);
	};

	// ---- 0. 环境清理（异常路径也清）+ 三变体 ----
	EditorImGuiShellEnvGuard envGuard;
	std::string const selftest = EnvTextA("CASCADED_EDITOR_SHELL_SELFTEST");
	bool const noUi = selftest == "no-ui";
	bool const noFrameHost = selftest == "no-frame-host";
	if (!selftest.empty() && !noUi && !noFrameHost)
	{
		fail("E_EDITORSHELL_SELFTEST", "未知的自检变体 CASCADED_EDITOR_SHELL_SELFTEST=\"" + selftest +
			"\"（只认 no-ui / no-frame-host）");
	}

	cs_script::IScriptHost* host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (host == nullptr || !host->IsAvailable())
	{
		fail("E_EDITORSHELL_HOST", "IScriptHost 取不到或托管侧不可用");
	}
	if (ctx.pIMGUIContext == nullptr)
	{
		fail("E_EDITORSHELL_CONTEXT", "IMGUIContext 取不到");
	}

	std::filesystem::create_directories("test_output");
	// 会话读数文件：编辑器服务行 + ImGui 壳 `shell_*` + C++ 帧宿主读数都在这一份（ReadProbeValue 取最后一值）。
	char const* const readingsPath = "test_output/TestEditorImGuiShell_editor.txt";
	{
		std::error_code ignored;
		std::filesystem::remove(readingsPath, ignored);
	}
	// 服务端口 18491（避开既有 18390-18399、18490、18498/18499）。
	int const port = 18491;

	// 资产浏览器的真实根口径（与 TestImGuiAssetBrowser 相同）：工程根 = 资源根的上级，源显示 on ⇒ 69 条
	//（34 文件 + 1 source-omitted + 34 个 shader-module）。
	std::filesystem::path const realProjectRoot = std::filesystem::path(ctx.resourcePath).parent_path();

	::SetEnvironmentVariableA("CASCADED_EDITOR", "1");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", std::to_string(port).c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", readingsPath);
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL_SELFTEST", selftest.empty() ? nullptr : selftest.c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", "on");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", realProjectRoot.string().c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", nullptr);
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE", nullptr);
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", nullptr);
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_WHEEL", nullptr);
	// 门控从调用方继承（4.2 的红态构造：`CASCADED_CEF_GATE=no-cef-init|snapshot-fallback` 由外部带进来）。
	// 这里只**透传**，不能清掉 —— 清掉的话红态永远构造不出来，用例就成了常绿。
	std::string const cefGate = EnvTextA("CASCADED_CEF_GATE");
	::SetEnvironmentVariableA("CASCADED_CEF_GATE", cefGate.empty() ? nullptr : cefGate.c_str());
	// 4.2 实时性判据在 D1a 动态页上取（assets.html 是静态页，CEF 只在内容变化时出帧；
	// windowless_frame_rate 是上限不是保证）。headless 先起 D1a，实时性核完再切回 assets.html；
	// 交互模式默认起 assets.html（要真点树、截图）。
	//
	// 截图钩子（5.2，测试侧）：交互模式（不带 --headless）下，调用方**显式**设了
	// `CASCADED_CEF_PANEL_URL`（例如 D1a 动态页，用来拍"间隔 ≥30 回调帧的两张面板截图"）或
	// `CASCADED_CEF_GATE`（例如 no-cef-init，用来拍"显式错误态"）时，进入**截图保持模式**：
	//   * 面板 URL 原样保留（不覆盖成 assets.html）；
	//   * 跳过 assets.html 专属断言（资产树 69 条）与读数键/帧计数断言 —— 这些在 D1a 页或错误态下
	//     本来就不成立，不是放松判据：默认路径（两个变量都没设）逐字不变，headless 路径逐字不变。
	//   * 跑到第 6 段交互保持循环，供主循环 PrintWindow 截图，关窗后走正常关停。
	// 判据不因此变弱：`CASCADED_CEF_PANEL_URL`/`CASCADED_CEF_GATE` 只有外部显式设置时才走这条路。
	std::string const presetPanelUrl = EnvTextA("CASCADED_CEF_PANEL_URL");
	bool const cefScreenshotHold =
		ctx.headlessFrames == 0 && (!presetPanelUrl.empty() || !cefGate.empty());
	std::string d1aUrl;
	if (ctx.headlessFrames > 0)
	{
		std::filesystem::path const testPage =
			realProjectRoot / "Test" / "CefOsrSpike" / "resources" / "test-page.html";
		std::wstring const widePath = testPage.wstring();
		d1aUrl = "file:///";
		for (wchar_t character : widePath)
		{
			d1aUrl.push_back(character == L'\\' ? '/' : static_cast<char>(character));
		}
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_URL", d1aUrl.c_str());
	}
	else if (!presetPanelUrl.empty())
	{
		// 截图钩子：保留调用方显式设置的 URL（D1a 动态页）。
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_URL", presetPanelUrl.c_str());
	}
	else
	{
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_URL", nullptr);
	}
	// 1.1：UI=imgui 必须同时开 docking 门控帧（design D1）。负控变体不设 UI（webview 默认）。
	::SetEnvironmentVariableA("CASCADED_IMGUI_DOCKING_FRAME", "1");
	// 中文窗标题「资产浏览器」需要 CJK 字体（与 TestImGuiAssetBrowser 同一门控）。
	::SetEnvironmentVariableA("CASCADED_IMGUI_CJK_FONT", "1");
	if (noUi)
	{
		::SetEnvironmentVariableA("CASCADED_EDITOR_UI", nullptr);
		::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL", "off");
	}
	else
	{
		::SetEnvironmentVariableA("CASCADED_EDITOR_UI", "imgui");
		// 故意不设 CASCADED_EDITOR_SHELL：UI=imgui 必须**强制**仅后端（读数 shell=off 自证）。
		::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL", nullptr);
	}

	// ---- 1. 编辑器载体：建窗 + 登记 + Initialize（第一帧 Tick 由 Host 走状态机）----
	EditorImGuiFrameHost frameHost;
	frameHost.ctx = &ctx;
	frameHost.host = host;
	frameHost.readings = readingsPath;
	frameHost.syntheticMouse = ctx.headlessFrames > 0;
	frameHost.allowCallback = !noFrameHost;
	if (ctx.headlessFrames == 0) frameHost.windowTitle = "Cascaded Editor";
	std::string initError;
	if (!frameHost.Initialize(&initError))
	{
		fail("E_EDITORSHELL_INIT", initError);
	}
	int const baselineWindowCount = ctx.pWindowSystem->GetWindowCount();
	{
		int32_t const firstTick = host->Tick(0.016);
		if (firstTick != 1)
		{
			fail("E_EDITORSHELL_TICK", "首次 Tick 回值 " + std::to_string(firstTick) + "，期望 1");
		}
		if (ctx.pWindowSystem->GetWindowCount() != baselineWindowCount)
		{
			fail("E_EDITORSHELL_STARTUP_WINDOW", "首次脚本 Tick 创建或关闭了额外的引擎窗口");
		}
	}

	auto readText = [&readingsPath](char const* key) { return ReadProbeValueTail(readingsPath, key); };
	auto readInt = [&readingsPath](char const* key) -> long long {
		return std::strtoll(ReadProbeValueTail(readingsPath, key).c_str(), nullptr, 10);
	};
	auto runFrames = [&frameHost](int count) {
		for (int index = 0; index < count; ++index)
		{
			frameHost.RunFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	auto waitForReading = [&](char const* key, long long target, int timeoutMs) -> bool {
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			if (readInt(key) >= target)
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrames(1);
		}
	};
	auto waitForValue = [&](char const* key, std::string const& expected, int timeoutMs) -> bool {
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			if (readText(key) == expected)
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrames(1);
		}
	};
	auto requireReadings = [&](std::initializer_list<char const*> keys) {
		for (char const* key : keys)
		{
			if (readText(key).empty())
			{
				fail("E_EDITORSHELL_READING_MISSING", std::string("新壳读数缺键：") + key +
					"（读数文件 " + readingsPath + "；design D7 缺一键判红）");
			}
		}
	};
	// 3.3 视图跟随判据的读数解析：页面视口（window.innerWidth/innerHeight，CDP oracle）、当前 CEF 视图、
	// 纹理、内容区矩形四者逐值相等（容差 ≤1 物理像素）。视图尺寸跟随面板内容区 ⇒ 纹理 1:1、不拉伸。
	auto parseCefSize = [](std::string const& text, int* width, int* height) {
		return std::sscanf(text.c_str(), "%dx%d", width, height) == 2;
	};
	auto cefViewMatchesContent = [&]() {
		cacore::Rect<float> rect{};
		if (std::sscanf(readText("cef_view_rect").c_str(), "%f,%f,%f,%f", &rect.x, &rect.y, &rect.width,
		                &rect.height) != 4)
		{
			return false;
		}
		int pageWidth = 0;
		int pageHeight = 0;
		int viewWidth = 0;
		int viewHeight = 0;
		int textureWidth = 0;
		int textureHeight = 0;
		if (!parseCefSize(readText("cef_page_size"), &pageWidth, &pageHeight) ||
		    !parseCefSize(readText("cef_view_size"), &viewWidth, &viewHeight) ||
		    !parseCefSize(readText("cef_texture"), &textureWidth, &textureHeight) || pageWidth <= 0 || pageHeight <= 0 ||
		    viewWidth <= 0 || viewHeight <= 0)
		{
			return false;
		}
		int const rectWidth = static_cast<int>(std::lround(rect.width));
		int const rectHeight = static_cast<int>(std::lround(rect.height));
		return std::abs(pageWidth - rectWidth) <= 1 && std::abs(pageHeight - rectHeight) <= 1 &&
		       std::abs(viewWidth - rectWidth) <= 1 && std::abs(viewHeight - rectHeight) <= 1 &&
		       std::abs(textureWidth - viewWidth) <= 1 && std::abs(textureHeight - viewHeight) <= 1;
	};
	auto waitForCefViewMatch = [&](int timeoutMs) {
		auto const startedAt = std::chrono::steady_clock::now();
		int consecutive = 0;
		while (true)
		{
			consecutive = cefViewMatchesContent() ? consecutive + 1 : 0;
			if (consecutive >= 3)
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrames(1);
		}
	};

	// ---- 负控变体（no-ui）：UI 未设 ⇒ ImGui 壳 MUST NOT 被创建 ----
	if (noUi)
	{
		runFrames(60);
		HostProbeReadings editorReadings;
		if (ctx.headlessFrames > 0)
		{
			// 仅后端就绪读数从本用例自己的 stdout 日志里读（headless 才有重定向）；交互模式跳过这条等待。
			auto const startedAt = std::chrono::steady_clock::now();
			bool ready = false;
			while (true)
			{
				if (ReadEditorReadings(readingsPath, &editorReadings) &&
				    editorReadings.Get("state") == "running" && editorReadings.Get("shell") == "off")
				{
					ready = true;
					break;
				}
				double const elapsedMs =
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
				if (elapsedMs > 40000.0)
				{
					break;
				}
				runFrames(1);
			}
			if (!ready)
			{
				fail("E_EDITORSHELL_NEG_READY", "仅后端服务 40 秒内没有 state=running + shell=off（state=" +
					editorReadings.Get("state") + "、shell=" + editorReadings.Get("shell") + "）");
			}
		}
		if (!readText("shell_ui_handle").empty() || !readText("shell_onframe").empty())
		{
			fail("E_EDITORSHELL_NEG_UI", "UI 未设却出现了 ImGui 壳读数（shell_ui_handle=[" + readText("shell_ui_handle") +
				"]、shell_onframe=[" + readText("shell_onframe") + "]）—— 负控失败：ImGui 壳被创建了");
		}
		if (ctx.pWindowSystem->GetWindowCount() > baselineWindowCount)
		{
			fail("E_EDITORSHELL_NEG_WINDOW", "UI 未设（webview 默认）窗口计数 " +
				std::to_string(ctx.pWindowSystem->GetWindowCount()) + " > 基线 " +
				std::to_string(baselineWindowCount) + "（不该新建壳窗）");
		}
		CA_LOG("TestEditorImGuiShell 负控通过：UI 未设 ⇒ state={} shell={}、无 shell_* 读数、窗口计数 {} = 基线 {}"
		       "（ImGui 壳未创建）",
		       editorReadings.Get("state"), editorReadings.Get("shell"), ctx.pWindowSystem->GetWindowCount(),
		       baselineWindowCount);
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
		runFrames(4);
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
		return;
	}

	// ---- 2. 等 C# ImGui 壳建好（写 shell_ui_handle）并由帧宿主注入回调 ----
	// 红态（no-frame-host）故意不注入：跑同样帧数后 OnFrame 计数必须还是 0，用例据此判红。
	if (noFrameHost)
	{
		runFrames(20);
		// 红态也要干净收尾：控制器/UDF 必须在判红之前关掉（漏挂会留下 Edge 进程与 UDF 锁）。
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
		runFrames(6);
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
		// 红态：帧宿主没注入回调 ⇒ OnFrame 不被调、五窗不存在。用命名错误码判红（证据里这条必须失败）。
		cacore::Rect<float> sceneRect{};
		fail("E_EDITORSHELL_NO_ONFRAME",
			"红态构造（CASCADED_EDITOR_SHELL_SELFTEST=no-frame-host）：帧宿主没有注入 IImGuiUI 回调 ⇒ OnFrame 调用数 "
			"shell_onframe=" + readText("shell_onframe") + "（应为 0）、SceneView 窗存在=" +
				(ctx.pIMGUIContext->GetWindowRect("SceneView", &sceneRect) ? "1" : "0") +
				"（应为 0）；壳句柄=" + readText("shell_ui_handle") + "；关停收尾=" +
				readText("shell_udf_cleanup"));
	}
	{
		auto const startedAt = std::chrono::steady_clock::now();
		while (!frameHost.callbackSet)
		{
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 40000.0)
			{
				break;
			}
			runFrames(1);
		}
	}
	if (!frameHost.callbackSet)
	{
		fail("E_EDITORSHELL_NO_UI",
			"40 秒内没有读到 shell_ui_handle（C# ImGui 壳没起来；shell_error=" + readText("shell_error") +
				"、shell_panel_error=" + readText("shell_panel_error") + "）");
	}

	auto shutdownShell = [&]() {
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
		auto const startedAt = std::chrono::steady_clock::now();
		while (readText("shell_shutdown") != "1")
		{
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 20000.0)
			{
				fail("E_EDITORSHELL_SHUTDOWN", "20 秒内没有关停读数 shell_shutdown=1（shell_error=" +
					readText("shell_error") + "）—— CEF 面板的关停落点没挂上");
			}
			runFrames(1);
		}
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
		std::string const cleanup = readText("shell_udf_cleanup");
		if (cleanup.empty() || cleanup == "-")
		{
			fail("E_EDITORSHELL_UDF_CLEANUP", "关停后没有 UDF 残留检查读数（shell_udf_cleanup=[" + cleanup + "]）");
		}
		// 4.2 换血：asset_closed=1（WebView2 控制器 Close）→ cef_closed=1 + cef_browser_closed 读数。
		if (readText("cef_closed") != "1")
		{
			fail("E_EDITORSHELL_CONTROLLER", "关停后 CefPanelHost 没有写 cef_closed=1（cef_closed=[" +
				readText("cef_closed") + "]）");
		}
		if (readText("cef_browser_closed") == "-" || readText("cef_browser_closed").empty())
		{
			fail("E_EDITORSHELL_CEF_BROWSER_CLOSED", "关停后没有 cef_browser_closed 读数（值=[" +
				readText("cef_browser_closed") + "]）");
		}
		CA_LOG("TestEditorImGuiShell 关停通过：shell_shutdown=1、cef_closed=1、cef_browser_closed={}、UDF 收尾={}"
		       "（partial:N 为平台锁文件的既有行为，如实记录不判失败）", readText("cef_browser_closed"), cleanup);
	};
	// ---- 6. 交互模式：持续渲染供截图（PrintWindow 不置前，主循环做视觉验收）----
	if (ctx.headlessFrames == 0)
	{
		// 交互白窗定位：进交互前先打一次窗口可见性（PrintWindow 对不可见/最小化窗口通常抓不到 flip 内容）。
		CA_LOG("TestEditorImGuiShell 交互模式就绪：窗口标题 \"{}\" —— 五窗（SceneView 当前场景 / 资产浏览器树 / "
		       "Hierarchy / Console）可见，可拖资产浏览器标签出主窗验证平台视口；PrintWindow 抓窗核对，关主窗退出。"
		       "窗口状态：IsWindowVisible={} IsIconic={} 前台={}（前台只作诊断，不置前）",
		       frameHost.windowTitle, frameHost.hwnd != nullptr && ::IsWindowVisible(frameHost.hwnd) ? 1 : 0,
		       frameHost.hwnd != nullptr && ::IsIconic(frameHost.hwnd) ? 1 : 0,
		       frameHost.hwnd != nullptr && ::GetForegroundWindow() == frameHost.hwnd ? 1 : 0);
		long long holdFrames = 0;
		while (!frameHost.window->WindowShouldClose())
		{
			frameHost.RunFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(16));
			++holdFrames;
			// 每 ~5 秒（以及开场第 30 帧）做一次「Present 前窗口 backbuffer 回读」呈现证明并打印计数：
			// present/executed/skipped 与 proof 一起，直接区分「没渲染」与「渲染了抓不到」。
			if ((holdFrames % 300) == 0 || holdFrames == 30)
			{
				// 视口几何（stderr）：minimized / draw / imguisize / windowsize / backbuffer 逐项对照，
				// 交换链没跟着 resize 时这里直接能看到 backbuffer 与 windowsize 不等。
				ctx.pIMGUIContext->LogViewports();
				frameHost.CaptureWindowPresentProof();
				CA_LOG("TestEditorImGuiShell 交互停留：帧 {}、OnFrame {}、present {}、executed {}、skipped {}、"
				       "client={}、minimized={}、platform_viewports={}；present_proof={}",
				       frameHost.frames, readInt("shell_onframe"), frameHost.presentItems, frameHost.executedFrames,
				       frameHost.skippedGraphs, readText("shell_client"), readText("shell_minimized"),
				       readInt("shell_platform_viewports"), readText("shell_present_proof"));
			}
		}
		CA_LOG("TestEditorImGuiShell 交互停留结束：窗口已关");
		shutdownShell();
		return;
	}

	// ---- 3. 1.1：OnFrame 每帧递增 + 五窗 + dock 主机 + 无 WebView2 壳窗 + state=running/shell=off ----
	{
		long long const before = readInt("shell_onframe");
		runFrames(5);
		long long const after = readInt("shell_onframe");
		if (after - before != 5)
		{
			fail("E_EDITORSHELL_ONFRAME", "OnFrame 没有每帧被调：5 帧里 shell_onframe " + std::to_string(before) +
				"→" + std::to_string(after) + "（期望 +5；帧宿主没把 IImGuiUI 接上？）");
		}
		CA_LOG("TestEditorImGuiShell 1.1：OnFrame 每帧递增通过（{} → {}，5 帧 +5）",
		       std::to_string(before), std::to_string(after));
	}
	HostProbeReadings editorReadings;
	if (ctx.headlessFrames > 0)
	{
		auto const startedAt = std::chrono::steady_clock::now();
		bool ready = false;
		while (true)
		{
			if (ReadEditorReadings(readingsPath, &editorReadings))
			{
				if (editorReadings.Get("state") == "running" && editorReadings.Get("shell") == "off")
				{
					ready = true;
					break;
				}
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 40000.0)
			{
				break;
			}
			runFrames(1);
		}
		if (!ready)
		{
			fail("E_EDITORSHELL_READY", "40 秒内没有拿到 state=running + shell=off（state=" +
				editorReadings.Get("state") + "、shell=" + editorReadings.Get("shell") + "、error=" +
				editorReadings.Get("error") + "）—— UI=imgui 必须强制仅后端");
		}
		if (editorReadings.Get("controller") != "0" || editorReadings.Get("dockController") != "0")
		{
			fail("E_EDITORSHELL_SHELL_WINDOW", "UI=imgui 却建了 WebView2 编辑器壳控制器（controller=" +
				editorReadings.Get("controller") + "、dockController=" + editorReadings.Get("dockController") +
				"）—— 强制仅后端没生效");
		}
		CA_LOG("TestEditorImGuiShell 1.1：state={} shell={} controller={} dockController={} objects={}",
		       editorReadings.Get("state"), editorReadings.Get("shell"), editorReadings.Get("controller"),
		       editorReadings.Get("dockController"), editorReadings.Get("objects"));
	}
	if (ctx.pWindowSystem->GetWindowCount() > baselineWindowCount)
	{
		fail("E_EDITORSHELL_WINDOW_COUNT", "无 WebView2 壳窗却多了 IWindowSystem 窗口：计数 " +
			std::to_string(ctx.pWindowSystem->GetWindowCount()) + " > 基线 " + std::to_string(baselineWindowCount));
	}
	{
		cacore::Rect<float> dockRoot{};
		if (!ctx.pIMGUIContext->GetDockSpaceRootRect(&dockRoot) || dockRoot.width <= 0.0f || dockRoot.height <= 0.0f)
		{
			fail("E_EDITORSHELL_DOCK", "dock 主机（dockspace 根节点）不存在或尺寸为空");
		}
		for (char const* title : { "SceneView", "资产浏览器", "Hierarchy", "Console", "Inspector" })
		{
			cacore::Rect<float> rect{};
			if (!ctx.pIMGUIContext->GetWindowRect(title, &rect))
			{
				fail("E_EDITORSHELL_WINDOW_MISSING", std::string("六窗判据：窗不存在 —— ") + title);
			}
			if (!ctx.pIMGUIContext->IsWindowDocked(title))
			{
				fail("E_EDITORSHELL_WINDOW_FLOATING", std::string("六窗判据：窗没有 dock 进节点 —— ") + title);
			}
		}
		CA_LOG("TestEditorImGuiShell 1.1：五窗 + dock 主机全部存在并 docked（dock 根 {}x{}）", dockRoot.width,
		       dockRoot.height);
	}
	requireReadings({ "shell_window_sceneview", "shell_window_asset", "shell_window_hierarchy", "shell_window_console",
		"shell_window_inspector", "shell_dock_root", "shell_winrect_sceneview", "shell_winrect_asset",
		"shell_winrect_hierarchy", "shell_winrect_console", "shell_winrect_inspector", "shell_dock_node_asset",
		"shell_dock_node_console" });

	// editor-unity-layout 1.1/1.2（design D3）：默认布局**值断言**（不是键存在）——资产与 Console 同节点
	// 页签、资产页默认选中、左中右的 x 次序、左右栏等宽 ±1px。读数每帧刷新，先给布局收敛留一小段帧；
	// 红态（四条判据任一不满足）最多等 10 秒后逐条判红。
	auto parseRect = [](std::string const& text, cacore::Rect<float>* rect) {
		return std::sscanf(text.c_str(), "%f,%f,%f,%f", &rect->x, &rect->y, &rect->width, &rect->height) == 4;
	};
	auto unityLayoutSatisfied = [&]() {
		std::string const assetNode = readText("shell_dock_node_asset");
		std::string const consoleNode = readText("shell_dock_node_console");
		cacore::Rect<float> hierarchyRect{};
		cacore::Rect<float> sceneRect{};
		cacore::Rect<float> inspectorRect{};
		return !assetNode.empty() && assetNode != "-" && assetNode == consoleNode &&
		       readText("cef_tab_visible") == "1" && parseRect(readText("shell_winrect_hierarchy"), &hierarchyRect) &&
		       parseRect(readText("shell_winrect_sceneview"), &sceneRect) &&
		       parseRect(readText("shell_winrect_inspector"), &inspectorRect) && hierarchyRect.x < sceneRect.x &&
		       sceneRect.x < inspectorRect.x && std::abs(hierarchyRect.width - inspectorRect.width) <= 1.0f;
	};
	{
		auto const startedAt = std::chrono::steady_clock::now();
		while (!unityLayoutSatisfied())
		{
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 10000.0)
			{
				break;
			}
			runFrames(1);
		}
	}
	{
		std::string const assetNode = readText("shell_dock_node_asset");
		std::string const consoleNode = readText("shell_dock_node_console");
		if (assetNode.empty() || assetNode == "-" || consoleNode.empty() || consoleNode == "-")
		{
			fail("E_EDITORSHELL_LAYOUT_NODE_MISSING",
				"默认布局：资产/Console 没有 dock 节点读数（asset=[" + assetNode + "] console=[" + consoleNode + "]）");
		}
		if (assetNode != consoleNode)
		{
			fail("E_EDITORSHELL_LAYOUT_NODE_SEPARATED",
				"底部不是单节点页签：资产节点 " + assetNode + " ≠ Console 节点 " + consoleNode);
		}
		std::string const tabVisible = readText("cef_tab_visible");
		if (tabVisible != "1")
		{
			fail("E_EDITORSHELL_LAYOUT_TAB",
				"默认页签不是资产浏览器：cef_tab_visible=[" + tabVisible + "]（期望 1）");
		}
		cacore::Rect<float> hierarchyRect{};
		cacore::Rect<float> sceneRect{};
		cacore::Rect<float> inspectorRect{};
		std::string const hierarchyText = readText("shell_winrect_hierarchy");
		std::string const sceneViewText = readText("shell_winrect_sceneview");
		std::string const inspectorText = readText("shell_winrect_inspector");
		if (!parseRect(hierarchyText, &hierarchyRect) || !parseRect(sceneViewText, &sceneRect) ||
		    !parseRect(inspectorText, &inspectorRect))
		{
			fail("E_EDITORSHELL_LAYOUT_RECT",
				"默认布局矩形读数解析失败（hierarchy=[" + hierarchyText + "] sceneview=[" + sceneViewText +
					"] inspector=[" + inspectorText + "]）");
		}
		if (!(hierarchyRect.x < sceneRect.x && sceneRect.x < inspectorRect.x))
		{
			fail("E_EDITORSHELL_LAYOUT_ORDER",
				"默认布局 x 次序不对（期望 hierarchy.x < sceneview.x < inspector.x）：" +
					std::to_string(hierarchyRect.x) + " / " + std::to_string(sceneRect.x) + " / " +
					std::to_string(inspectorRect.x));
		}
		if (std::abs(hierarchyRect.width - inspectorRect.width) > 1.0f)
		{
			fail("E_EDITORSHELL_LAYOUT_SYMMETRY",
				"左右栏宽不相等（期望 ±1px）：Hierarchy " + std::to_string(hierarchyRect.width) + "、Inspector " +
					std::to_string(inspectorRect.width));
		}
		CA_LOG("TestEditorImGuiShell 1.1/1.2：Unity 默认布局值断言通过 —— asset=console 节点 {}、cef_tab_visible=1、"
		       "hierarchy.x={} < sceneview.x={} < inspector.x={}、左右栏宽 {} vs {}（±1px）",
		       assetNode, hierarchyRect.x, sceneRect.x, inspectorRect.x, hierarchyRect.width, inspectorRect.width);
	}

	// dock-drop-retarget 1.3：输入转发判定纯函数的三组字面期望（不可见命中→不转 / 可见命中→转 /
	// 未命中→不转）。值由 CefPanelHost.Start 的自检写进读数文件；判定写错时这里是 0,0,0 之类的红值。
	{
		std::string const gateSelfTest = readText("cef_input_gate_selftest");
		if (gateSelfTest != "0,1,0")
		{
			fail("E_EDITORSHELL_INPUT_GATE", "ShouldForwardPanelInput 自检读数应为 0,1,0，实际 [" + gateSelfTest + "]");
		}
	}

	// ---- 4. 2.1：SceneView 内容区 1:1 + 像素（空文档背景 (59,65,69)、容差 ±2、多点）----
	auto contentRect = [&](int sceneId, bool* ok) {
		cacore::Rect<float> rect{};
		*ok = ctx.pIMGUIContext->GetSceneViewContentRect(sceneId, &rect) && rect.width > 0.0f && rect.height > 0.0f;
		return rect;
	};
	auto parseWh = [](std::string const& text, int* widthValue, int* heightValue) {
		return std::sscanf(text.c_str(), "%dx%d", widthValue, heightValue) == 2;
	};
	auto waitForSceneRt = [&](cacore::Rect<float> const& expected, int timeoutMs) -> bool {
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			int rtWidth = 0;
			int rtHeight = 0;
			if (parseWh(readText("shell_scene_rt"), &rtWidth, &rtHeight) &&
			    std::abs(rtWidth - static_cast<int>(std::lround(expected.width))) <= 1 &&
			    std::abs(rtHeight - static_cast<int>(std::lround(expected.height))) <= 1)
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrames(1);
		}
	};
	bool sceneRectOk = false;
	cacore::Rect<float> const sceneContent = contentRect(0, &sceneRectOk);
	if (!sceneRectOk)
	{
		fail("E_EDITORSHELL_SCENE_RECT", "C++ 没有记录 SceneView（scene id 0）的内容区矩形（OnFrame 没调 SceneView？）");
	}
	if (!waitForSceneRt(sceneContent, 40000))
	{
		fail("E_EDITORSHELL_SCENE_RT", "场景纹理尺寸 40 秒内没有 1:1 跟随 SceneView 内容区（shell_scene_rt=" +
			readText("shell_scene_rt") + "、内容区 " + std::to_string(sceneContent.width) + "x" +
			std::to_string(sceneContent.height) + "；shell_scene_error=" + readText("shell_scene_error") + "）");
	}
	auto capturePixels = [&](std::vector<uint8_t>* out, char const* what) {
		ImageHandle const captureRT =
			CreateCaptureRT(ctx, static_cast<uint32_t>(frameHost.width), static_cast<uint32_t>(frameHost.height));
		frameHost.RunFrame(captureRT);
		bool readbackOk = false;
		*out = ReadbackRGBA(ctx, captureRT, static_cast<uint32_t>(frameHost.width),
		                    static_cast<uint32_t>(frameHost.height), &readbackOk);
		if (!readbackOk)
		{
			fail("E_EDITORSHELL_READBACK", std::string(what) + "：ImGui 捕获 RT 读回失败");
		}
	};
	auto samplePixel = [&](std::vector<uint8_t> const& pixels, float x, float y) {
		return PixelAtRGBA(pixels, static_cast<uint32_t>(frameHost.width), static_cast<uint32_t>(frameHost.height), x, y);
	};
	auto nearRgb = [](std::array<uint8_t, 4> const& pixel, int red, int green, int blue, int tolerance) {
		return std::abs(static_cast<int>(pixel[0]) - red) <= tolerance &&
		       std::abs(static_cast<int>(pixel[1]) - green) <= tolerance &&
		       std::abs(static_cast<int>(pixel[2]) - blue) <= tolerance;
	};
	// design D4 写死值：关闭文档的所有样点均为背景 (59,65,69)；容差 ±2。
	int const tolerance = 2;
	auto assertScenePixels = [&](std::vector<uint8_t> const& pixels, cacore::Rect<float> const& content,
	                             char const* stage) {
		int const offsetX = static_cast<int>(std::lround(content.width * 0.1f));
		int const offsetY = static_cast<int>(std::lround(content.height * 0.1f));
		float const left = content.x + static_cast<float>(offsetX);
		float const right = content.x + content.width - static_cast<float>(offsetX);
		float const top = content.y + static_cast<float>(offsetY);
		float const bottom = content.y + content.height - static_cast<float>(offsetY);
		float const centerX = content.x + content.width * 0.5f;
		float const centerY = content.y + content.height * 0.5f;
		struct Sample
		{
			char const* name;
			float x;
			float y;
		};
		Sample const samples[] = {
			{ "左上", left, top }, { "右上", right, top },
			{ "左下", left, bottom }, { "右下", right, bottom },
			{ "中心", centerX, centerY },
		};
		for (Sample const& sample : samples)
		{
			std::array<uint8_t, 4> const pixel = samplePixel(pixels, sample.x, sample.y);
			bool const ok = nearRgb(pixel, 59, 65, 69, tolerance);
			if (!ok)
			{
				fail("E_EDITORSHELL_SCENE_PIXEL",
					std::string("SceneView 像素不符（") + stage + "、" + sample.name + " 点 (" +
						std::to_string(sample.x) + "," + std::to_string(sample.y) + ")）：实际 (" +
						std::to_string(pixel[0]) + "," + std::to_string(pixel[1]) + "," +
						std::to_string(pixel[2]) + ")，期望 " + "(59,65,69)" +
						"（容差 ±2，多点采样）");
			}
		}
		CA_LOG("TestEditorImGuiShell 2.1（{}）：SceneView 内容区 ({:.1f},{:.1f} {:.1f}x{:.1f}) 五点上采样 —— "
		       "四角={}、中心={}",
		       stage, content.x, content.y, content.width, content.height,
		       DescribeRGBA(samplePixel(pixels, left, top)), DescribeRGBA(samplePixel(pixels, centerX, centerY)));
	};
	// 抓一帧并核对像素：内容区在帧之间必须稳定（首帧/改尺寸后布局会收敛，取两次一致的那一帧采样）。
	auto captureAndAssertScene = [&](char const* stage) {
		for (int attempt = 0; attempt < 5; ++attempt)
		{
			bool rectOk = false;
			cacore::Rect<float> const before = contentRect(0, &rectOk);
			if (!rectOk)
			{
				fail("E_EDITORSHELL_SCENE_RECT", std::string("抓帧前 SceneView 内容区矩形丢失（") + stage + "）");
			}
			std::vector<uint8_t> pixels;
			capturePixels(&pixels, stage);
			cacore::Rect<float> const after = contentRect(0, &rectOk);
			if (!rectOk)
			{
				fail("E_EDITORSHELL_SCENE_RECT", std::string("抓帧后 SceneView 内容区矩形丢失（") + stage + "）");
			}
			if (std::fabs(before.x - after.x) <= 1.0f && std::fabs(before.y - after.y) <= 1.0f &&
			    std::fabs(before.width - after.width) <= 1.0f && std::fabs(before.height - after.height) <= 1.0f)
			{
				assertScenePixels(pixels, after, stage);
				return;
			}
			runFrames(2);
		}
		fail("E_EDITORSHELL_SCENE_UNSTABLE", std::string("SceneView 内容区在抓帧前后不稳定，无法按像素判据采样（") +
			stage + "）");
	};
	captureAndAssertScene("初始尺寸");

	// 尺寸变化 ⇒ 场景纹理 1:1 重建（不糊）：改成 1000x640（既有编辑器用例同一组尺寸），再采样一次。
	{
		frameHost.window->SetWindowSize(1000, 640);
		int newWidth = 0;
		int newHeight = 0;
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			frameHost.window->GetWindowSize(newWidth, newHeight);
			if (newWidth >= 900 && newHeight >= 600)
			{
				break;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 20000.0)
			{
				fail("E_EDITORSHELL_RESIZE", "SetWindowSize(1000,640) 后 20 秒内窗口尺寸没跟上（" +
					std::to_string(newWidth) + "x" + std::to_string(newHeight) + "）");
			}
			runFrames(1);
		}
		frameHost.width = newWidth;
		frameHost.height = newHeight;
		runFrames(3);
		bool resizedRectOk = false;
		cacore::Rect<float> const resizedContent = contentRect(0, &resizedRectOk);
		if (!resizedRectOk)
		{
			fail("E_EDITORSHELL_RESIZE_RECT", "改尺寸后 SceneView 内容区矩形丢失");
		}
		if (!waitForSceneRt(resizedContent, 40000))
		{
			fail("E_EDITORSHELL_RESIZE_RT", "改尺寸后场景纹理没有 1:1 重建（shell_scene_rt=" +
				readText("shell_scene_rt") + "、内容区 " + std::to_string(resizedContent.width) + "x" +
				std::to_string(resizedContent.height) + "）—— 拉伸会糊");
		}
		captureAndAssertScene("1000x640");
	}

	// 3.3：CEF 资产面板阶段把窗口拉高到 1800x900。assets.html 的目录行在窄面板（1000 宽 → 内容区约
	// 176 宽）会大量换行，Shaders 行落到 1200px 之外不可点；拉高后内容区约 456×459，目录行在可视区内。
	// 这里不改 SceneView 的像素判据（它在上面的 1000x640 块里已经核过），只是给 CEF 面板一个可点视口。
	if (ctx.headlessFrames > 0)
	{
		frameHost.window->SetWindowSize(1800, 900);
		int appliedWidth = 0;
		int appliedHeight = 0;
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			frameHost.window->GetWindowSize(appliedWidth, appliedHeight);
			if (appliedWidth >= 1700 && appliedHeight >= 850)
			{
				break;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 20000.0)
			{
				fail("E_EDITORSHELL_CEF_RESIZE", "SetWindowSize(1800,900) 后 20 秒内窗口尺寸没跟上（实际 " +
					std::to_string(appliedWidth) + "x" + std::to_string(appliedHeight) + "）");
			}
			runFrames(1);
		}
		frameHost.width = appliedWidth;
		frameHost.height = appliedHeight;
		runFrames(3);
		CA_LOG("TestEditorImGuiShell 3.3：CEF 面板阶段窗口 {}x{}（内容区随 dock 布局实测）", appliedWidth,
		       appliedHeight);
	}

	// ---- 4.2 实时性（headless）：在 D1a 动态页上验帧计数持续前进 ----
	// 为什么在 D1a 页取：assets.html 是静态页，CEF 只在页面内容变化时出帧（`windowless_frame_rate`
	// 是上限不是保证），静态页上「120 帧连续前进」不成立；D1a 页有 rAF 帧计数器。验完切回
	// assets.html（清掉 CASCADED_CEF_PANEL_URL，CefPanelHost 会按编辑器端口导航）。
	if (ctx.headlessFrames > 0)
	{
		{
			// 等 60 帧；红态（no-cef-init / snapshot-fallback / no-vulkan-ext）下 cef_error 立即有值，
			// 提前判红并点名机制，不白等 60 秒。
			auto const warmupDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
			while (readInt("cef_frame_count") < 60)
			{
				std::string const error = readText("cef_error");
				if (!error.empty() && error != "-")
				{
					fail("E_EDITORSHELL_CEF_ERROR", "CEF 面板报错，实时性判据不成立：" + error);
				}
				if (readInt("cef_fallback") == 1)
				{
					fail("E_EDITORSHELL_CEF_FALLBACK", "面板退回了快照纹理（cef_fallback=1、帧数 0）—— "
						"实时性判据必须判红（门控 snapshot-fallback）");
				}
				if (std::chrono::steady_clock::now() > warmupDeadline)
				{
					fail("E_EDITORSHELL_CEF_WARMUP", "60 秒内 CEF 帧计数没到 60（cef_frame_count=" +
						readText("cef_frame_count") + "、cef_started=" + readText("cef_started") +
						"、panel_error=" + readText("shell_panel_error") + "）");
				}
				runFrames(2);
			}
		}
		// (a) 帧节奏：10 个宿主帧里 CEF 帧计数至少 +1（面板真在泵），且不超过宿主帧数（每回调帧只 +1）。
		//     旧「捕获 40 秒内成功 + 10 帧不增」两组的等价物：一个证明"有帧"，一个证明"帧的来源是
		//     CEF 回调而不是宿主帧伪造"。
		{
			long long const framesBefore = readInt("cef_frame_count");
			long long const callbacksBefore = readInt("cef_callback_count");
			runFrames(10);
			long long const frameDelta = readInt("cef_frame_count") - framesBefore;
			long long const callbackDelta = readInt("cef_callback_count") - callbacksBefore;
			if (frameDelta < 1)
			{
				fail("E_EDITORSHELL_CEF_FRAME_STALL", "10 个宿主帧里 CEF 帧计数没有前进（" +
					std::to_string(framesBefore) + "→" + std::to_string(readInt("cef_frame_count")) +
					"；cef_callback_count " + std::to_string(callbacksBefore) + "→" +
					std::to_string(readInt("cef_callback_count")) + "、cef_error=" + readText("cef_error") + "）");
			}
			// 每宿主帧可能泵出多个 CEF 回调帧（宿主帧时长 > 60fps 帧间隔时），所以只判
			// 「帧计数增量不超过回调数增量」= 帧计数确实由 CEF 回调驱动，不按宿主帧数设上限。
			if (callbackDelta < frameDelta)
			{
				fail("E_EDITORSHELL_CEF_FRAME_RATE", "帧计数增量 " + std::to_string(frameDelta) +
					" 大于回调数增量 " + std::to_string(callbackDelta) + "（帧计数不是 CEF 回调驱动的）");
			}
			CA_LOG("TestEditorImGuiShell 4.2 帧节奏：10 宿主帧内 CEF 帧计数 +{}、回调数 +{}", frameDelta,
			       callbackDelta);
		}
		// (b) 连续 120 帧前进（旧「捕获帧差 ≥30」的等价物：实时帧不会停在静态画面上）。
		{
			long long const start = readInt("cef_frame_count");
			auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
			while (readInt("cef_frame_count") - start < 100)
			{
				if (std::chrono::steady_clock::now() > deadline)
				{
					fail("E_EDITORSHELL_CEF_REALTIME", "90 秒内 CEF 帧计数只前进 " +
						std::to_string(readInt("cef_frame_count") - start) + "（< 100；cef_callback_count=" +
						readText("cef_callback_count") + "、cef_error=" + readText("cef_error") + "）");
				}
				runFrames(10);
			}
			CA_LOG("TestEditorImGuiShell 4.2 实时性：D1a 页 CEF 帧计数前进 {} 帧（≥100）",
			       readInt("cef_frame_count") - start);
		}
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_URL", nullptr);
		CA_LOG("TestEditorImGuiShell 4.2：实时性核完，切回 assets.html");
	}

	if (cefScreenshotHold)
	{
		CA_LOG("TestEditorImGuiShell 截图保持模式：跳过 assets.html 内容断言（URL=[{}]、gate=[{}]）—— "
		       "面板按外部指定页/门控运行，本模式只供 PrintWindow 截图，不做内容判据",
		       presetPanelUrl, cefGate);
	}
	else
	{
	// 资产浏览器：CEF 实时帧 + CDP oracle（4.2 换血：语义保持、机制从 WebView2 快照链换成 CEF 链）。
	// 换锚对照见 evidence/4.2-换血对照.txt：asset_nav/asset_capture_ok → cef_frame_count（面板真出帧）；
	// asset_tree_* → cef_tree_*（同一个 AssetTreeScript，端点从 WebView2 换成 CEF 的 CDP 端口）。
	if (!waitForReading("cef_frame_count", 1, 40000))
	{
		fail("E_EDITORSHELL_CEF_FRAME", "CEF 面板 40 秒内没有出帧（cef_started=" + readText("cef_started") +
			"、cef_error=" + readText("cef_error") + "、panel_error=" + readText("shell_panel_error") + "）");
	}
	if (!waitForReading("cef_tree_files", 1, 40000)) fail("E_EDITORSHELL_ASSET_TREE", "Missing asset rows");
	auto const counts = ReadPublishedAssetCounts(readingsPath);
	if (!waitForValue("cef_tree_files", counts.total, 40000))
	{
		fail("E_EDITORSHELL_ASSET_TREE", "资产树条目数 " + readText("cef_tree_files") + " 与 list-assets 不一致（top=[" +
			readText("cef_tree_top") + "]、summary=" + readText("cef_tree_summary") + "、oracle_error=" +
			readText("cef_oracle_error") + "、cef_error=" + readText("cef_error") + "）");
	}
	for (char const* dir : { "Shaders", "Game", "Images" })
	{
		if (!AssetListHas(readText("cef_tree_top"), dir))
		{
			fail("E_EDITORSHELL_ASSET_DIR", std::string("资产树顶层目录缺 ") + dir + "（top=[" +
				readText("cef_tree_top") + "]）");
		}
	}
	if (readText("cef_tree_summary").find(counts.Summary()) == std::string::npos)
	{
		fail("E_EDITORSHELL_ASSET_SUMMARY", "资产树 summary 与 list-assets 不一致：" + readText("cef_tree_summary"));
	}
	CA_LOG("TestEditorImGuiShell 4.2：CEF 实时帧 {} 帧、oracle 资产树 {} 条、top=[{}]、summary={}"
	       "（SceneView 空场景灰底已核）", readInt("cef_frame_count"), readText("cef_tree_files"),
	       readText("cef_tree_top"), readText("cef_tree_summary"));
	// 3.3 视图尺寸跟随（能失败）：CDP oracle 的 window.innerWidth/innerHeight 与 cef_view_rect 宽高
	// 逐值相等（容差 ≤1 物理像素），并且当前视图与纹理都是内容区尺寸（纹理即内容区宽高比、显示 1:1）。
	if (!waitForCefViewMatch(40000))
	{
		fail("E_EDITORSHELL_CEF_VIEW_MATCH",
			"CEF 视图没有跟随面板内容区（cef_view_rect=" + readText("cef_view_rect") + "、cef_view_size=" +
				readText("cef_view_size") + "、cef_page_size=" + readText("cef_page_size") + "、cef_texture=" +
				readText("cef_texture") + "、resizes=" + readText("cef_view_resizes") + "、oracle_error=" +
				readText("cef_oracle_error") + "）—— 判据要求页面视口/视图/内容区逐值相等（±1 物理像素）");
	}
	CA_LOG("TestEditorImGuiShell 3.3 视图跟随：内容区 {}、CEF 视图 {}、页面 innerWidth×innerHeight {}、纹理 {}、"
	       "Resize 次数 {}（逐值相等，容差 ≤1 物理像素）",
	       readText("cef_view_rect"), readText("cef_view_size"), readText("cef_page_size"), readText("cef_texture"),
	       readText("cef_view_resizes"));
	}

	// ---- 5. 4.2：CEF 输入（CEF 原生）/ 消息泵 / 读数键 / 关停 ----
	if (ctx.headlessFrames > 0)
	{
		// (c) 配置键退役断言（旧「配置 8 / 300」两组的等价物）：`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL`
		//     设了也不再产生任何捕获间隔读数 —— 键随快照链一起删掉了；旧键若还活着这条判红。
		{
			::SetEnvironmentVariableA("CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", "8");
			runFrames(10);
			std::string const retired = readText("asset_capture_interval") + readText("shell_capture_interval");
			if (!retired.empty())
			{
				fail("E_EDITORSHELL_CAPTURE_KEY_RETIRED",
					"捕获间隔读数键没退役（asset_capture_interval=[" + readText("asset_capture_interval") +
						"]、shell_capture_interval=[" + readText("shell_capture_interval") + "]）");
			}
			::SetEnvironmentVariableA("CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", nullptr);
			runFrames(2);
		}

		// (d) 输入坐标前提：CEF 视图尺寸跟随面板内容区（3.3；不再固定 1280×720）。
		//     旧「输入补捕帧号 ≤1 / 网页视口与 PNG 收敛到内容区」两组的等价物：命中与换算只依赖
		//     cef_view_rect（内容区，主视口相对坐标）+ oracle 读到的页面视口尺寸，点击前先等到内容区矩形可读。
		auto parseRectText = [](std::string const& text, cacore::Rect<float>* rect) {
			return std::sscanf(text.c_str(), "%f,%f,%f,%f", &rect->x, &rect->y, &rect->width, &rect->height) == 4;
		};
		cacore::Rect<float> viewRect{};
		{
			auto const startedAt = std::chrono::steady_clock::now();
			bool ready = false;
			while (true)
			{
				if (parseRectText(readText("cef_view_rect"), &viewRect) && viewRect.width > 1.0f &&
				    viewRect.height > 1.0f)
				{
					ready = true;
					break;
				}
				double const elapsedMs =
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
				if (elapsedMs > 20000.0)
				{
					break;
				}
				runFrames(1);
			}
			if (!ready)
			{
				fail("E_EDITORSHELL_CEF_VIEW_RECT", "20 秒内没有读到 CEF 面板内容区矩形（cef_view_rect=" +
					readText("cef_view_rect") + "、cef_window_asset=" + readText("cef_window_asset") +
					"、cef_error=" + readText("cef_error") + "）");
			}
		}
		CA_LOG("TestEditorImGuiShell 4.2 输入前置：CEF 帧 {}、视图 {}、内容区 ({:.1f},{:.1f} {:.1f}x{:.1f})",
		       readInt("cef_frame_count"), readText("cef_texture"), viewRect.x, viewRect.y, viewRect.width,
		       viewRect.height);
		// 坐标换算（3.3）：页面坐标 → 主视口相对 = 内容区原点 + 页面坐标 × 内容区宽高 / 页面视口宽高。
		// 页面视口 = CDP oracle 读的 window.innerWidth/innerHeight（= 当前 CEF 视图尺寸），不写死 1280×720。
		int pageWidth = 0;
		int pageHeight = 0;
		if (!parseCefSize(readText("cef_page_size"), &pageWidth, &pageHeight) || pageWidth <= 0 || pageHeight <= 0)
		{
			fail("E_EDITORSHELL_CEF_PAGE_SIZE", "oracle 没有给出页面视口尺寸（cef_page_size=" +
				readText("cef_page_size") + "、oracle_error=" + readText("cef_oracle_error") + "）");
		}
		float shadersX = 0.0f;
		float shadersY = 0.0f;
		float shadersW = 0.0f;
		float shadersH = 0.0f;
		long long const seqBefore = readInt("cef_eval_seq");
		SetEnvironmentVariableA("CASCADED_CEF_PANEL_EVAL", kRevealShadersRow);
		auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (readInt("cef_eval_seq") <= seqBefore && std::chrono::steady_clock::now() < deadline) runFrames(1);
		SetEnvironmentVariableA("CASCADED_CEF_PANEL_EVAL", nullptr);
		std::string const visibleRow = readText("cef_eval_result");
		if (readInt("cef_eval_seq") <= seqBefore ||
			std::sscanf(visibleRow.c_str(), "%f,%f,%f,%f", &shadersX, &shadersY, &shadersW, &shadersH) != 4)
			fail("E_EDITORSHELL_SHADERS_RECT", "Shaders row could not be revealed: " + visibleRow);
		float const pageToViewX = viewRect.width / static_cast<float>(pageWidth);
		float const pageToViewY = viewRect.height / static_cast<float>(pageHeight);
		ImVec2 const shadersPoint(
			viewRect.x + (shadersX + shadersW * 0.5f) * pageToViewX,
			viewRect.y + (shadersY + shadersH * 0.5f) * pageToViewY);
		if (shadersPoint.x < viewRect.x + 2.0f || shadersPoint.x > viewRect.x + viewRect.width - 2.0f ||
		    shadersPoint.y < viewRect.y + 2.0f || shadersPoint.y > viewRect.y + viewRect.height - 2.0f)
		{
			fail("E_EDITORSHELL_SHADERS_VISIBLE",
				"Shaders 点不在 CEF 面板内容区内（点 " + std::to_string(shadersPoint.x) + "," +
					std::to_string(shadersPoint.y) + "、内容区 " + std::to_string(viewRect.x) + "," +
					std::to_string(viewRect.y) + "," + std::to_string(viewRect.width) + "x" +
					std::to_string(viewRect.height) + "、页面坐标 Shaders=" + std::to_string(shadersX) + "," +
					std::to_string(shadersY) + " " + std::to_string(shadersW) + "x" + std::to_string(shadersH) + "）");
		}
		CA_LOG("TestEditorImGuiShell 4.2 坐标前提：内容区 ({:.1f},{:.1f} {:.1f}x{:.1f})、视图 {}、Shaders 页面坐标 "
		       "({:.1f},{:.1f} {:.1f}x{:.1f}) ⇒ 点击主视口坐标 ({:.1f},{:.1f})",
		       viewRect.x, viewRect.y, viewRect.width, viewRect.height, readText("cef_texture"), shadersX, shadersY,
		       shadersW, shadersH, shadersPoint.x, shadersPoint.y);
		// 输入：CEF 原生 SendMouse*（主视口相对坐标）。生产壳的输入链 = 光标/按键 → ImGui 面板命中
		// → CefPanelHost.SendMouseMove/Click；headless 用例走同一链的环境注入通道（CASCADED_CEF_PANEL_MOUSE*）。
		// 注入打戳 / 反映检测在 CefPanelHost 里做（design D6：注入帧号 = 调 SendMouse* 时的 CEF 回调序号，
		// 反映帧号 = 后续帧里 CDP oracle 读到 details.open 变化）。
		std::string const openBefore = readText("cef_tree_open");
		if (AssetListFlag(openBefore, "Shaders") != 1)
		{
			fail("E_EDITORSHELL_OPEN_BASELINE", "点击前 details.open 不是展开态（open=[" + openBefore + "]）");
		}
		long long const injectBefore = readInt("cef_forward_inject");
		std::string const mouse = std::to_string(static_cast<int>(std::lround(shadersPoint.x))) + "," +
		                          std::to_string(static_cast<int>(std::lround(shadersPoint.y)));
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE", mouse.c_str());
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", "1");
		runFrames(2);
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", "0");
		runFrames(2);
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE", nullptr);
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", nullptr);
		if (readInt("cef_forward_inject") <= injectBefore)
		{
			fail("E_EDITORSHELL_FORWARD", "点击没有经 CEF 原生接口转发（cef_forward_inject " +
				std::to_string(injectBefore) + "→" + std::to_string(readInt("cef_forward_inject")) + "、skip=" +
				readText("cef_forward_skip") + "、注入点 " + mouse + "、内容区 " + std::to_string(viewRect.x) + "," +
				std::to_string(viewRect.y) + " " + std::to_string(viewRect.width) + "x" +
				std::to_string(viewRect.height) + "、cef_error=" + readText("cef_error") + "）");
		}
		bool collapsed = false;
		long long releaseWait = 0;
		while (releaseWait < 4000)
		{
			if (AssetListFlag(readText("cef_tree_open"), "Shaders") == 0)
			{
				collapsed = true;
				break;
			}
			runFrames(1);
			++releaseWait;
		}
		if (!collapsed)
		{
			fail("E_EDITORSHELL_COLLAPSE", "点击 Shaders 后 details.open 没有 1→0（open=[" +
				readText("cef_tree_open") + "]、oracle_error=" + readText("cef_oracle_error") + "）");
		}
		// 输入帧号差（design D6）：反映帧 − 注入帧 ≤ 2（首版容差）。补捕 ≤1 的旧判据随快照链退役。
		long long const inject = readInt("cef_input_inject_frame");
		long long const reflect = readInt("cef_input_reflect_frame");
		long long const delta = readInt("cef_input_frame_delta");
		if (inject <= 0 || reflect <= 0)
		{
			fail("E_EDITORSHELL_INPUT_FRAME", "输入帧号/反映帧号没记（inject=" + std::to_string(inject) +
				"、reflect=" + std::to_string(reflect) + "、timeout=" + readText("cef_input_timeout") + "）");
		}
		if (delta < 0 || delta > 2)
		{
			fail("E_EDITORSHELL_INPUT_DELTA", "输入帧号差 " + std::to_string(delta) + "（注入 " +
				std::to_string(inject) + " → 反映 " + std::to_string(reflect) + "），容差 ≤2 个回调帧");
		}
		CA_LOG("TestEditorImGuiShell 4.2：点 Shaders 折叠通过（open 1→0）；输入帧 {} → 反映帧 {}（差 {} ≤ 2）；"
		       "cef_forward_inject {}→{}", inject, reflect, delta, injectBefore, readInt("cef_forward_inject"));

		// (e) 连续交互 6 秒：消息泵不饿死（Win32 IsHungAppWindow==0），泵计数与 OnFrame 持续增长。
		{
			long long const pumpBefore = readInt("shell_pump");
			long long const onframeBefore = readInt("shell_onframe");
			int hungSamples = 0;
			int hungHits = 0;
			auto const startedAt = std::chrono::steady_clock::now();
			float const baseX = shadersPoint.x;
			float const baseY = shadersPoint.y;
			int step = 0;
			while (true)
			{
				double const elapsedMs =
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
				if (elapsedMs > 6000.0)
				{
					break;
				}
				// 在 Shaders 行附近来回移动（连续交互，不点击）。
				float const phase = static_cast<float>(step % 40) / 40.0f;
				frameHost.mouseX = baseX - 20.0f + 40.0f * phase;
				frameHost.mouseY = baseY;
				frameHost.mouseDown = false;
				runFrames(1);
				++hungSamples;
				if (::IsHungAppWindow(frameHost.hwnd))
				{
					++hungHits;
				}
				++step;
			}
			if (hungHits != 0)
			{
				fail("E_EDITORSHELL_HUNG", "连续交互 6 秒里 IsHungAppWindow==1 出现 " + std::to_string(hungHits) + "/" +
					std::to_string(hungSamples) + " 次（消息泵被饿死）");
			}
			long long const pumpAfter = readInt("shell_pump");
			long long const onframeAfter = readInt("shell_onframe");
			if (pumpAfter <= pumpBefore)
			{
				fail("E_EDITORSHELL_PUMP", "6 秒交互里消息泵计数没有增长（shell_pump " + std::to_string(pumpBefore) +
					"→" + std::to_string(pumpAfter) + "）");
			}
			if (onframeAfter <= onframeBefore)
			{
				fail("E_EDITORSHELL_PUMP_ONFRAME", "6 秒交互里 OnFrame 没有增长（shell_onframe " +
					std::to_string(onframeBefore) + "→" + std::to_string(onframeAfter) + "）");
			}
			CA_LOG("TestEditorImGuiShell 4.2：连续交互 6 秒通过（{} 次采样 IsHungAppWindow 全 0；泵 {}→{}、"
			       "OnFrame {}→{}）", hungSamples, pumpBefore, pumpAfter, onframeBefore, onframeAfter);
		}
	}

	// 读数键齐全（design D7 缺一键判红）：六窗 / 内容区 / CEF 帧与回调 / 平台视口 / 泵计数。
	// 4.2 换血：shell_capture_*（快照链）→ shell_cef_frame_count / cef_callback_count（CEF 链）。
	// 截图保持模式跳过：错误态门控下面板不建、帧计数与回调计数本来就是 0，判它们没意义（默认路径不变）。
	if (!cefScreenshotHold)
	{
	requireReadings({ "shell_window_sceneview", "shell_window_asset", "shell_window_hierarchy", "shell_window_console",
		"shell_window_inspector", "shell_dock_root", "shell_rect_sceneview", "shell_rect_asset", "shell_winrect_sceneview",
		"shell_winrect_asset", "shell_winrect_hierarchy", "shell_winrect_console", "shell_winrect_inspector",
		"shell_cef_frame_count", "cef_callback_count",
		"cef_onframe_ready", "shell_platform_viewports", "shell_pump",
		"shell_dock_node_asset", "shell_dock_node_console", "cef_tab_visible" });
	// 平台视口：无拖出时只有主视口 1 个；CEF 帧与 C# 反向回调都至少到过一次。
	{
		long long const viewports = readInt("shell_platform_viewports");
		if (viewports < 1)
		{
			fail("E_EDITORSHELL_VIEWPORTS", "平台视口数 " + std::to_string(viewports) + " < 1（主视口都没有？）");
		}
		long long const frames = readInt("shell_cef_frame_count");
		if (frames < 1)
		{
			fail("E_EDITORSHELL_CEF_FRAME_COUNT", "壳读数的 CEF 帧计数 " + std::to_string(frames) + " < 1");
		}
		long long const onFrameReady = readInt("cef_onframe_ready");
		if (onFrameReady < 1)
		{
			fail("E_EDITORSHELL_ONFRAME_READY", "C# 反向回调 OnFrameReady 到达计数 " + std::to_string(onFrameReady) +
				" < 1（绑定层的反向回调没通）");
		}
	}
	}

	shutdownShell();
	CA_LOG("TestEditorImGuiShell 通过：C++ 帧宿主每帧驱动 OnFrame、五窗 + dock 主机存在、强制仅后端"
	       "（state=running/shell=off）、SceneView 空场景灰底（含 1000x640 重建）、CEF 资产面板内容 + "
	       "帧计数前进 + CEF 原生点击折叠（帧号差 ≤2）、连续交互 6 秒不未响应、读数键齐全、关停挂 CefShutdown");
}

// ---- TestDockDropRetarget（dock-drop-retarget 2.1 / design D4：原生停靠请求下一帧被处理）----
//
// 测什么：帧循环必须把「松手帧入队的停靠请求」留到下一帧 NewFrame 再处理。生产里 ImGui 原生跨视口
// 拖回就靠这条时序完成并入：松手帧的窗口提交阶段 DockContextQueueDock 入队，下一帧 NewFrame 的
// DockContextNewFrameUpdateDocking 消费请求、DockNodeAddWindow 完成并入（imgui.cpp:5514/16858/17248）。
//
// 怎么测：自建 1000x700 探针窗，用 BeginFrameForTest/EndFrameForTest 驱动与生产同名的 `Cascaded DockSpace`
// 与同构默认布局（Hierarchy/SceneView/Console/资产浏览器；dockspace 先于各窗提交 —— imgui.cpp:18566/20093
// 的提交顺序依赖，本用例按生产顺序搭建）。把资产浏览器从节点里脱离成浮窗（DockNode 为空，与原生拖出后
// 松手前的载荷同态），然后在 BeginFrameForTest 之后、**当帧窗口提交之前**调 DockContextQueueDock
//（7 参，imgui_internal.h:3488；实参 = 探针资产窗 + Console 节点）模拟原生入队；断言：当帧未并入 →
// 下一次 NewFrame 后两窗节点 ID 相等。
//
// 红态（design D4）：同帧再手动调一次 DockContextNewFrameUpdateDocking（等价"请求当帧被处理"的时序破坏）
// ⇒「当帧未并入」断言必须判红（E_DOCKDROP_SAME_FRAME_MERGE）。门控：环境变量
// CASCADED_DOCKDROP_SAME_FRAME_RED=1（只给红态验证用；不设 = 绿态）。
//
// 范围（design D4）：只测「队列 → 下一帧 NewFrame 处理」的时序与帧循环顺序，不测交付门（原生
// IsDelivery 的真实鼠标交付由交互验收覆盖，见 tasks 3.2）。
void TestDockDropRetarget(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		CA_LOG("[TestDockDropRetarget 失败] {}: {}", code, detail.c_str());
		throw std::runtime_error(code);
	};

	// ---- 1. 探针窗 + ImGui 上下文（骨架沿用本用例旧版：自建窗、走生产同一个 IMGUIContext 初始化）----
	auto newWindow = ctx.pWindowSystem->NewWindow(1000, 700, "Dock Drop Retarget Probe");
	auto probeWindow = newWindow.lock();
	if (!probeWindow)
	{
		fail("E_DOCKDROP_PROBE_WINDOW", "IWindowSystem::NewWindow 返回空弱引用");
	}
	{
		auto scheduler = ctx.pThreadManager->NewScheduler();
		castl::shared_ptr<GPUGraph> initializeGraph = castl::make_shared<GPUGraph>();
		ctx.pIMGUIContext->Initialize(ctx.editorConfigPath, probeWindow, initializeGraph.get(), ctx.PrepareUiShader());
		ctx.pGPUBackend->ExecuteGraph(scheduler.get(), initializeGraph);
	}
	int probeWidth = 0;
	int probeHeight = 0;
	probeWindow->GetWindowSize(probeWidth, probeHeight);

	// ---- 2. 与生产同名的 dockspace + 同构默认布局（dockspace 先于窗口提交）----
	ImGuiID consoleNodeId = 0;
	bool probeLayoutBuilt = false;
	auto drawProbeFrame = [&]() {
		ImGuiViewport* mainViewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(mainViewport->Pos);
		ImGui::SetNextWindowSize(mainViewport->Size);
		ImGui::SetNextWindowViewport(mainViewport->ID);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGui::Begin("Cascaded DockSpace", nullptr,
			ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
				ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
				ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoBackground);
		ImGui::PopStyleVar(3);
		ImGuiID const dockId = ImGui::GetID("CascadedDockSpace");
		if (!probeLayoutBuilt)
		{
			// 与生产 SubmitDockingFrame 同构的 Unity 默认布局（editor-unity-layout design D1）：左 Hierarchy、
			// 右 Inspector、中央 SceneView、底部单节点 Console + 资产浏览器（同一节点页签、默认选中资产页签）。
			ImGui::DockBuilderRemoveNode(dockId);
			ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
			ImGui::DockBuilderSetNodeSize(dockId, mainViewport->Size);
			ImGuiID center = dockId;
			ImGuiID const left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.25f, nullptr, &center);
			ImGuiID rightColumn = 0;
			ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 1.0f / 3.0f, &rightColumn, &center);
			ImGuiID bottom = 0;
			ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.55f, &bottom, &center);
			ImGuiID right = 0;
			ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.5f, &right, &center);
			ImGui::DockBuilderDockWindow("Hierarchy", left);
			ImGui::DockBuilderDockWindow("Inspector", rightColumn);
			ImGui::DockBuilderDockWindow("Console", bottom);
			ImGui::DockBuilderDockWindow("资产浏览器", bottom);
			// 与生产一致：显式设底部节点选中页签 = 资产窗的页签 ID（不靠 Begin 顺序兜底）。
			if (ImGuiDockNode* bottomNode = ImGui::DockBuilderGetNode(bottom); bottomNode != nullptr)
			{
				bottomNode->SelectedTabId = ImHashStr("#TAB", 0, ImHashStr("资产浏览器"));
			}
			ImGui::DockBuilderFinish(dockId);
			consoleNodeId = bottom;
			probeLayoutBuilt = true;
		}
		ImGui::DockSpace(dockId, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);
		ImGui::End();
		ImGui::Begin("Hierarchy");
		ImGui::End();
		ImGui::Begin("Inspector");
		ImGui::End();
		ImGui::Begin("SceneView");
		ImGui::End();
		ImGui::Begin("Console");
		ImGui::End();
		ImGui::Begin("资产浏览器");
		ImGui::Text("dock drop probe");
		ImGui::End();
	};
	auto runProbeFrame = [&]() {
		ctx.pWindowSystem->UpdateSystem();
		ImGui::GetIO().AddFocusEvent(true);
		ctx.pIMGUIContext->BeginFrameForTest(probeWidth, probeHeight);
		drawProbeFrame();
		ctx.pIMGUIContext->EndFrameForTest();
	};

	// ---- 3. 布局落定：生产形态（Unity 风格）下资产与 Console 同节点页签，两窗都有节点 ----
	runProbeFrame();
	runProbeFrame();
	runProbeFrame();
	uint32_t nodeAssetDocked = 0;
	uint32_t nodeConsole = 0;
	uint32_t nodeConsoleFromWindow = 0;
	if (!ctx.pIMGUIContext->GetWindowDockNodeId("资产浏览器", &nodeAssetDocked) ||
		!ctx.pIMGUIContext->GetWindowDockNodeId("Console", &nodeConsole))
	{
		fail("E_DOCKDROP_PROBE_LAYOUT", "初始布局：Console 或资产浏览器没有 dock 节点");
	}
	// editor-unity-layout：生产默认布局就是同节点页签（否则本用例构造的不是生产形态）。
	if (nodeAssetDocked != nodeConsole)
	{
		fail("E_DOCKDROP_PROBE_SEPARATE", "初始布局里资产浏览器与 Console 不在同一节点（asset=" +
			std::to_string(nodeAssetDocked) + "、console=" + std::to_string(nodeConsole) + "）");
	}
	CA_LOG("TestDockDropRetarget 初始布局（Unity 风格）：nodeAsset={} nodeConsole={}（同节点页签，Console 节点 {}）",
		nodeAssetDocked, nodeConsole, static_cast<unsigned int>(consoleNodeId));

	// ---- 4. 造浮窗载荷：资产浏览器脱离节点（DockNode 为空 = 原生拖出后松手前的载荷同态）----
	ImGuiWindow* assetWindow = ImGui::FindWindowByName("资产浏览器");
	if (assetWindow == nullptr)
	{
		fail("E_DOCKDROP_PROBE_ASSET", "找不到资产浏览器窗口");
	}
	ImGui::SetWindowDock(assetWindow, 0, ImGuiCond_Always);
	runProbeFrame();
	{
		uint32_t nodeFloating = 0;
		if (ctx.pIMGUIContext->GetWindowDockNodeId("资产浏览器", &nodeFloating))
		{
			fail("E_DOCKDROP_PROBE_FLOATING",
				"脱离节点后资产窗仍有 dock 节点（节点 ID " + std::to_string(nodeFloating) + "）");
		}
	}
	// 空叶子节点被回收会重排节点树，Console 的节点 ID 会变（上一步的 nodeConsole 是回收前的值）。
	// 目标节点一律以**当前** Console 所在节点为准 —— 这也是原生入队时请求里带的那个节点。
	if (!ctx.pIMGUIContext->GetWindowDockNodeId("Console", &nodeConsoleFromWindow) ||
		nodeConsoleFromWindow == 0)
	{
		fail("E_DOCKDROP_PROBE_CONSOLE_NODE", "脱离资产窗后 Console 没有 dock 节点");
	}
	consoleNodeId = nodeConsoleFromWindow;
	CA_LOG("TestDockDropRetarget 浮窗载荷就绪：nodeAsset=-（DockNode 为空）、nodeConsole={}（空节点回收后的当前节点）",
		nodeConsoleFromWindow);

	// ---- 5. 入队帧：BeginFrameForTest 之后、当帧窗口提交之前入队（模拟原生拖放松手帧）----
	ctx.pWindowSystem->UpdateSystem();
	ImGui::GetIO().AddFocusEvent(true);
	ctx.pIMGUIContext->BeginFrameForTest(probeWidth, probeHeight);
	{
		ImGuiContext* g = ImGui::GetCurrentContext();
		ImGuiWindow* consoleWindow = ImGui::FindWindowByName("Console");
		ImGuiDockNode* consoleNode = consoleWindow != nullptr ? consoleWindow->DockNode : nullptr;
		ImGuiWindow* queuedWindow = ImGui::FindWindowByName("资产浏览器");
		if (g == nullptr || consoleNode == nullptr || queuedWindow == nullptr)
		{
			fail("E_DOCKDROP_QUEUE_STATE", "入队前取不到 ImGui 上下文 / Console 节点 / 资产窗");
		}
		if (consoleNode->ID != consoleNodeId)
		{
			fail("E_DOCKDROP_QUEUE_TARGET",
				"入队目标节点与当前 Console 节点不一致（请求 " + std::to_string(consoleNodeId) + "、当前 " +
					std::to_string(consoleNode->ID) + "）");
		}
		// 7 参（imgui_internal.h:3488）：target 传空 = 载荷窗口自己就是停靠对象；目标节点是 Console 节点；
		// split_dir=None 表示"并入目标节点当页签"，与原生拖到节点中心的请求同形。
		ImGui::DockContextQueueDock(g, nullptr, consoleNode, queuedWindow, ImGuiDir_None, 0.0f, false);
		if (EnvTextA("CASCADED_DOCKDROP_SAME_FRAME_RED") == "1")
		{
			// 红态（design D4）：同帧把队列消费掉 = 时序破坏；下面「当帧未并入」的断言必须判红。
			ImGui::DockContextNewFrameUpdateDocking(g);
		}
	}
	drawProbeFrame();
	ctx.pIMGUIContext->EndFrameForTest();

	// 当帧未并入：入队帧结束时资产窗必须仍是浮窗（没有节点），不能已经进了 Console 节点。
	uint32_t nodeAssetSameFrame = 0;
	bool const assetHasNodeSameFrame = ctx.pIMGUIContext->GetWindowDockNodeId("资产浏览器", &nodeAssetSameFrame);
	if (assetHasNodeSameFrame && nodeAssetSameFrame == consoleNodeId)
	{
		fail("E_DOCKDROP_SAME_FRAME_MERGE",
			"入队当帧就并入了 Console 节点（节点 " + std::to_string(consoleNodeId) +
				"）—— 停靠请求被提前处理，原生『下一帧生效』时序被破坏");
	}
	CA_LOG("TestDockDropRetarget 入队帧结束：当帧未并入（nodeAsset={}、nodeConsole={}）",
		assetHasNodeSameFrame ? std::to_string(nodeAssetSameFrame) : "-", std::to_string(consoleNodeId));

	// ---- 6. 下一帧：NewFrame 消费停靠请求，两窗节点 ID 必须相等 ----
	runProbeFrame();
	uint32_t nodeAssetAfter = 0;
	uint32_t nodeConsoleAfter = 0;
	if (!ctx.pIMGUIContext->GetWindowDockNodeId("资产浏览器", &nodeAssetAfter) ||
		!ctx.pIMGUIContext->GetWindowDockNodeId("Console", &nodeConsoleAfter))
	{
		fail("E_DOCKDROP_NEXT_FRAME_NODE", "下一帧后两窗没有节点（资产窗的停靠请求没有被处理？）");
	}
	CA_LOG("TestDockDropRetarget 下一帧：nodeAsset={} nodeConsole={}（相等={}）", nodeAssetAfter, nodeConsoleAfter,
		nodeAssetAfter == nodeConsoleAfter ? 1 : 0);
	if (nodeAssetAfter != nodeConsoleAfter || nodeAssetAfter != consoleNodeId)
	{
		fail("E_DOCKDROP_NEXT_FRAME_MERGE",
			"下一帧没有并入 Console 节点（nodeAsset=" + std::to_string(nodeAssetAfter) + "、nodeConsole=" +
				std::to_string(nodeConsoleAfter) + "、Console 节点=" + std::to_string(consoleNodeId) + "）");
	}
	CA_LOG("TestDockDropRetarget 通过：DockContextQueueDock 入队后当帧未并入、下一帧 NewFrame 并入 Console "
	       "节点（两窗节点 {}）", nodeAssetAfter);
}

// ---- TestCefWebPanel（cef-realtime-web-panel 4.1）----
//
// 覆盖：实时性（D1a 页 16 位帧计数器条纹连续 120 个回调帧前进；视图尺寸跟随面板内容区，判据读实际视图尺寸）、
// 内容（assets.html 用 C# 迷你 CDP 客户端读 DOM 真值：条目数 62 = 30 基线 + 32 个 shader-module、顶层目录）、
// 选中+详情（CEF 原生单击第一个可见文件行 → `.tree-file[data-selected="1"]` + `#asset-details`；详情文本与
// 测试侧 list-assets/asset-details 后端读数对照；不存在路径回 `E_ASSET_DETAILS`）、过滤（输入串经 CDP 注入
// `#asset-filter`；可见叶子数 == 测试侧从 list-assets 独立计算的命中数；无命中「无命中」；刷新后重放过滤串）、
// 模块数（DOM 库目录子行数 == 后端读数 `asset_modules_vulkan`/`asset_modules_d3d12`，两库各 16）、
// 过期丢弃（单次 Runtime.evaluate 同步点两条目 + MutationObserver 记录详情文本序列，序列长度必须 1）、
// 输入（headless 经环境变量注入主视口相对坐标，C# 调 CEF 原生 SendMouse*，输入帧号差 ≤2）、
// 性能（回调内 p95 ≤16.667ms）、两后端（用例本身按 --backend 跑）、
// 红态（`CASCADED_CEF_GATE` 三条 CEF 门控 + 资产页门控 `CASCADED_CEF_ASSET_GATE=off-selection|off-filter|off-modules`
// 各自判红：off-selection 让选中断言红、off-filter 让收窄断言红、off-modules 让库子行数断言红）。
//
// 为什么通过 C# 壳跑：oracle 是 C# 迷你 CDP 客户端（design D4 / 验收面 B），C++ 侧直接读面板纹理
// 做像素判据（Readback 只对 C++ 可用），两边共用一个进程内的 ICefPanel 实例。
namespace
{
	struct CefPanelEnvGuard
	{
		~CefPanelEnvGuard()
		{
			for (char const* name : { "CASCADED_EDITOR", "CASCADED_EDITOR_PORT", "CASCADED_EDITOR_READINGS_FILE",
				"CASCADED_EDITOR_STOP", "CASCADED_EDITOR_SELFTEST", "CASCADED_EDITOR_SOURCE_DISPLAY",
				"CASCADED_EDITOR_PROJECT_ROOT", "CASCADED_EDITOR_UI", "CASCADED_EDITOR_SHELL",
				"CASCADED_IMGUI_DOCKING_FRAME", "CASCADED_IMGUI_CJK_FONT", "CASCADED_CEF_GATE",
				"CASCADED_CEF_PANEL_URL", "CASCADED_CEF_CDP_PORT", "CASCADED_CEF_PANEL_MOUSE",
				"CASCADED_CEF_PANEL_MOUSE_BUTTON", "CASCADED_CEF_PANEL_MOUSE_WHEEL",
				"CASCADED_CEF_PANEL_EVAL", "CASCADED_CEF_ASSET_GATE",
				"CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL" })
			{
				::SetEnvironmentVariableA(name, nullptr);
			}
		}
	};

	// D1a 测试页的 16 位帧计数器条纹（版式常量与 Test/CefOsrSpike/probe_common.h 逐字一致）：
	// x=448 起每比特 24px、16 位，y=24..56；像素亮度 >128 = 1。
	//
	// 3.3：CEF 视图尺寸跟随面板内容区，不再固定 1280×720。D1a 页的 canvas 位图仍是 1280×720，
	// 但页面 CSS `#stage{width:100%;height:100%}` 把它**缩放到 CEF 视口**，所以纹理里的条纹位置
	// = 画布坐标 × 纹理宽高 / 画布宽高（不能拿画布坐标直接当纹理坐标）。
	constexpr double kD1aCanvasWidth = 1280.0;
	constexpr double kD1aCanvasHeight = 720.0;

	int DecodeCefBarcode(std::vector<uint8_t> const& pixels, uint32_t width, uint32_t height)
	{
		if (pixels.size() < static_cast<std::size_t>(width) * height * 4ull)
		{
			return -1;
		}
		int value = 0;
		for (int bit = 0; bit < 16; ++bit)
		{
			int const x = static_cast<int>(
				std::lround((448.0 + bit * 24.0 + 12.0) * static_cast<double>(width) / kD1aCanvasWidth));
			int const y = static_cast<int>(
				std::lround((24.0 + 16.0) * static_cast<double>(height) / kD1aCanvasHeight));
			if (x < 0 || y < 0 || static_cast<uint32_t>(x) >= width || static_cast<uint32_t>(y) >= height)
			{
				// 条纹采样点不在纹理里 = 条纹区不可见（画布没有铺满视口时会发生）——判红，不越界读。
				return -1;
			}
			std::size_t const offset = (static_cast<std::size_t>(y) * width + static_cast<uint32_t>(x)) * 4ull;
			int const luminance = (static_cast<int>(pixels[offset]) + pixels[offset + 1] + pixels[offset + 2]) / 3;
			if (luminance > 128)
			{
				value = static_cast<int>(value | (1u << bit));
			}
		}
		return value;
	}

	struct CefPanelRect
	{
		float x = 0.0f;
		float y = 0.0f;
		float width = 0.0f;
		float height = 0.0f;
		bool valid = false;
	};

	CefPanelRect ParseCefRect(std::string const& text)
	{
		CefPanelRect rect;
		rect.valid = std::sscanf(text.c_str(), "%f,%f,%f,%f", &rect.x, &rect.y, &rect.width, &rect.height) == 4;
		return rect;
	}
}

// ---- TestEditorAgentControl（editor-agent-control 3.1：agent 三命令的独立进程用例）----
//
// **独立进程跑**（不进全量同进程顺序跑）：编辑器服务是进程级一次性状态机，本用例还要开关 agent 门控、
// 最小化窗口。只按 `--test TestEditorAgentControl --backend vulkan|d3d12` 单跑。
//
// 覆盖（红态参数全部走请求 args 的 `selftest` 字段，不用环境变量或编译宏）：
//   1) 门控关：进程内清 `CASCADED_EDITOR_AGENT` ⇒ 三命令各回 E_AGENT_DISABLED；
//   2) ui-screenshot{window}：PNG 可解码、尺寸 == 客户区、**内容自证**（SceneView 灰底 (59,65,69)/白色网格
//      (255,0,0) 容差 ±2 + 资产面板区非纯色）；
//   3) ui-screenshot{panel:资产浏览器}：PNG 尺寸 == 该窗矩形（±1px）；
//   4) 红态 selftest=wrong-src：同一套特征采样判红（蓝/白计数 0、面板纯色）；
//   5) 红态最小化：E_AGENT_MINIMIZED；
//   6) ui-action{expression} 的 page-eval 选中资产 ⇒ ui-query 的 page.selected 对账；
//   7) ui-action{target:Console} 的 select-tab ⇒ shell.cef_tab_visible 1→0，切回 → 0→1；
//   8) 红态 selftest=no-inject：页签没切（selected 仍是资产浏览器、cef_tab_visible 仍 1）；
//   9) ui-query 同 tick 对账：响应 tick 的 `agent_tick` 读数块同名键与 cpp 组逐字一致；
//  10) 红态 selftest=stale-query：响应 shell 组落后于读数当前值（1 vs 0）⇒ 对账判红。
namespace
{
	struct EditorAgentControlEnvGuard
	{
		~EditorAgentControlEnvGuard()
		{
			for (char const* name : { "CASCADED_EDITOR", "CASCADED_EDITOR_UI", "CASCADED_EDITOR_SHELL",
				"CASCADED_EDITOR_PORT", "CASCADED_EDITOR_READINGS_FILE", "CASCADED_EDITOR_STOP",
				"CASCADED_EDITOR_SOURCE_DISPLAY", "CASCADED_EDITOR_PROJECT_ROOT", "CASCADED_EDITOR_WEBVIEW2_DATA",
				"CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", "CASCADED_IMGUI_DOCKING_FRAME", "CASCADED_IMGUI_CJK_FONT",
				"CASCADED_CEF_PANEL_URL", "CASCADED_CEF_PANEL_MOUSE", "CASCADED_CEF_PANEL_MOUSE_BUTTON",
				"CASCADED_CEF_PANEL_MOUSE_WHEEL", "CASCADED_CEF_CDP_PORT", "CASCADED_CEF_GATE",
				"CASCADED_EDITOR_AGENT", "CASCADED_AGENT_REQUEST_ID", "CASCADED_AGENT_READY", "CASCADED_AGENT_TICK" })
			{
				::SetEnvironmentVariableA(name, nullptr);
			}
		}
	};

	// 读数文件尾部（agent 块就在文件末尾；用尾部窗口避免每次全量扫 MB 级文件）。
	std::string ReadReadingsTail(std::filesystem::path const& path, std::streamoff tailBytes)
	{
		std::ifstream in(path, std::ios::in | std::ios::binary);
		if (!in)
		{
			return std::string();
		}
		in.seekg(0, std::ios::end);
		std::streamoff const size = in.tellg();
		if (size <= 0)
		{
			return std::string();
		}
		std::streamoff const start = size > tailBytes ? size - tailBytes : 0;
		in.seekg(start, std::ios::beg);
		std::string text;
		text.resize(static_cast<std::size_t>(size - start));
		in.read(text.data(), static_cast<std::streamsize>(text.size()));
		if (start > 0)
		{
			std::size_t const newline = text.find('\n');
			if (newline == std::string::npos)
			{
				return std::string();
			}
			text.erase(0, newline + 1);
		}
		return text;
	}

	// 取 `agent_tick=<tick>` 起、`agent_block_end=1` 止的读数块（ui-query 同 tick 对账用）。
	bool ReadAgentTickBlock(std::filesystem::path const& path, int tick,
		std::map<std::string, std::string>* out)
	{
		std::string const text = ReadReadingsTail(path, 1024 * 1024);
		std::string const marker = "agent_tick=" + std::to_string(tick);
		std::size_t at = text.rfind(marker);
		while (at != std::string::npos && at != 0 && text[at - 1] != '\n')
		{
			at = text.rfind(marker, at - 1);
		}
		if (at == std::string::npos)
		{
			return false;
		}
		std::istringstream lines(text.substr(at));
		std::string line;
		while (std::getline(lines, line))
		{
			if (!line.empty() && line.back() == '\r')
			{
				line.pop_back();
			}
			if (line == "agent_block_end=1")
			{
				return true;
			}
			std::size_t const equals = line.find('=');
			if (equals == std::string::npos || equals == 0)
			{
				continue;
			}
			(*out)[line.substr(0, equals)] = line.substr(equals + 1);
		}
		return false;
	}

	// 取 JSON 里 `"key":<整数>`（协议层的紧凑序列化形状固定）。
	int JsonIntField(std::string const& text, char const* key)
	{
		std::string const prefix = std::string("\"") + key + "\":";
		std::size_t const at = text.find(prefix);
		if (at == std::string::npos)
		{
			return -1;
		}
		return std::atoi(text.c_str() + at + prefix.size());
	}

	// 取 JSON 里 `"key":"<字符串>"`（解 \\ \" 与 \uXXXX 三种转义；中文窗口名在协议里是 \uXXXX）。
	std::string JsonStringField(std::string const& text, char const* key)
	{
		std::string const prefix = std::string("\"") + key + "\":\"";
		std::size_t const at = text.find(prefix);
		if (at == std::string::npos)
		{
			return std::string();
		}
		std::string value;
		for (std::size_t index = at + prefix.size(); index < text.size(); ++index)
		{
			char const c = text[index];
			if (c == '"')
			{
				break;
			}
			if (c == '\\' && index + 1 < text.size())
			{
				char const next = text[index + 1];
				if (next == 'u' && index + 5 < text.size())
				{
					unsigned int codePoint = 0;
					if (std::sscanf(text.substr(index + 2, 4).c_str(), "%x", &codePoint) == 1)
					{
						// UTF-8 编码（BMP 够用：中文窗口名都在 BMP 内）。
						if (codePoint < 0x80u)
						{
							value.push_back(static_cast<char>(codePoint));
						}
						else if (codePoint < 0x800u)
						{
							value.push_back(static_cast<char>(0xC0u | (codePoint >> 6)));
							value.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
						}
						else
						{
							value.push_back(static_cast<char>(0xE0u | (codePoint >> 12)));
							value.push_back(static_cast<char>(0x80u | ((codePoint >> 6) & 0x3Fu)));
							value.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
						}
						index += 5;
						continue;
					}
				}
				value.push_back(next);
				++index;
				continue;
			}
			value.push_back(c);
		}
		return value;
	}

	// 把一个字符串按 JSON 字面量转义（page-eval 的表达式里有引号与反斜杠）。
	std::string JsonEscapeForTest(std::string const& text)
	{
		std::string out = "\"";
		for (char const c : text)
		{
			if (c == '"' || c == '\\')
			{
				out.push_back('\\');
				out.push_back(c);
			}
			else if (c == '\n')
			{
				out += "\\n";
			}
			else
			{
				out.push_back(c);
			}
		}
		out.push_back('"');
		return out;
	}
}

void TestEditorAgentControl(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		CA_LOG("[TestEditorAgentControl 失败] {}: {}", code, detail.c_str());
		throw std::runtime_error(code);
	};

	EditorAgentControlEnvGuard envGuard;
	cs_script::IScriptHost* host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (host == nullptr || !host->IsAvailable())
	{
		fail("E_AGENTCONTROL_HOST", "IScriptHost 取不到或托管侧不可用");
	}
	if (ctx.pIMGUIContext == nullptr)
	{
		fail("E_AGENTCONTROL_CONTEXT", "IMGUIContext 取不到");
	}

	std::filesystem::create_directories("test_output");
	std::filesystem::path const readingsPath = "test_output/TestEditorAgentControl_editor.txt";
	{
		std::error_code ignored;
		std::filesystem::remove(readingsPath, ignored);
	}
	// 端口 18492（避开 TestEditorImGuiShell 的 18491 与既有 18390-18399/18490/18498/18499）。
	int const port = 18492;
	std::filesystem::path const realProjectRoot = std::filesystem::path(ctx.resourcePath).parent_path();

	const std::string shaderCase = EnvTextA("CASCADED_SHADER_EDITOR_CASE");
	const auto project = !shaderCase.empty() ? realProjectRoot : cacore::CascadedTemp::Root() / ("editor-scene-" + std::to_string(GetCurrentProcessId())
		+ "-" + std::to_string(GetTickCount64()));
	const auto content = project / "CAResources";
	const auto products = shaderCase.empty() ? project / "assets" : std::filesystem::path(ctx.assetPath);
	std::filesystem::create_directories(content / "Models");
	std::filesystem::create_directories(content / "Shaders");
	std::filesystem::create_directories(products);
	if (shaderCase.empty())
	{
		std::filesystem::copy_file(realProjectRoot / "CAResources/Shaders/FinalBlit.slang", content / "Shaders/FinalBlit.slang");
		std::ofstream(content / "Level.scene") << R"({"formatVersion":1,"scene":{"name":"Editor","entities":[]}})";
	}

	bool const reloadAcceptance = EnvTextA("CASCADED_RELOAD_ACCEPTANCE") == "1";
	if (reloadAcceptance) {
		SetEnvironmentVariableA("CASCADED_RELOAD_PROBE_RESOURCE", "reload-settings.json");
		auto const game = project / "Scripting/Game";
		auto const generator = project / "Scripting/AssetGenerator";
		std::filesystem::create_directories(game);
		std::filesystem::create_directories(generator);
		for (auto const& entry : std::filesystem::directory_iterator(realProjectRoot / "Scripting/AssetGenerator"))
			if (entry.path().extension() == ".cs" || entry.path().extension() == ".csproj")
				std::filesystem::copy_file(entry.path(), generator / entry.path().filename());
		std::filesystem::copy_file(realProjectRoot / "Scripting/Game/Cascaded.Game.csproj", game / "Cascaded.Game.csproj");
		for (auto const& entry : std::filesystem::directory_iterator(realProjectRoot / "CAResources/Game"))
			if (entry.path().extension() == ".cs") std::filesystem::copy_file(entry.path(), game / entry.path().filename());
		for (auto const& entry : std::filesystem::directory_iterator(realProjectRoot / "Test/Fixtures/MeshRenderGame"))
			if (entry.path().extension() == ".cs") std::filesystem::copy_file(entry.path(), game / entry.path().filename());
		for (auto const& entry : std::filesystem::directory_iterator(realProjectRoot / "Samples/Mesh3D/CAResources/Game"))
            if (entry.path().extension() == ".cs") std::filesystem::copy_file(entry.path(), game / entry.path().filename());
        std::filesystem::copy_file(realProjectRoot / "Test/Fixtures/GameScriptReload/ReloadProbe.cs", game / "ReloadProbe.cs");
	}
	std::ofstream(content / "Models/Diamond.obj") << "v 0 .32 0\nv .32 0 0\nv 0 -.32 0\nv -.32 0 0\nf 4 3 1\nf 3 2 1\n";
	const auto previousRoot = ctx.pResourceManagingSystem->GetResourceRootPath();
	struct RestoreSceneRoot {
		TestContext& ctx;
		castl::string root;
		~RestoreSceneRoot() {
			ctx.pResourceManagingSystem->SetResourceRootPath(root);
			for (auto name : {"CASCADED_SOURCE_IMPORTERS", "CASCADED_SOURCE_IMPORTERS_PHASE",
			                  "CASCADED_SOURCE_IMPORTERS_READINGS", "CASCADED_SOURCE_IMPORTERS_DIR",
					  "CASCADED_SCENE_MESH_PHASE", "CASCADED_TEST_OFFSCREEN", "CASCADED_PLAY_ENTITY"})
				SetEnvironmentVariableA(name, nullptr);
		}
	} restoreSceneRoot{ctx, previousRoot};
	ctx.pResourceManagingSystem->SetResourceRootPath(products.generic_string());
	const auto importerReadings = project / "import.txt";
	SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS", "1");
	SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_PHASE", "create-importers");
	SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_READINGS", importerReadings.string().c_str());
	SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS_DIR", content.string().c_str());

	::SetEnvironmentVariableA("CASCADED_EDITOR", "1");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", std::to_string(port).c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", readingsPath.string().c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", "on");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", project.string().c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_WEBVIEW2_DATA", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL", nullptr);
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE", nullptr);
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", nullptr);
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_WHEEL", nullptr);
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_URL", nullptr);
	::SetEnvironmentVariableA("CASCADED_CEF_GATE", nullptr);
	::SetEnvironmentVariableA("CASCADED_IMGUI_DOCKING_FRAME", "1");
	::SetEnvironmentVariableA("CASCADED_IMGUI_CJK_FONT", "1");
	::SetEnvironmentVariableA("CASCADED_EDITOR_UI", "imgui");
	::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL", nullptr);
	// 门控先**关**：第一条断言就是「门控关时三命令各回 E_AGENT_DISABLED」。
	::SetEnvironmentVariableA("CASCADED_EDITOR_AGENT", nullptr);

	EditorImGuiFrameHost frameHost;
	frameHost.ctx = &ctx;
	frameHost.host = host;
	frameHost.readings = readingsPath;
	// 合成鼠标必须关：宿主的 syntheticMouse 每帧都会 AddMousePosEvent(0,0)+AddMouseButtonEvent(false)，
	// 会把 agent 注入的页签点击位置与按下状态覆盖掉（实测：开着它时 select-tab 永远切不过去）。
	frameHost.syntheticMouse = false;
	std::string initError;
	if (!frameHost.Initialize(&initError))
	{
		fail("E_AGENTCONTROL_INIT", initError);
	}
	{
		int32_t const firstTick = host->Tick(0.016);
		if (firstTick != 1)
		{
			fail("E_AGENTCONTROL_TICK", "首次 Tick 回值 " + std::to_string(firstTick) + "，期望 1");
		}
	}

	{
		auto handle = std::strtoull(ReadProbeValue(importerReadings, "obj_importer_handle").c_str(), nullptr, 10);
		std::vector<unsigned char> storage;
		auto table = FetchReverseTable<resource_management__ResourceImporterApi_v2>(host,
			kBindingInterfaceIdresource_management__ResourceImporter, storage);
		auto importer = handle && table ? static_cast<resource_management::ResourceImporter*>(table->ResolveImpl(handle)) : nullptr;
		if (!importer) fail("E_EDITOR_OBJ_IMPORT", "OBJ importer missing");
		const std::string shaderKey = std::string(ctx.backendName.c_str()) == "d3d12" ?
			"D3D12ShaderLibrary.shLib" : "VulkanShaderLibrary.shLib";
		auto shader = ctx.pResourceManagingSystem->GetResource(shaderKey);
		ctx.pImportingSystem->AddImporter(importer);
		ctx.pImportingSystem->ScanSourceDirectory(content.generic_string());
		if (shader) {
			ctx.pResourceManagingSystem->ReleaseResource(shaderKey);
			ctx.pResourceManagingSystem->RegisterResource(shaderKey, shader);
		}
		SetEnvironmentVariableA("CASCADED_SOURCE_IMPORTERS", nullptr);
		if (!std::filesystem::exists(products / "Models/Diamond.mesh"))
			fail("E_EDITOR_OBJ_IMPORT", "missing Models/Diamond.mesh");
	}

	auto readText = [&readingsPath](char const* key) { return ReadProbeValueTail(readingsPath, key); };
	auto readInt = [&readingsPath](char const* key) -> long long {
		return std::strtoll(ReadProbeValueTail(readingsPath, key).c_str(), nullptr, 10);
	};
	auto runFrames = [&frameHost](int count) {
		for (int index = 0; index < count; ++index)
		{
			frameHost.RunFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	auto pumpUntil = [&](std::function<bool()> const& predicate, int timeoutMs, char const* what) {
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			if (predicate())
			{
				return;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				fail("E_AGENTCONTROL_TIMEOUT", std::string(what) + "：等 " + std::to_string(timeoutMs) + " ms 仍未满足");
			}
			runFrames(1);
		}
	};

	// 编辑器服务进入运行态（state=running），并等 CEF 面板出第一帧（page-eval/page 组的先决条件）。
	// 注意：编辑器读数是一行长文本（`[编辑器 读数] probe=editor tick=N state=running ...`），不是
	// `key=value` 单行，所以用子串判定；`cef_*` / `shell_*` 才是单行键值。
	pumpUntil([&]() { return ReadReadingsTail(readingsPath, 262144).find("state=running") != std::string::npos; },
		40000, "编辑器服务进入 state=running");
	pumpUntil([&]() { return readInt("cef_frame_count") >= 1 && readInt("cef_tree_files") >= 1; }, 40000,
		"CEF 面板出帧 + 资产树有行");

	WsClient client;
	std::string connectError;
	if (!client.Connect(port, connectError))
	{
		fail("E_AGENTCONTROL_WS", connectError);
	}
	{
		std::string error;
		if (!client.SendText("{\"type\":\"hello\",\"protocolVersion\":1}", error))
		{
			fail("E_AGENTCONTROL_HELLO", error);
		}
		std::string message;
		std::string receiveError;
		bool gotWelcome = false;
		for (int attempt = 0; attempt < 200 && !gotWelcome; ++attempt)
		{
			if (client.ReceiveText(message, 50, receiveError))
			{
				gotWelcome = message.find("\"type\":\"welcome\"") != std::string::npos;
				continue;
			}
			runFrames(1);
		}
		if (!gotWelcome)
		{
			fail("E_AGENTCONTROL_WELCOME", "hello 之后没收到 welcome（最后一条：" + message + "）");
		}
	}

	// 发一条命令并等它自己的 result；期间持续跑帧（命令在主线程 Tick 里执行）。
	auto sendCommand = [&](int requestId, std::string const& commandJson) -> std::string {
		std::string error;
		if (!client.SendText(commandJson, error))
		{
			fail("E_AGENTCONTROL_SEND", error);
		}
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			std::string message;
			std::string receiveError;
			if (client.ReceiveText(message, 50, receiveError))
			{
				if (JsonIsResult(message) && JsonRequestId(message) == requestId)
				{
					return message;
				}
				continue;
			}
			if (receiveError.find("超时") == std::string::npos)
			{
				fail("E_AGENTCONTROL_RECV", receiveError);
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 40000.0)
			{
				fail("E_AGENTCONTROL_RESULT_TIMEOUT",
					"requestId " + std::to_string(requestId) + " 的 result 40 秒内没到（命令 JSON：" + commandJson + "）");
			}
			runFrames(1);
		}
	};
	auto agentCommandJson = [](int requestId, char const* command, char const* argsJson) {
		return std::string("{\"type\":\"command\",\"requestId\":") + std::to_string(requestId) + ",\"command\":\"" +
			command + "\",\"args\":" + argsJson + "}";
	};

    if (shaderCase == "viewport-empty" || shaderCase == "viewport-2d")
    {
        bool const empty = shaderCase == "viewport-empty";
        SetEnvironmentVariableA("CASCADED_EDITOR_AGENT", "1");
        const std::array<uint8_t,4> blank{0,0,0,255}, blue{0,0,255,255}, red{255,0,0,255};
        auto verify = [&](char const* action, std::array<uint8_t,4> expected) {
            SetEnvironmentVariableA("CASCADED_VIEWPORT_ACTION", action);
            runFrames(3);
            auto target = CreateCaptureRT(ctx, frameHost.width, frameHost.height);
            frameHost.RunFrame(target);
            bool ok = false;
            auto ui = ReadbackRGBA(ctx, target, frameHost.width, frameHost.height, &ok);
            if (!ok) fail("E_VIEWPORT_UI", "no final frame");
            cacore::Rect<float> rect{};
            ctx.pIMGUIContext->GetSceneViewContentRect(0, &rect);
            if (rect.width < 16 || rect.height < 16) fail("E_VIEWPORT_UI", "SceneView missing");
            auto pixel = PixelAtRGBA(ui, frameHost.width, frameHost.height, rect.x + rect.width/2, rect.y + rect.height/2);
            if (pixel != expected) fail("E_VIEWPORT_UI", DescribeRGBA(pixel));
            if (empty && readInt("shell_scene_renders") != 0) fail("E_VIEWPORT_EMPTY", "unexpected project drawing");
        };
        verify(nullptr, empty ? blank : blue); // no document or active game scene
        if (!empty)
        {
            verify("partial", blank);
            if (readText("shell_scene_error").find("Rejected_after_submission") == std::string::npos)
                fail("E_VIEWPORT_DIAGNOSTIC", readText("shell_scene_error"));
            verify("skip", blank);
            verify(nullptr, blue);
        }
        else if (readText("project_shader_console") != "-")
            fail("E_EMPTY_PROJECT_SHADERS", readText("project_shader_console"));
        auto open = sendCommand(890, agentCommandJson(890, "scene-asset-action", R"({"action":"open","path":"Level.scene"})"));
        if (open.find("\"ok\":true") == open.npos || readText("scene_document") != "Level.scene")
            fail("E_VIEWPORT_DOCUMENT", open);
        auto inspector = ImGui::FindWindowByName("Inspector");
        auto& style = ImGui::GetStyle();
        auto click = [&](float x) {
            frameHost.syntheticMouse = true;
            frameHost.mouseX = inspector->DC.CursorStartPos.x + x;
            frameHost.mouseY = inspector->DC.CursorStartPos.y + ImGui::GetFontSize() + style.ItemSpacing.y +
                (ImGui::GetFontSize() + style.ItemSpacing.y + 2*style.FramePadding.y)/2;
            frameHost.mouseDown = false; runFrames(2);
            frameHost.mouseDown = true; runFrames(1);
            frameHost.mouseDown = false; runFrames(2);
            frameHost.syntheticMouse = false;
        };
        click(14);
        if (!std::filesystem::exists(products / "Level.scene")) fail("E_VIEWPORT_SAVE", "missing product");
        SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", "1");
        click(2 * (ImGui::CalcTextSize("保存").x + 2*style.FramePadding.x + style.ItemSpacing.x) + 12);
        pumpUntil([&] { return readInt("scene_play") == 1; }, 10000, "start optional game rendering");
        verify(nullptr, empty ? blank : blue);
        if ((readInt("scene_play_graph") != 0) == empty) fail("E_VIEWPORT_GAME", "unexpected play output");
        if (!empty)
        {
            verify("cross", blue);
            if (readInt("scene_play_graph") != 0 || !LogContains("test_output/TestEditorAgentControl.log", "Other viewport rejected"))
                fail("E_VIEWPORT_ISOLATION", "Cross-viewport submission was not rejected");
            std::ofstream(content / "Game.cs") << R"cs(
using System;
using System.Numerics;
using Scripting.Managed;
public sealed class Switch : IGameScript, IProjectRendering, IViewportPipeline {
    public void RegisterPipelines(RenderPipelines p) {
        p.Register(ViewportPurpose.Preview, () => new Switch());
        p.Register(ViewportPurpose.Game, () => new Switch());
    }
    public bool Render(ViewportFrame frame) {
        var device = ScriptRenderBackend.Current;
        using var graph = device.CreateGraph();
        frame.Clear(graph, new Vector4(1,0,0,1));
        return device.SubmitGraph(graph) == 0;
    }
    public void OnEngineReady() {}
    public void OnStart() { Environment.SetEnvironmentVariable("CASCADED_SWITCHED", "red"); }
    public void OnUpdate(GameUpdateContext update) {}
    public void Dispose() {}
})cs";
            pumpUntil([&] { return readText("script_compile_status").find("停止试玩后生效") != std::string::npos; },
                      60000, "pending renderer generation");
            verify(nullptr, blue);
        }
        click(14);
        pumpUntil([&] { return readInt("scene_play") == 0; }, 10000, "stop optional game rendering");
        SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", nullptr);
        if (!empty)
        {
            pumpUntil([&] { return EnvTextA("CASCADED_SWITCHED") == "red"; }, 60000, "red renderer activation");
            verify(nullptr, red);
            std::ofstream(content / "Rejected.cs") << R"cs(
using System;
using Scripting.Managed;
public sealed class ZRejected : IGameScript, IProjectRendering, IDisposable {
    public void RegisterPipelines(RenderPipelines p) { p.Register(ViewportPurpose.Game, () => null); }
    public void Dispose() { Environment.SetEnvironmentVariable("CASCADED_CANDIDATE_DISPOSED", "1"); }
    public void OnEngineReady() {} public void OnStart() {} public void OnUpdate(GameUpdateContext update) {}
})cs";
            pumpUntil([&] { return EnvTextA("CASCADED_CANDIDATE_DISPOSED") == "1"; }, 60000, "registration rollback");
            verify(nullptr, red);
            std::filesystem::remove(content / "Rejected.cs");
            std::ofstream(content / "Game.cs") << R"cs(
using System;
using Scripting.Managed;
public sealed class Empty : IGameScript {
    public void OnEngineReady() {} public void OnStart() { Environment.SetEnvironmentVariable("CASCADED_SWITCHED", "empty"); }
    public void OnUpdate(GameUpdateContext update) {}
})cs";
            pumpUntil([&] { return EnvTextA("CASCADED_SWITCHED") == "empty"; }, 60000, "removed render registration");
            verify(nullptr, blank);
        }
        auto tab = sendCommand(891, agentCommandJson(891, "ui-action", R"({"target":"Console"})"));
        if (tab.find("\"ok\":true") == tab.npos) fail("E_VIEWPORT_CONSOLE", tab);
        verify(nullptr, blank);
        client.Close();
        SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
        for (int n=0; n<10; ++n) { (void)host->Tick(.016); runFrames(1); }
        return;
    }

	if (!shaderCase.empty())
	{
		SetEnvironmentVariableA("CASCADED_EDITOR_AGENT", "1");
		if (shaderCase == "third")
		{
			auto file = project / "ExamplePackage" / (ctx.backendName == "vulkan" ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
			auto mounted = dynamic_cast<IShaderLibraryMounts&>(*ctx.pGPUBackend).MountShaderLibrary("Example", file, ShaderManifestPath(file));
			if (!mounted) fail("E_SHADER_PACKAGE", mounted.error);
		}
		auto open = [&]() {
			auto result = sendCommand(900, agentCommandJson(900, "scene-asset-action", R"({"action":"open","path":"Level.scene"})"));
			if (result.find("\"ok\":true") == result.npos) fail("E_SHADER_SCENE_OPEN", result);
			runFrames(4);
		};
		if (shaderCase != "absent")
		{
			auto details = sendCommand(899, agentCommandJson(899, "asset-details", R"({"path":"Shaders/Imgui.slang","kind":"shader-source"})"));
			if (details.find("\"ok\":true") == details.npos || details.find("Shaders/Imgui.slang") == details.npos)
				fail("E_SHADER_PROJECT_SOURCE", details);
		}
		open();
		bool const unavailable = shaderCase == "absent" || shaderCase == "corrupt" || shaderCase == "compile-error";
		bool const mixed = shaderCase == "mixed";
		auto diagnostics = readText("shell_scene_error");
		if ((unavailable || mixed) == (diagnostics == "-") || readInt("scene_entities") != (mixed ? 2 : 1))
			fail("E_SHADER_SCENE_DOCUMENT", diagnostics);
		auto target = CreateCaptureRT(ctx, frameHost.width, frameHost.height);
		frameHost.RunFrame(target);
		bool ok = false;
		auto ui = ReadbackRGBA(ctx, target, frameHost.width, frameHost.height, &ok);
		if (!ok || std::count_if(ui.begin(), ui.end(), [](uint8_t n) { return n > 128 && n < 255; }) < 200)
			fail("E_SHADER_SCENE_UI", "UI capture has no controls");
		if (!unavailable)
		{
			bool matched = false;
			cacore::Rect<float> rect{};
			ctx.pIMGUIContext->GetSceneViewContentRect(0, &rect);
			for (auto const& view : ctx.pIMGUIContext->GetTextureViewContexts())
			{
				if (view.m_SceneViewIndex != 0 || !view.m_ExternalTexture) continue;
				auto desc = view.m_ExternalTexture->GetDescriptor();
				auto rt = ReadbackRGBA(ctx, ImageHandle(view.m_ExternalTexture), desc.width, desc.height, &ok);
				if (!ok) fail("E_SHADER_SCENE_CAPTURE", shaderCase);
				auto color = PixelAtRGBA(rt, desc.width, desc.height, desc.width/2, desc.height/2);
				auto display = PixelAtRGBA(ui, frameHost.width, frameHost.height, rect.x + rect.width/2, rect.y + rect.height/2);
				int channel = shaderCase == "green" || shaderCase == "mixed" || shaderCase == "third" ? 1 : 0;
				matched = color[channel] >= 250 && color[1-channel] <= 5 && display[channel] >= 250 && display[1-channel] <= 5;
				CA_LOG("Editor shader case {} RT={} UI={}", shaderCase, DescribeRGBA(color), DescribeRGBA(display));
			}
			if (!matched) fail("E_SHADER_SCENE_PIXEL", shaderCase);
		}
		auto selected = sendCommand(901, agentCommandJson(901, "ui-action", R"({"target":"Console"})"));
		if (selected.find("\"ok\":true") == selected.npos) fail("E_SHADER_CONSOLE", selected);
		pumpUntil([&] { return readInt("cef_tab_visible") == 0; }, 10000, "Console tab");
		auto status = readText("project_shader_console");
		if (unavailable || shaderCase == "fallback")
		{
			if (status.find("Project") == status.npos || status.find(ctx.backendName) == status.npos)
				fail("E_SHADER_CONSOLE_STATUS", status);
			if ((shaderCase == "fallback" || shaderCase == "compile-error" || shaderCase == "corrupt") &&
				status.find("Broken.slang") == status.npos) fail("E_SHADER_CONSOLE_SOURCE", status);
			if (shaderCase == "corrupt" && status.find("SHA-256") == status.npos) fail("E_SHADER_CONSOLE_MANIFEST", status);
			if (shaderCase == "fallback" && status.find("last_successful") == status.npos) fail("E_SHADER_CONSOLE_VERSION", status);
		}
		// Click the actual Save button, then reopen through the scene-asset command.
		auto inspector = ImGui::FindWindowByName("Inspector");
		auto& style = ImGui::GetStyle();
		auto clickInspector = [&](float x) {
			frameHost.syntheticMouse = true;
			frameHost.mouseX = inspector->DC.CursorStartPos.x + x;
			frameHost.mouseY = inspector->DC.CursorStartPos.y + ImGui::GetFontSize() + style.ItemSpacing.y +
				(ImGui::GetFontSize() + style.ItemSpacing.y + 2*style.FramePadding.y)/2;
			frameHost.mouseDown = false; runFrames(2);
			frameHost.mouseDown = true; runFrames(1);
			frameHost.mouseDown = false; runFrames(2);
			frameHost.syntheticMouse = false;
		};
		clickInspector(14);
		if (!std::filesystem::exists(products / "Level.scene")) fail("E_SHADER_SCENE_SAVE", "missing saved scene");
		open();
		if (readInt("scene_entities") != (mixed ? 2 : 1)) fail("E_SHADER_SCENE_REOPEN", shaderCase);
		if (shaderCase == "green" || shaderCase == "third")
		{
			SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", "1");
			clickInspector(2 * (ImGui::CalcTextSize("保存").x + 2*style.FramePadding.x + style.ItemSpacing.x) + 12);
			pumpUntil([&] { return readInt("scene_play_graph") != 0; }, 10000, "play graph");
			HostProbeReadings game;
			game.values["graphSelf"] = readText("scene_play_graph");
			auto image = ResolveProbeObjects(game).captureImage;
			if (!image.IsValid()) fail("E_SHADER_PLAY", readText("scene_play_error"));
			auto desc = image.GetExternalManagedTexture()->GetDescriptor();
			auto pixels = ReadbackRGBA(ctx, image, desc.width, desc.height, &ok);
			if (!ok) fail("E_SHADER_PLAY", "no readback");
			auto color = PixelAtRGBA(pixels, desc.width, desc.height, desc.width/2, desc.height/2);
			if (color[1] < 250 || color[0] > 5) fail("E_SHADER_PLAY", DescribeRGBA(color));
			clickInspector(14);
		}
		client.Close();
		SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
		for (int n=0; n<10; ++n) { (void)host->Tick(.016); runFrames(1); }
		return;
	}
	// ---- 1. 门控关：三条命令各回 E_AGENT_DISABLED（零原生调用的边界判据）----
	{
		int const beforeCalls = static_cast<int>(readInt("nativeCalls"));
		struct GateCase
		{
			char const* command;
			char const* args;
		};
		GateCase const cases[] = {
			{ "ui-screenshot", "{\"target\":\"window\"}" },
			{ "ui-action", "{\"target\":\"Console\"}" },
			{ "ui-query", "{}" },
		};
		int requestId = 101;
		for (GateCase const& gateCase : cases)
		{
			std::string const result = sendCommand(requestId, agentCommandJson(requestId, gateCase.command, gateCase.args));
			if (JsonErrorCode(result) != "E_AGENT_DISABLED")
			{
				fail("E_AGENTCONTROL_GATE_OFF",
					std::string("门控关时 ") + gateCase.command + " 应回 E_AGENT_DISABLED，实际：" + result);
			}
			if (result.find("CASCADED_EDITOR_AGENT") == std::string::npos)
			{
				fail("E_AGENTCONTROL_GATE_NAME", std::string("E_AGENT_DISABLED 的 message 没点名门控名：") + result);
			}
			++requestId;
		}
		runFrames(2);
		int const afterCalls = static_cast<int>(readInt("nativeCalls"));
		if (afterCalls != beforeCalls)
		{
			fail("E_AGENTCONTROL_GATE_NATIVE",
				"门控关时三命令应零原生调用：nativeCalls " + std::to_string(beforeCalls) + " → " +
					std::to_string(afterCalls));
		}
		CA_LOG("TestEditorAgentControl 门控关：三命令各回 E_AGENT_DISABLED、nativeCalls 无增量（{}）", beforeCalls);
	}

	// ---- 2. 开门控（进程内只改环境变量；服务与 C++ 侧每条命令现读）----
	::SetEnvironmentVariableA("CASCADED_EDITOR_AGENT", "1");
	pumpUntil([&]() { return EnvTextA("CASCADED_AGENT_READY") == "1"; }, 40000,
		"C++ agent 侧就绪（CASCADED_AGENT_READY=1）");

	// ---- 3. ui-query：分组 JSON + 同 tick 对账 ----
	int queryTick = 0;
	{
		int const requestId = 201;
		std::string const result = sendCommand(requestId, agentCommandJson(requestId, "ui-query", "{}"));
		if (result.find("\"ok\":true") == std::string::npos)
		{
			fail("E_AGENTCONTROL_QUERY_OK", "ui-query 失败：" + result);
		}
		queryTick = JsonIntField(result, "tick");
		if (queryTick < 1)
		{
			fail("E_AGENTCONTROL_QUERY_TICK", "ui-query 的 tick 不是 ≥1 的整数：" + result);
		}
		for (char const* group : { "\"cpp\":{", "\"shell\":{", "\"page\":{" })
		{
			if (result.find(group) == std::string::npos)
			{
				fail("E_AGENTCONTROL_QUERY_GROUPS", std::string("ui-query 缺分组 ") + group + "：" + result);
			}
		}
		// 同 tick 对账：响应 tick 的读数块里同名键必须与 cpp 组逐字一致。
		std::map<std::string, std::string> block;
		if (!ReadAgentTickBlock(readingsPath, queryTick, &block))
		{
			fail("E_AGENTCONTROL_QUERY_BLOCK",
				"读数文件里找不到 agent_tick=" + std::to_string(queryTick) + " 的块");
		}
		int compared = 0;
		for (auto const& pair : block)
		{
			if (pair.first == "agent_tick")
			{
				continue;
			}
			std::string const quoted = "\"" + pair.first + "\":";
			if (result.find(quoted) == std::string::npos)
			{
				continue;
			}
			std::string const value = JsonStringField(result, pair.first.c_str());
			if (value != pair.second)
			{
				fail("E_AGENTCONTROL_QUERY_RECONCILE",
					"同名键 " + pair.first + " 不一致：响应 [" + value + "]，读数块 [" + pair.second + "]");
			}
			++compared;
		}
		if (compared < 8)
		{
			fail("E_AGENTCONTROL_QUERY_COUNT",
				"同 tick 对账只比到 " + std::to_string(compared) + " 个同名键（< 8）—— 判据没有真正生效");
		}
		CA_LOG("TestEditorAgentControl ui-query：tick={}、三组齐全、同 tick 对账 {} 个同名键全部一致", queryTick,
			compared);
	}

	// ---- 4. ui-screenshot：整窗 + panel 裁剪 + 内容自证 ----
	auto samplePngFeatures = [&](std::string const& path, int left, int top, int width, int height,
		int* background, int* white, int* distinct, int* failCode) {
		int imageWidth = 0;
		int imageHeight = 0;
		int channels = 0;
		stbi_uc* pixels = stbi_load(path.c_str(), &imageWidth, &imageHeight, &channels, 4);
		if (pixels == nullptr)
		{
			*failCode = 1;
			return;
		}
		std::vector<uint8_t> image(pixels, pixels + static_cast<std::size_t>(imageWidth) * imageHeight * 4u);
		stbi_image_free(pixels);
		if (imageWidth <= 0 || imageHeight <= 0)
		{
			*failCode = 2;
			return;
		}
		*background = 0;
		*white = 0;
		// 用 map<string,int> 数「不同颜色」：Main.cpp 已 include <map>（不新引 <set>）。
		std::map<std::string, int> colors;
		for (int y = top; y < top + height; y += 3)
		{
			for (int x = left; x < left + width; x += 3)
			{
				if (x < 0 || y < 0 || x >= imageWidth || y >= imageHeight)
				{
					continue;
				}
				std::size_t const offset = (static_cast<std::size_t>(y) * imageWidth + x) * 4u;
				int const r = image[offset];
				int const g = image[offset + 1];
				int const b = image[offset + 2];
				if (std::abs(r - 59) <= 2 && std::abs(g - 65) <= 2 && std::abs(b - 69) <= 2)
				{
					++*background;
				}
				if (std::abs(r - 255) <= 2 && std::abs(g - 255) <= 2 && std::abs(b - 255) <= 2)
				{
					++*white;
				}
				colors[std::to_string(r) + "," + std::to_string(g) + "," + std::to_string(b)] = 1;
			}
		}
		*distinct = static_cast<int>(colors.size());
		*failCode = 0;
	};
	// 客户端坐标 = 读数里的窗口矩形 − 主视口原点（ImGui 的矩形是屏幕坐标）。
	auto clientRect = [&](char const* rectKey, int* left, int* top, int* width, int* height) -> bool {
		cacore::Rect<float> rect{};
		if (std::sscanf(readText(rectKey).c_str(), "%f,%f,%f,%f", &rect.x, &rect.y, &rect.width, &rect.height) != 4)
		{
			return false;
		}
		ImVec2 const origin = ImGui::GetMainViewport()->Pos;
		*left = static_cast<int>(std::lround(rect.x - origin.x));
		*top = static_cast<int>(std::lround(rect.y - origin.y));
		*width = static_cast<int>(std::lround(rect.width));
		*height = static_cast<int>(std::lround(rect.height));
		return *width > 0 && *height > 0;
	};


	int editRequest = 600;
	auto pageEval = [&](std::string const& expression) {
		std::string args = "{\"expression\":" + JsonEscapeForTest(expression) + "}";
		int id = ++editRequest;
		return sendCommand(id, agentCommandJson(id, "ui-action", args.c_str()));
	};
	// Native ingress, with CDP used only to observe the actual search field.
	auto* editorInput = dynamic_cast<cawindow::WindowInputEndpoint*>(frameHost.window.get());
	if (!editorInput) fail("E_WINDOW_INPUT", "missing native editor input endpoint");
	auto sendInput = [&](cawindow::WindowEvent e) { editorInput->QueueInput(std::move(e)); };
	auto fieldHas = [&](char const* expected) {
		auto result = pageEval("document.querySelector('#asset-filter').value === " +
			JsonEscapeForTest(expected) + " ? 'field-matched' : 'field-different'");
		return result.find("field-matched") != result.npos;
	};
	auto focusSearch = [&]() {
		cacore::Rect<float> rect{};
		if (!ctx.pIMGUIContext->GetSceneViewContentRect(1, &rect)) fail("E_WINDOW_INPUT", "missing asset rect");
		cawindow::WindowEvent e{cawindow::InputKind::Move};
		e.x = rect.x + 35; e.y = rect.y + 14;
		sendInput(e); runFrames(2);
		e.kind = cawindow::InputKind::Button; e.key = 0; e.action = 1;
		sendInput(e); runFrames(1); e.action = 0; sendInput(e); runFrames(2);
	};
	focusSearch();
	for (char c : std::string("dia")) {
		cawindow::WindowEvent e{cawindow::InputKind::Character};
		e.key = c; sendInput(e);
	}
	pumpUntil([&] {
		if (!fieldHas("dia")) return false;
		auto result = pageEval("Array.from(document.querySelectorAll('.tree-file'), e=>e.dataset.path).join('|')");
		return result.find("Models/Diamond.obj") != std::string::npos && result.find("Level.scene") == std::string::npos;
	}, 8000, "native keyboard filters the asset tree");
	auto backspace = [&] {
		cawindow::WindowEvent key{cawindow::InputKind::Key};
		key.key = key.physicalKey = CA_KEY_BACKSPACE; key.scan = 14; key.action = 1;
		sendInput(key); key.action = 0; sendInput(key);
	};
	backspace();
	pumpUntil([&] { return fieldHas("di"); }, 8000, "native backspace");
	backspace(); backspace();
	cawindow::WindowEvent composing{cawindow::InputKind::Compose};
	composing.text = u"wang"; composing.caret = 4; sendInput(composing);
	cawindow::WindowEvent committed{cawindow::InputKind::Commit};
	committed.text = u"网"; sendInput(committed); sendInput({cawindow::InputKind::Cancel});
	pumpUntil([&] { return fieldHas("网"); }, 8000, "single IME commit");
	composing.text = u"ge"; composing.caret = 2; sendInput(composing);
	sendInput({cawindow::InputKind::Cancel}); runFrames(3);
	if (!fieldHas("网")) fail("E_WINDOW_INPUT", "cancelled preedit modified committed text");
	backspace();
	pumpUntil([&] { return fieldHas(""); }, 8000, "clear native search");
	sendInput(composing); runFrames(3);
	ImGui::SetWindowFocus("Console"); runFrames(4);
	if (!ImGui::FindWindowByName("资产浏览器")->Hidden)
		fail("E_WINDOW_INPUT", "Console did not hide the asset tab");
	sendInput(committed); runFrames(2);
	ImGui::SetWindowFocus("资产浏览器"); runFrames(4);
	if (!fieldHas("")) fail("E_WINDOW_INPUT", "hidden tab retained or committed preedit");
	focusSearch();
	cawindow::WindowEvent fresh{cawindow::InputKind::Character}; fresh.key = 'a';
	sendInput(fresh);
	pumpUntil([&] { return fieldHas("a"); }, 8000, "first character after tab activation");
	backspace(); runFrames(2);

	auto assetAction = [&](std::string path) {
		auto row = "document.querySelector('.tree-file[data-path=\"" + path + "\"]')";
		auto selected = pageEval("(()=>{let r=" + row + ";if(!r)return 'absent';r.click();return 'selected'})()");
		if (selected.find("selected") == std::string::npos) fail("E_EDITOR_ROW", path + ": " + selected);
		pumpUntil([&] {
			auto result = pageEval("(()=>{let d=document.querySelector('#asset-details');let b=d.querySelector('button');"
				"if(d.dataset.path!='" + path + "'||!b||b.disabled)return 'wait';b.click();return 'clicked'})()");
			return result.find("clicked") != std::string::npos;
		}, 10000, path.c_str());
		runFrames(3);
	};
	auto expectEditError = [&](char const* arguments) {
		int id = ++editRequest;
		auto result = sendCommand(id, agentCommandJson(id, "scene-asset-action", arguments));
		if (result.find("E_SCENE_EDIT") == result.npos) fail("E_EDITOR_EXPECT_ERROR", result);
	};
	expectEditError(R"({"action":"add-mesh","path":"Models/Diamond.obj"})");
	// Queue both commands against one generation before ticking. Opening the document invalidates the add.
	{
		std::string error;
		if (!client.SendText(agentCommandJson(901, "scene-asset-action", R"({"action":"open","path":"Level.scene"})"), error) ||
			!client.SendText(agentCommandJson(902, "scene-asset-action", R"({"action":"add-mesh","path":"Models/Diamond.obj"})"), error))
			fail("E_EDITOR_STALE_SEND", error);
		auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while (ReadReadingsTail(readingsPath, 65536).find("requestId=902 command=scene-asset-action") == std::string::npos) {
			if (std::chrono::steady_clock::now() >= deadline) fail("E_EDITOR_STALE_QUEUE", "commands not queued");
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		bool stale = false;
		while (!stale) {
			runFrames(1);
			std::string response;
			if (client.ReceiveText(response, 50, error) && JsonIsResult(response) && JsonRequestId(response) == 902) {
				if (JsonErrorCode(response) != "E_SCENE_EDIT") fail("E_EDITOR_STALE_RESPONSE", response);
				stale = true;
			}
			if (std::chrono::steady_clock::now() >= deadline) fail("E_EDITOR_STALE_RESPONSE", "timeout");
		}
		if (readInt("scene_entities") != 0) fail("E_EDITOR_STALE_MUTATION", "stale action added an entity");
	}
	assetAction("Level.scene");
	if (readText("scene_document") != "Level.scene") fail("E_EDITOR_OPEN", readText("scene_edit_error"));
	assetAction("Models/Diamond.obj");
	std::ofstream(content / "Models/Missing.obj") << "# no product";
	expectEditError(R"({"action":"add-mesh","path":"Models/Missing.obj"})");
	if (readInt("scene_entities") != 1) fail("E_EDITOR_MISSING_PRODUCT", "document changed on failure");
	std::string firstEntity = readText("scene_selection");
	assetAction("Models/Diamond.obj");
	std::string secondEntity = readText("scene_selection");
	if (readInt("scene_entities") != 2 || firstEntity == secondEntity || secondEntity.size() != 36)
		fail("E_EDITOR_ADD", "duplicate placements did not create independent entities");

	// Read both the external image used by id 0 and the final composited UI at the same NDC points.
	auto checkGeometry = [&](char const* stage, bool middle, bool right, bool left) {
		const auto target = CreateCaptureRT(ctx, frameHost.width, frameHost.height);
		frameHost.RunFrame(target);
		bool ok = false;
		auto ui = ReadbackRGBA(ctx, target, frameHost.width, frameHost.height, &ok);
		cacore::Rect<float> rect{};
		if (!ok || !ctx.pIMGUIContext->GetSceneViewContentRect(0, &rect)) fail("E_EDITOR_UI_CAPTURE", stage);
		for (auto const& view : ctx.pIMGUIContext->GetTextureViewContexts()) {
			if (view.m_SceneViewIndex != 0 || !view.m_ExternalTexture) continue;
			auto desc = view.m_ExternalTexture->GetDescriptor();
			auto rt = ReadbackRGBA(ctx, ImageHandle(view.m_ExternalTexture), desc.width, desc.height, &ok);
			if (!ok) fail("E_EDITOR_RT_CAPTURE", stage);
			auto sample = [&](float ndc, bool mesh) {
				// The empty document starts one vertical world unit from the viewport edge.
                // Reopening fits the bounds [-.87,.87] x [-.32,.36] x [0,.2].
                bool fitted = std::string(stage) == "reopened" || std::string(stage) == "restored-size";
                float aspect = float(desc.width) / desc.height;
                float distance = fitted ? .1f + 1.25f * std::max(.34f, .87f / aspect) * std::sqrt(3.f) : std::sqrt(3.f);
                float eyeZ = distance + (fitted ? .1f : 0.f);
                float objectZ = right && ndc > .3f ? .2f : 0.f;
                float u = .5f + .5f * ndc * std::sqrt(3.f) / (aspect * (eyeZ - objectZ));
				auto src = PixelAtRGBA(rt, desc.width, desc.height, u * desc.width, .5f * desc.height);
				auto display = PixelAtRGBA(ui, frameHost.width, frameHost.height,
					rect.x + u * rect.width, rect.y + .5f * rect.height);
				auto matches = [&](auto const& pixel) {
					return mesh ? pixel[0] >= 253 && pixel[1] >= 253 && pixel[2] >= 253 :
						std::abs(pixel[0] - 59) <= 2 && std::abs(pixel[1] - 65) <= 2 && std::abs(pixel[2] - 69) <= 2;
				};
				CA_LOG("Editor scene {} x={} RT={} UI={}", stage, ndc, DescribeRGBA(src), DescribeRGBA(display));
				if (!matches(src) || !matches(display)) fail("E_EDITOR_GEOMETRY", std::string(stage) +
					" x=" + std::to_string(ndc) + " RT=" + DescribeRGBA(src) + " UI=" + DescribeRGBA(display));
			};
			for (float delta : {-.08f, .08f}) {
				sample(delta, middle); sample(.55f + delta, right); sample(-.55f + delta, left);
			}
			return;
		}
		fail("E_EDITOR_TEXTURE", stage);
	};
	checkGeometry("placed", true, false, false);

	// Drive the actual docked rows in logical ImGui coordinates, including current font metrics.
	auto& style = ImGui::GetStyle();
	float const line = ImGui::GetFontSize() + style.ItemSpacing.y;
	float const control = line + 2 * style.FramePadding.y;
	float const section = line + 2 * style.SeparatorTextPadding.y;
	auto clickRow = [&](char const* title, float x, float y) {
		auto window = ImGui::FindWindowByName(title);
		if (!window) fail("E_EDITOR_WINDOW", title);
		frameHost.syntheticMouse = true;
		frameHost.mouseX = window->DC.CursorStartPos.x + x;
		frameHost.mouseY = window->DC.CursorStartPos.y + y;
		auto origin = ImGui::GetMainViewport()->Pos;
		cawindow::WindowEvent pointer{cawindow::InputKind::Move};
		pointer.x = frameHost.mouseX - origin.x;
		pointer.y = frameHost.mouseY - origin.y;
		frameHost.mouseDown = false; sendInput(pointer); runFrames(2);
		pointer.kind = cawindow::InputKind::Button;
		pointer.action = 1; frameHost.mouseDown = true; sendInput(pointer); runFrames(1);
		pointer.action = 0; frameHost.mouseDown = false; sendInput(pointer); runFrames(1);
		frameHost.syntheticMouse = false;
	};
	auto selectFirstEntity = [&]() { clickRow("Hierarchy", 14, section + ImGui::GetFontSize() / 2); };
	auto clickSave = [&]() { clickRow("Inspector", 14, line + control / 2); };
	auto clickClose = [&]() {
		float closeX = ImGui::CalcTextSize("保存").x + 2 * style.FramePadding.x + style.ItemSpacing.x + 12;
		clickRow("Inspector", closeX, line + control / 2);
	};
	auto clickConfirmation = [&](int index) { clickRow("Inspector", 14, line * 2 + (index + .5f) * control); };
	auto setCoordinate = [&](int axis, char const* value, bool pressEnter = true) {
		clickRow("Inspector", 44, line + control + section + (axis + .5f) * control);
		auto key = [&](int code, int action, int mods) {
			cawindow::WindowEvent event{cawindow::InputKind::Key};
			event.key = event.physicalKey = code; event.action = action; event.mods = mods;
			sendInput(event);
		};
		key(CA_KEY_LEFT_CONTROL, 1, 2); key('A', 1, 2); runFrames(1);
		key('A', 0, 2); key(CA_KEY_LEFT_CONTROL, 0, 0); runFrames(1);
		for (char c : std::string(value)) {
			cawindow::WindowEvent event{cawindow::InputKind::Character}; event.key = c; sendInput(event);
		}
		runFrames(1);
		if (!pressEnter) return;
		key(CA_KEY_ENTER, 1, 0); runFrames(1);
		key(CA_KEY_ENTER, 0, 0); runFrames(2);
	};
	setCoordinate(0, "1e999");
	if (readText("scene_edit_error") == "-") fail("E_EDITOR_FINITE", "missing error for nonfinite position");
	checkGeometry("invalid-position", true, false, false);
	setCoordinate(0, "0.55");
	setCoordinate(1, "0.04");
	setCoordinate(2, "0.2");
	checkGeometry("second-moved", true, true, false);
	selectFirstEntity();
	if (readText("scene_selection") != firstEntity) fail("E_EDITOR_SELECTION", readText("scene_selection"));
	setCoordinate(0, "-0.55");
	checkGeometry("both-moved", false, true, true);
	clickClose(); // dirty close
	clickConfirmation(2);  // stay (after the warning label)
	if (readInt("scene_dirty") != 1 || readInt("scene_entities") != 2) fail("E_EDITOR_STAY", "lost dirty document");
	{
		HANDLE locked = CreateFileW((products / "Level.scene").c_str(), GENERIC_READ, FILE_SHARE_READ,
			nullptr, OPEN_EXISTING, 0, nullptr);
		if (locked == INVALID_HANDLE_VALUE) fail("E_EDITOR_LOCK", "cannot lock product for failure injection");
		clickSave();
		CloseHandle(locked);
		if (readInt("scene_dirty") != 1 || readText("scene_edit_error") == "-")
			fail("E_EDITOR_SAVE_FAILURE", "failed save lost dirty state or diagnostic");
	}
	clickSave();
	std::vector<unsigned char> sourceBytes, productBytes;
	if (readInt("scene_dirty") != 0 || !ReadWholeFileBytes(content / "Level.scene", &sourceBytes) ||
		!ReadWholeFileBytes(products / "Level.scene", &productBytes) || sourceBytes != productBytes)
		fail("E_EDITOR_SAVE", readText("scene_edit_error"));
	std::string persisted(sourceBytes.begin(), sourceBytes.end());
	for (auto const& field : {firstEntity, secondEntity, std::string("Models/Diamond.mesh"), std::string("-0.55"),
		std::string("0.04"), std::string("0.2")})
		if (persisted.find(field) == std::string::npos) fail("E_EDITOR_SAVE_FIELD", field);
	clickClose();
	if (readText("scene_document") != "-") fail("E_EDITOR_CLOSE", readText("scene_document"));
	checkGeometry("closed", false, false, false);
	assetAction("Level.scene");
	checkGeometry("reopened", false, true, true);
	assetAction("Models/Diamond.obj");
	assetAction("Level.scene"); // dirty open
	clickConfirmation(1); // discard changes and open
	if (readInt("scene_dirty") != 0 || readInt("scene_entities") != 2) fail("E_EDITOR_DISCARD", "discard failed");
	std::ofstream(content / "Corrupt.scene") << "{}";
	expectEditError(R"({"action":"open","path":"Corrupt.scene"})");
	if (readText("scene_document") != "Level.scene") fail("E_EDITOR_CORRUPT", "corrupt open lost document");
	SetEnvironmentVariableA("CASCADED_IMGUI_DOCKING_ZERO_SIZE", "1");
	runFrames(3);
	SetEnvironmentVariableA("CASCADED_IMGUI_DOCKING_ZERO_SIZE", nullptr);
	runFrames(4);
	checkGeometry("restored-size", false, true, true);
	// Open the same v3 asset in the game and the editor. Only the window under the
	// pointer may consume a gesture. Compare both GPU targets across each operation.
	SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", "1");
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "editorCamera");
	runFrames(1);
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "cached");
	assetAction("Level.scene");
	selectFirstEntity();
	if (readText("scene_selection") != firstEntity) fail("E_CAMERA_SELECTION", readText("scene_selection"));
	auto gameState = [&]() {
		HostProbeReadings value;
		if (!ReadHostProbeReadings("test_output/TestEditorAgentControl.log", "referenced-mesh", &value))
			fail("E_GAME_CAMERA", host->LastError());
		return value;
	};
	auto gameImage = [&]() {
		auto image = ResolveProbeObjects(gameState()).captureImage;
		if (!image.IsValid()) fail("E_GAME_CAMERA", "no game image");
		bool ok = false;
		auto pixels = ReadbackRGBA(ctx, image, 320, 240, &ok);
		if (!ok || PixelAtRGBA(pixels, 320, 240, 160, 120)[0] < 253 ||
			PixelAtRGBA(pixels, 320, 240, 250, 120)[0] > 2) fail("E_GAME_CAMERA", "game camera framing");
		return pixels;
	};
	auto previewImage = [&](char const* stage) {
		runFrames(2);
		auto target = CreateCaptureRT(ctx, frameHost.width, frameHost.height);
		frameHost.RunFrame(target);
		bool composited = false;
		auto ui = ReadbackRGBA(ctx, target, frameHost.width, frameHost.height, &composited);
		cacore::Rect<float> rect{};
		if (!composited || !ctx.pIMGUIContext->GetSceneViewContentRect(0, &rect))
			fail("E_EDITOR_CAMERA", "missing composited frame");
		for (auto const& view : ctx.pIMGUIContext->GetTextureViewContexts()) {
			if (view.m_SceneViewIndex != 0 || !view.m_ExternalTexture) continue;
			auto desc = view.m_ExternalTexture->GetDescriptor();
			bool ok = false;
			auto pixels = ReadbackRGBA(ctx, ImageHandle(view.m_ExternalTexture), desc.width, desc.height, &ok);
			if (!ok) fail("E_EDITOR_CAMERA", stage);
			auto png = std::string("test_output/sceneview-") + stage + "-" + ctx.backendName.c_str() + ".png";
			stbi_write_png(png.c_str(), desc.width, desc.height, 4, pixels.data(), desc.width * 4);
			if (std::string(stage) == "orbit" || std::string(stage) == "zoom") {
				int visibleMesh = 0, background = 0;
				for (uint32_t y = 4; y + 4 < desc.height; y += 7)
					for (uint32_t x = 4; x + 4 < desc.width; x += 7) {
						auto expected = PixelAtRGBA(pixels, desc.width, desc.height, x, y);
						if (PixelAtRGBA(pixels, desc.width, desc.height, x-2, y-2) != expected ||
							PixelAtRGBA(pixels, desc.width, desc.height, x+2, y+2) != expected) continue;
						auto display = PixelAtRGBA(ui, frameHost.width, frameHost.height,
							rect.x + (x+.5f)*rect.width/desc.width, rect.y + (y+.5f)*rect.height/desc.height);
						if (display != expected) fail("E_EDITOR_CAMERA_COMPOSITE", stage);
						if (expected[0] > 250) ++visibleMesh; else ++background;
					}
				if (visibleMesh < 4 || background < 4) fail("E_EDITOR_CAMERA_COMPOSITE", "missing mesh or background");
				auto compositePng = std::string("test_output/editor-") + stage + "-" + ctx.backendName.c_str() + ".png";
				stbi_write_png(compositePng.c_str(), frameHost.width, frameHost.height, 4, ui.data(), frameHost.width * 4);
			}
			return pixels;
		}
		fail("E_EDITOR_CAMERA", "missing SceneView");
		return std::vector<uint8_t>{};
	};
	auto gameBefore = gameImage();
	auto before = previewImage("initial");
	int const oldWidth = frameHost.width, oldHeight = frameHost.height;
	auto resize = [&](int width) {
		frameHost.window->SetWindowSize(width, oldHeight);
		runFrames(4);
		frameHost.window->GetWindowSize(frameHost.width, frameHost.height);
		runFrames(3);
	};
	resize(oldWidth + 320);
	auto wider = previewImage("wide");
	auto whiteCount = [](std::vector<uint8_t> const& pixels) {
		size_t count = 0;
		for (size_t i = 0; i < pixels.size(); i += 4)
			if (pixels[i] > 250 && pixels[i+1] > 250 && pixels[i+2] > 250) ++count;
		return count;
	};
	auto white = whiteCount(before);
	if (!white || wider.size() <= before.size() || std::abs(double(whiteCount(wider)) / white - 1) > .05 ||
		gameImage() != gameBefore) fail("E_EDITOR_CAMERA_ASPECT", "changing width distorted a mesh or moved the game camera");
	resize(oldWidth);
	cacore::Rect<float> imageRect{};
	ctx.pIMGUIContext->GetSceneViewContentRect(0, &imageRect);
	frameHost.syntheticMouse = true;
	frameHost.mouseX = ImGui::GetMainViewport()->Pos.x + imageRect.x + imageRect.width * .5f;
	frameHost.mouseY = ImGui::GetMainViewport()->Pos.y + imageRect.y + imageRect.height * .5f;
	runFrames(2);
	auto pointer = [&](cawindow::InputKind kind, int button = 0, int action = 0, float wheel = 0) {
		cawindow::WindowEvent event{kind};
		auto origin = ImGui::GetMainViewport()->Pos;
		event.x = frameHost.mouseX - origin.x; event.y = frameHost.mouseY - origin.y;
		event.key = button; event.action = action; event.dy = wheel;
		sendInput(event);
	};
	auto drag = [&](int button, int dx, int dy) {
		pointer(cawindow::InputKind::Button, button, 1); runFrames(1);
		frameHost.mouseX += dx; frameHost.mouseY += dy;
		pointer(cawindow::InputKind::Move); runFrames(2);
		pointer(cawindow::InputKind::Button, button, 0); runFrames(2);
	};
	auto hooks = gameState();
	int const framesBeforeNavigation = frameHost.frames;
	drag(1, 45, 12);
	auto orbit = previewImage("orbit");
	drag(2, -15, 8);
	auto pan = previewImage("pan");
	pointer(cawindow::InputKind::Wheel, 0, 0, 2); runFrames(2);
	auto zoom = previewImage("zoom");
	if (before == orbit || orbit == pan || pan == zoom) fail("E_EDITOR_NAVIGATION", "gesture left preview unchanged");
	pointer(cawindow::InputKind::Button, 1, 1); runFrames(1);
	auto inspectorWindow = ImGui::FindWindowByName("Inspector");
	frameHost.mouseX = inspectorWindow->DC.CursorStartPos.x + 44;
	frameHost.mouseY = inspectorWindow->DC.CursorStartPos.y + 50;
	pointer(cawindow::InputKind::Move); runFrames(2);
	pointer(cawindow::InputKind::Button, 1, 0); runFrames(2);
	auto released = previewImage("released");
	frameHost.mouseX += 20; pointer(cawindow::InputKind::Move);
	pointer(cawindow::InputKind::Wheel, 0, 0, 1); runFrames(2);
	if (previewImage("outside") != released) fail("E_EDITOR_NAVIGATION", "outside gesture changed preview");
	frameHost.mouseX = ImGui::GetMainViewport()->Pos.x + imageRect.x + imageRect.width * .5f;
	frameHost.mouseY = ImGui::GetMainViewport()->Pos.y + imageRect.y + imageRect.height * .5f;
	pointer(cawindow::InputKind::Move); runFrames(2);
	pointer(cawindow::InputKind::Button, 1, 1); runFrames(1);
	cawindow::WindowEvent lost{cawindow::InputKind::Focus}; sendInput(lost);
	lost.action = 1; sendInput(lost); runFrames(2);
	auto refocused = previewImage("refocused");
	frameHost.mouseX += 18; pointer(cawindow::InputKind::Move); runFrames(2);
	if (previewImage("unheld") != refocused) fail("E_EDITOR_NAVIGATION", "focus restored a cancelled orbit");
	pointer(cawindow::InputKind::Button, 1, 0); runFrames(1);
	drag(1, 20, 8);
	if (previewImage("new-orbit") == refocused) fail("E_EDITOR_NAVIGATION", "fresh orbit did not reactivate");
	focusSearch();
	auto whileEditing = previewImage("search-focused");
	pointer(cawindow::InputKind::Move); pointer(cawindow::InputKind::Wheel, 0, 0, 1); runFrames(3);
	if (previewImage("hover-zoom") == whileEditing) fail("E_EDITOR_NAVIGATION", "search focus swallowed scene wheel");
	sendInput(fresh); runFrames(2);
	if (!fieldHas("a")) fail("E_WINDOW_INPUT", "hovering SceneView stole keyboard focus");
	backspace(); runFrames(2);
	frameHost.syntheticMouse = false;
	auto after = gameState();
	if (gameImage() != gameBefore || readText("scene_selection") != firstEntity || readInt("scene_dirty") ||
		after.I64("onStart") != hooks.I64("onStart") ||
		frameHost.frames - framesBeforeNavigation != after.I64("onUpdate") - hooks.I64("onUpdate"))
		fail("E_CAMERA_ISOLATION", "preview changed game, hooks or document");
	std::vector<unsigned char> lensBefore, lensAfter;
	ReadWholeFileBytes(content / "Level.scene", &lensBefore);
	clickSave();
	if (!ReadWholeFileBytes(content / "Level.scene", &lensAfter) || lensBefore != lensAfter)
		fail("E_CAMERA_ISOLATION", "navigation changed serialized scene");
	auto clickPlay = [&]() {
		float buttonWidth = ImGui::CalcTextSize("保存").x + 2 * style.FramePadding.x + style.ItemSpacing.x;
		clickRow("Inspector", 2 * buttonWidth + 12, line + control / 2);
		runFrames(2);
	};
	auto clickStop = [&]() { clickRow("Inspector", 14, line + control / 2); runFrames(2); };
	clickPlay();
	if (readInt("scene_play") || readText("scene_play_error") == "-" || gameImage() != gameBefore)
		fail("E_PLAY_OCCUPIED", "play replaced an active game or failed silently");
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "close"); runFrames(1);
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "cached");
	setCoordinate(0, "-0.75", false);
	auto dirtyPreview = previewImage("play-start");
	SetEnvironmentVariableA("CASCADED_PLAY_ENTITY", firstEntity.c_str());
	auto const script = content / "Speed.cs";
	auto speed = [&](int value) {
		std::ofstream(script) << "public sealed partial class ReloadProbe { static partial void Configure(ref int speed) => speed = "
			<< value << "; }";
	};
	if (reloadAcceptance) {
		auto waitStatus = [&](char const* message) {
			pumpUntil([&] { return readText("script_compile_status").find(message) != std::string::npos; },
				90000, message);
		};
		auto waitSpeed = [&](int value) {
			pumpUntil([&] { return EnvTextA("RELOAD_ACTIVE") == std::to_string(value); }, 90000, "activate compiled scripts");
		};
		auto move = [&](char const* expected) {
			SetEnvironmentVariableA("RELOAD_COMMAND", "move"); runFrames(1);
			if (EnvTextA("RELOAD_MOVE") != expected) fail("E_RELOAD_MOVE", EnvTextA("RELOAD_MOVE"));
		};
		waitSpeed(1);
		auto* factory = ctx.pResourceManagingSystem->GetFactory("reload.settings");
		if (!factory) fail("E_RELOAD_FACTORY", "missing native factory");
		std::vector<unsigned char> factoryStorage, resourceStorage;
		auto factoryApi = FetchReverseTable<resource_management__IResourceFactoryApi_v2>(
			host, kBindingInterfaceIdresource_management__IResourceFactory, factoryStorage);
		auto resourceApi = FetchReverseTable<resource_management__IResourceApi_v2>(
			host, kBindingInterfaceIdresource_management__IResource, resourceStorage);
		auto factoryHandle = readInt("script_factory_handle");
		auto resourceHandle = readInt("script_resource_handle");
		auto verifyResource = [&] {
			auto resource = ctx.pResourceManagingSystem->GetResource("reload-settings.json");
			if (!factoryApi || !resourceApi || !resourceHandle || !factoryHandle || !resource ||
				resourceApi->ResolveImpl(resourceHandle) != resource.get() || factoryApi->ResolveImpl(factoryHandle) != factory ||
				resourceApi->ReverseKeepAliveCount(resourceHandle) != 1 || factoryApi->ReverseKeepAliveCount(factoryHandle) != 1)
				fail("E_RELOAD_OWNERSHIP", "resource or factory handle changed");
			ReverseRecordingBatch batch;
			resource->Serialize(&batch);
			std::string json(batch.Bytes.begin(), batch.Bytes.end());
			if (batch.Submits != 1 || json.find("\"Value\":73") == std::string::npos)
				fail("E_RELOAD_SERIALIZE", json);
		};
		verifyResource();
		ctx.pResourceManagingSystem->CreateResource("reload.settings", "native-only.json");
		ctx.pResourceManagingSystem->ReleaseResource("native-only.json");
		clickPlay(); move("-0.75,0.25,73");
		SetEnvironmentVariableA("RELOAD_COMMAND", "worker"); runFrames(1);
		pumpUntil([&] { return EnvTextA("RELOAD_WORKER") == "running"; }, 5000, "game worker");
		speed(2); waitStatus("停止试玩后生效");
		speed(3); waitStatus("正在编译"); waitStatus("停止试玩后生效");
		if (EnvTextA("RELOAD_ACTIVE") != "1") fail("E_RELOAD_EARLY", "switched during play");
		clickStop(); waitStatus("等待脚本任务结束");
		SetEnvironmentVariableA("RELOAD_RELEASE", "1"); waitSpeed(3);
		if (EnvTextA("RELOAD_WORKER") != "cancelled") fail("E_RELOAD_WORKER", EnvTextA("RELOAD_WORKER"));
		clickPlay(); move("-0.75,2.25,73"); clickStop();
		std::ofstream(script) << "#error reload-compile-fixture"; waitStatus("reload-compile-fixture");
		clickPlay(); move("-0.75,2.25,73"); clickStop();
		auto foreign = castl::shared_ptr<resource_management::IResourceFactory>(new NativeProbeFactory(),
			[](resource_management::IResourceFactory* factory) { delete factory; });
		ctx.pResourceManagingSystem->RegisterFactory("CppProbe", foreign);
		std::ofstream(script) << "[Scripting.Managed.Assets.AssetType(\"CppProbe\")] public sealed partial class Conflict { public int Value; }";
		waitStatus("Resource factory 'CppProbe' already exists"); verifyResource();
		if (ctx.pResourceManagingSystem->GetFactory("CppProbe") != foreign.get()) fail("E_RELOAD_FOREIGN", "foreign factory changed");
		ctx.pResourceManagingSystem->UnregisterFactory("CppProbe");
		auto source = project / "Scripting/Game/ReloadProbe.cs";
		std::vector<unsigned char> original;
		if (!ReadWholeFileBytes(source, &original)) fail("E_RELOAD_SOURCE", source.string());
		std::string incompatible(original.begin(), original.end());
		auto attribute = incompatible.find("AssetType(\"reload.settings\")");
		if (attribute == std::string::npos) fail("E_RELOAD_SOURCE", "asset attribute missing");
		incompatible.insert(attribute + std::string("AssetType(\"reload.settings\"").size(), ", Version = 2");
		std::ofstream(source, std::ios::binary) << incompatible;
		speed(4); waitStatus("Unsupported version"); verifyResource();
		if (readText("script_compile_status").find("reload-settings.json") == std::string::npos)
			fail("E_RELOAD_DIAGNOSTIC", readText("script_compile_status"));
		std::ofstream(source, std::ios::binary).write(reinterpret_cast<char const*>(original.data()), original.size());
		speed(-1); waitStatus("Rejected candidate fixture"); verifyResource();
		clickPlay(); move("-0.75,2.25,73"); clickStop();
		for (int version = 4; version <= 12; ++version) {
			speed(version); waitSpeed(version); verifyResource();
			if (ctx.pResourceManagingSystem->GetFactory("reload.settings") != factory)
				fail("E_RELOAD_FACTORY", "native factory replaced or duplicated");
		}
		SetEnvironmentVariableA("RELOAD_COMMAND", "check"); runFrames(1);
		if (EnvTextA("RELOAD_CHECK") != "15,1,73,False,0" || readText("scene_selection") != firstEntity ||
			readInt("scene_dirty") != 1 || previewImage("reload-finished") != dirtyPreview)
			fail("E_RELOAD_FINAL", EnvTextA("RELOAD_CHECK"));
		CA_LOG("Script reload verified old contexts, resource callbacks, deferred activation and retained document: {}", EnvTextA("RELOAD_CHECK"));
	}
	for (int round = 0; round < 2; ++round) {
		clickPlay();
		if (readInt("scene_play") != 1) fail("E_PLAY_START", readText("scene_play_error"));
		SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "play.move"); runFrames(1);
		SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "cached");
		if (gameImage() != gameBefore || previewImage("play-running") != dirtyPreview)
			fail("E_PLAY_VIEW", "game and editor transforms or camera changed unexpectedly");
		expectEditError(R"({"action":"open","path":"Level.scene"})");
		clickStop();
		std::vector<unsigned char> productAfter;
		if (readInt("scene_play") || readInt("scene_dirty") != 1 || readText("scene_selection") != firstEntity ||
			previewImage("play-stopped") != dirtyPreview ||
			!ReadWholeFileBytes(content / "Level.scene", &lensAfter) || lensBefore != lensAfter ||
			!ReadWholeFileBytes(products / "Level.scene", &productAfter) || lensBefore != productAfter)
			fail("E_PLAY_RESTORE", "stop did not preserve document, preview or persisted bytes");
	}
	SetEnvironmentVariableA("CASCADED_PLAY_ENTITY", nullptr);
	assetAction("Level.scene");
	clickConfirmation(1);
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", nullptr);
	SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", nullptr);
	// Use the normal standalone game-window path while the editor is also open.
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "input.begin");
	runFrames(1);
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "input.observe");
	HWND gameWindow = FindInputTestGameWindow();
	if (!gameWindow) fail("E_GAME_INPUT", "game did not create its own window");
	auto gameKey = [&](UINT message, bool repeat = false) { SendInputTestW(gameWindow, message, repeat); };
	auto expectGame = [&](char const* expected) {
		runFrames(3);
		auto actual = EnvTextA("CASCADED_INPUT_OBSERVED");
		if (actual != expected) fail("E_GAME_INPUT", actual + " expected " + expected);
	};
	SetFocus(gameWindow); runFrames(2);
	gameKey(WM_KEYDOWN); gameKey(WM_KEYUP); expectGame("1,1,0");
	gameKey(WM_KEYDOWN); expectGame("2,1,1");
	SetFocus(frameHost.hwnd); expectGame("2,2,0");
	focusSearch();
	cawindow::WindowEvent w{cawindow::InputKind::Character}; w.key = 'w'; sendInput(w);
	pumpUntil([&] { return fieldHas("w"); }, 8000, "typing W in editor while game is running");
	expectGame("2,2,0"); backspace(); runFrames(2);
	auto inspector = ImGui::FindWindowByName("Inspector");
	auto origin = ImGui::GetMainViewport()->Pos;
	cawindow::WindowEvent activate{cawindow::InputKind::Button};
	activate.x = inspector->DC.CursorStartPos.x + 44 - origin.x;
	activate.y = inspector->DC.CursorStartPos.y + line + control + section + .5f * control - origin.y;
	activate.action = 1; sendInput(activate); runFrames(1);
	activate.action = 0; sendInput(activate); runFrames(2);
	SendInputTestW(frameHost.hwnd, WM_KEYDOWN); sendInput(w); SendInputTestW(frameHost.hwnd, WM_KEYUP);
	expectGame("2,2,0");
	if (!fieldHas("")) fail("E_GAME_INPUT", "Inspector typing leaked into the search field");
	SetFocus(gameWindow); expectGame("2,2,0");
	gameKey(WM_KEYDOWN, true); expectGame("2,2,0");
	gameKey(WM_KEYUP); gameKey(WM_KEYDOWN); expectGame("3,2,1");
	gameKey(WM_KEYUP); expectGame("3,3,0");
	pumpUntil([&] { return EnvTextA("CASCADED_INPUT_WORKER") == "matched"; }, 8000, "worker snapshot lifetime");
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "close"); runFrames(1);
	// The standalone session retains its input target across scene changes.
	// Release that target through the existing transition to offscreen mode.
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", nullptr);
	SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", "1"); runFrames(2);
	SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", nullptr);
	SetFocus(frameHost.hwnd);
	clickPlay();
	gameWindow = FindInputTestGameWindow();
	if (!gameWindow) fail("E_PLAY_WINDOW", "play did not open a game window");
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "play.input"); runFrames(1);
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "input.observe");
	SetFocus(gameWindow); runFrames(2);
	gameKey(WM_KEYDOWN); expectGame("1,0,1");
	SetFocus(frameHost.hwnd); expectGame("1,1,0");
	SendInputTestW(frameHost.hwnd, WM_KEYDOWN); SendInputTestW(frameHost.hwnd, WM_KEYUP); expectGame("1,1,0");
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", nullptr);
	if (reloadAcceptance) {
		speed(13);
		pumpUntil([&] { return readText("script_compile_status").find("停止试玩后生效") != std::string::npos; },
			90000, "compiled before native window close");
	}
	SendMessageW(gameWindow, WM_CLOSE, 0, 0);
	runFrames(3);
	if (readInt("scene_play") || readInt("scene_dirty") || FindInputTestGameWindow())
		fail("E_PLAY_CLOSE", "closing game window did not restore clean document");
	clickPlay();
	gameWindow = FindInputTestGameWindow();
	if (reloadAcceptance && EnvTextA("RELOAD_ACTIVE") != "13") fail("E_RELOAD_REOPEN", EnvTextA("RELOAD_ACTIVE"));
	if (!gameWindow) fail("E_PLAY_REOPEN", "second game window missing");
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "play.input"); runFrames(1);
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", "input.observe");
	SetFocus(gameWindow); runFrames(2);
	gameKey(WM_KEYDOWN); gameKey(WM_KEYUP); expectGame("1,1,0");
	SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", nullptr);
	clickStop();
	SetFocus(frameHost.hwnd); runFrames(2);
	assetAction("Level.scene");
	CA_LOG("Editor scene saved and reopened source={} product={} ids={} / {}", (content / "Level.scene").string(),
		(products / "Level.scene").string(), firstEntity, secondEntity);

	int const screenshotRequestId = 301;
	std::string windowShot;
	{
		RECT bounds{};
		GetWindowRect(frameHost.hwnd, &bounds);
		struct Cover {
			HWND window;
			~Cover() { if (window) DestroyWindow(window); }
		} cover{CreateCaptureStimulusWindow(1)};
		if (!cover.window) fail("E_EDITOR_COVER", "cannot create occluding window");
		SetWindowPos(cover.window, HWND_TOPMOST, bounds.left, bounds.top, bounds.right - bounds.left,
			bounds.bottom - bounds.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
		UpdateWindow(cover.window);
		POINT center{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
		if (WindowFromPoint(center) != cover.window) fail("E_EDITOR_COVER", "editor is not occluded");
		windowShot = sendCommand(screenshotRequestId, agentCommandJson(screenshotRequestId, "ui-screenshot",
			R"({"target":"window"})"));
	}
	if (windowShot.find("\"ok\":true") == std::string::npos)
	{
		fail("E_AGENTCONTROL_SHOT_OK", "ui-screenshot{window} 失败：" + windowShot);
	}
	std::string const windowShotPath = JsonStringField(windowShot, "path");
	int const shotWidth = JsonIntField(windowShot, "width");
	int const shotHeight = JsonIntField(windowShot, "height");
	{
		int sceneLeft = 0;
		int sceneTop = 0;
		int sceneWidth = 0;
		int sceneHeight = 0;
		if (!clientRect("shell_winrect_sceneview", &sceneLeft, &sceneTop, &sceneWidth, &sceneHeight))
		{
			fail("E_AGENTCONTROL_SHOT_RECT", "读数里取不到 shell_winrect_sceneview");
		}
		if (std::abs(shotWidth - static_cast<int>(frameHost.width)) > 1 ||
			std::abs(shotHeight - static_cast<int>(frameHost.height)) > 1)
		{
			fail("E_AGENTCONTROL_SHOT_SIZE", "整窗 PNG 尺寸 " + std::to_string(shotWidth) + "x" +
				std::to_string(shotHeight) + " != 客户区 " + std::to_string(frameHost.width) + "x" +
				std::to_string(frameHost.height));
		}
		int background = 0;
		int white = 0;
		int distinct = 0;
		int sampleFail = 0;
		samplePngFeatures(windowShotPath, sceneLeft, sceneTop, sceneWidth, sceneHeight, &background, &white, &distinct,
			&sampleFail);
		if (sampleFail != 0)
		{
			fail("E_AGENTCONTROL_SHOT_DECODE",
				"整窗 PNG 解不开（stbi_load 失败码 " + std::to_string(sampleFail) + "，路径 " + windowShotPath + "）");
		}
		if (background < 100 || white < 50)
		{
			fail("E_AGENTCONTROL_SHOT_SCENE",
				"整窗 PNG 的 SceneView 区没采到特征色：灰 " + std::to_string(background) + " 点、白 " + std::to_string(white) +
					" 点（期望灰 ≥100、白 ≥50；裁剪错误或捕获源不是这一帧的绘制）");
		}
		int panelLeft = 0;
		int panelTop = 0;
		int panelWidth = 0;
		int panelHeight = 0;
		if (!clientRect("shell_winrect_asset", &panelLeft, &panelTop, &panelWidth, &panelHeight))
		{
			fail("E_AGENTCONTROL_SHOT_PANEL_RECT", "读数里取不到 shell_winrect_asset");
		}
		int panelBackground = 0;
		int panelWhite = 0;
		int panelDistinct = 0;
		samplePngFeatures(windowShotPath, panelLeft, panelTop, panelWidth, panelHeight, &panelBackground, &panelWhite,
			&panelDistinct, &sampleFail);
		if (sampleFail != 0 || panelDistinct < 4)
		{
			fail("E_AGENTCONTROL_SHOT_PANEL",
				"整窗 PNG 的资产面板区不是非纯色（distinct=" + std::to_string(panelDistinct) + "）");
		}
		CA_LOG("TestEditorAgentControl ui-screenshot window：{}x{}、SceneView 区灰 {} 点/白 {} 点、面板区 {} 种颜色（{}）",
			shotWidth, shotHeight, background, white, panelDistinct, windowShotPath);
	}

	// panel 裁剪：PNG 尺寸 == 该窗矩形 ±1px。
	{
		int const requestId = 302;
		std::string const result =
			sendCommand(requestId, agentCommandJson(requestId, "ui-screenshot", "{\"target\":\"panel:资产浏览器\"}"));
		if (result.find("\"ok\":true") == std::string::npos)
		{
			fail("E_AGENTCONTROL_PANEL_OK", "ui-screenshot{panel:资产浏览器} 失败：" + result);
		}
		cacore::Rect<float> rect{};
		if (std::sscanf(readText("shell_winrect_asset").c_str(), "%f,%f,%f,%f", &rect.x, &rect.y, &rect.width,
				&rect.height) != 4)
		{
			fail("E_AGENTCONTROL_PANEL_RECT", "读数里取不到 shell_winrect_asset");
		}
		int const width = JsonIntField(result, "width");
		int const height = JsonIntField(result, "height");
		if (std::abs(width - static_cast<int>(std::lround(rect.width))) > 1 ||
			std::abs(height - static_cast<int>(std::lround(rect.height))) > 1)
		{
			fail("E_AGENTCONTROL_PANEL_SIZE",
				"panel PNG 尺寸 " + std::to_string(width) + "x" + std::to_string(height) + " != 窗矩形 " +
					std::to_string(rect.width) + "x" + std::to_string(rect.height) + "（±1px）");
		}
		CA_LOG("TestEditorAgentControl ui-screenshot panel:资产浏览器：{}x{} == 窗矩形 {}x{}", width, height,
			rect.width, rect.height);
	}

	// ---- 5. 红态 selftest=wrong-src：同一套特征采样必须判白 ----
	{
		int const requestId = 303;
		std::string const result = sendCommand(requestId,
			agentCommandJson(requestId, "ui-screenshot", "{\"target\":\"window\",\"selftest\":\"wrong-src\"}"));
		if (result.find("\"ok\":true") == std::string::npos)
		{
			fail("E_AGENTCONTROL_WRONGSRC_OK", "红态 wrong-src 应仍回 PNG（判据在内容）：" + result);
		}
		std::string const path = JsonStringField(result, "path");
		int sceneLeft = 0;
		int sceneTop = 0;
		int sceneWidth = 0;
		int sceneHeight = 0;
		if (!clientRect("shell_winrect_sceneview", &sceneLeft, &sceneTop, &sceneWidth, &sceneHeight))
		{
			fail("E_AGENTCONTROL_WRONGSRC_RECT", "读数里取不到 shell_winrect_sceneview");
		}
		int background = 0;
		int white = 0;
		int distinct = 0;
		int sampleFail = 0;
		samplePngFeatures(path, sceneLeft, sceneTop, sceneWidth, sceneHeight, &background, &white, &distinct, &sampleFail);
		if (sampleFail != 0)
		{
			fail("E_AGENTCONTROL_WRONGSRC_DECODE", "红态 PNG 解不开（码 " + std::to_string(sampleFail) + "）");
		}
		if (background != 0 || white != 0 || distinct != 1)
		{
			fail("E_AGENTCONTROL_WRONGSRC_RED",
				"红态 wrong-src 没判红：灰 " + std::to_string(background) + "、白 " + std::to_string(white) + "、颜色数 " +
					std::to_string(distinct) + "（期望 0/0/1 —— 判据必须能失败）");
		}
		CA_LOG("TestEditorAgentControl 红态 wrong-src 判红：灰 0 点、白 0 点、颜色数 1（{}）", path);
	}

	// ---- 6. ui-action：page-eval 选中资产 + select-tab 往返 + 红态 no-inject ----
	{
		int const selectRequestId = 401;
		std::string const expression =
			"(function(){var r=document.querySelector('.tree-file[data-path=\"Shaders/FinalBlit.slang\"]');"
			"if(!r)return 'missing';r.click();return r.getAttribute('data-path');})()";
		std::string args = "{\"expression\":" + JsonEscapeForTest(expression) + "}";
		std::string const result =
			sendCommand(selectRequestId, agentCommandJson(selectRequestId, "ui-action", args.c_str()));
		if (result.find("\"ok\":true") == std::string::npos || result.find("Shaders/FinalBlit.slang") == std::string::npos)
		{
			fail("E_AGENTCONTROL_PAGEEVAL", "page-eval 没选中资产：" + result);
		}
		runFrames(2);
		int const queryRequestId = 402;
		std::string const query = sendCommand(queryRequestId,
			agentCommandJson(queryRequestId, "ui-query", "{}"));
		if (query.find("\"selected\":\"Shaders/FinalBlit.slang\"") == std::string::npos)
		{
			fail("E_AGENTCONTROL_PAGE_SELECTED", "ui-query 的 page.selected 没跟上 page-eval 的结果：" + query);
		}
		if (readInt("cef_tab_visible") != 1)
		{
			fail("E_AGENTCONTROL_TAB_BASELINE", "切页签前 cef_tab_visible 应为 1，实际 " +
				std::to_string(readInt("cef_tab_visible")));
		}
		CA_LOG("TestEditorAgentControl ui-action page-eval：选中 Shaders/FinalBlit.slang，page.selected 对账通过");

		// select-tab Console：cef_tab_visible 1 → 0。
		int const toConsole = 403;
		std::string const consoleResult = sendCommand(toConsole,
			agentCommandJson(toConsole, "ui-action", "{\"target\":\"Console\"}"));
		if (consoleResult.find("\"ok\":true") == std::string::npos)
		{
			fail("E_AGENTCONTROL_TAB_CONSOLE", "select-tab Console 失败：" + consoleResult);
		}
		pumpUntil([&]() { return readInt("cef_tab_visible") == 0; }, 20000, "cef_tab_visible 变成 0（Console 选中）");
		int const query2 = 404;
		std::string const queryAfterConsole =
			sendCommand(query2, agentCommandJson(query2, "ui-query", "{}"));
		if (queryAfterConsole.find("\"cef_tab_visible\":0") == std::string::npos)
		{
			fail("E_AGENTCONTROL_TAB_QUERY", "切到 Console 后 ui-query 的 shell.cef_tab_visible 不是 0：");
		}

		// 切回资产浏览器：cef_tab_visible 0 → 1。
		int const toAsset = 405;
		std::string const assetResult = sendCommand(toAsset,
			agentCommandJson(toAsset, "ui-action", "{\"target\":\"资产浏览器\"}"));
		if (assetResult.find("\"ok\":true") == std::string::npos)
		{
			fail("E_AGENTCONTROL_TAB_ASSET", "select-tab 资产浏览器失败：" + assetResult);
		}
		pumpUntil([&]() { return readInt("cef_tab_visible") == 1; }, 20000, "cef_tab_visible 回到 1");
		CA_LOG("TestEditorAgentControl ui-action select-tab：资产浏览器 → Console → 资产浏览器，cef_tab_visible 1→0→1");

		// 红态 no-inject：页签没切（selected 仍是资产浏览器、cef_tab_visible 仍 1）。
		int const noInject = 406;
		std::string const noInjectResult = sendCommand(noInject,
			agentCommandJson(noInject, "ui-action", "{\"target\":\"Console\",\"selftest\":\"no-inject\"}"));
		if (noInjectResult.find("\"ok\":true") == std::string::npos)
		{
			fail("E_AGENTCONTROL_NOINJECT_OK", "红态 no-inject 仍应回 ok（判据是页签没切）：" + noInjectResult);
		}
		int const noInjectSelectedIsAsset = noInjectResult.find("\\u8D44\\u4EA7\\u6D4F\\u89C8\\u5668") !=
			std::string::npos ? 1 : 0;
		if (noInjectSelectedIsAsset != 1)
		{
			fail("E_AGENTCONTROL_NOINJECT_RED", "红态 no-inject 的 selected 应是「资产浏览器」：" + noInjectResult);
		}
		if (readInt("cef_tab_visible") != 1)
		{
			fail("E_AGENTCONTROL_NOINJECT_TAB", "红态 no-inject 之后 cef_tab_visible 仍应是 1，实际 " +
				std::to_string(readInt("cef_tab_visible")));
		}
		CA_LOG("TestEditorAgentControl 红态 no-inject 判红：selected 仍是资产浏览器、cef_tab_visible 仍 1");
	}

	// ---- 7. 红态 selftest=stale-query：响应 shell 组落后于读数当前值 ----
	{
		int const normal = 501;
		std::string const fresh = sendCommand(normal, agentCommandJson(normal, "ui-query", "{}"));
		int const freshTick = JsonIntField(fresh, "tick");
		if (freshTick < 1 || fresh.find("\"cef_tab_visible\":1") == std::string::npos)
		{
			fail("E_AGENTCONTROL_STALE_PRECOND", "stale-query 的前置条件不成立（需要先有一次 cef_tab_visible=1 的答案）：" +
				fresh);
		}
		// 制造状态变化：切到 Console（读数变 0），再要一份缓存答案。
		int const switchRequest = 502;
		(void)sendCommand(switchRequest, agentCommandJson(switchRequest, "ui-action", "{\"target\":\"Console\"}"));
		pumpUntil([&]() { return readInt("cef_tab_visible") == 0; }, 20000, "cef_tab_visible 变成 0（制造状态变化）");
		int const staleRequest = 503;
		std::string const stale = sendCommand(staleRequest,
			agentCommandJson(staleRequest, "ui-query", "{\"selftest\":\"stale-query\"}"));
		int const staleTick = JsonIntField(stale, "tick");
		if (stale.find("\"cef_tab_visible\":1") == std::string::npos)
		{
			fail("E_AGENTCONTROL_STALE_SHAPE", "红态 stale-query 应回上一次的缓存（cef_tab_visible=1）：" + stale);
		}
		if (readInt("cef_tab_visible") != 0)
		{
			fail("E_AGENTCONTROL_STALE_CURRENT", "红态构造失败：读数当前值应已是 0，实际 " +
				std::to_string(readInt("cef_tab_visible")));
		}
		if (staleTick != freshTick)
		{
			CA_LOG("TestEditorAgentControl 红态 stale-query：tick 也落后（{} vs {}），但判红锚在 shell 组与读数当前值",
				staleTick, freshTick);
		}
		CA_LOG("TestEditorAgentControl 红态 stale-query 判红：响应 shell.cef_tab_visible=1 vs 读数当前 0（tick {}）",
			staleTick);
		// 切回资产页签，让后面的最小化用例在正常态上跑。
		int const backRequest = 504;
		(void)sendCommand(backRequest, agentCommandJson(backRequest, "ui-action", "{\"target\":\"资产浏览器\"}"));
		pumpUntil([&]() { return readInt("cef_tab_visible") == 1; }, 20000, "cef_tab_visible 回到 1");
	}

	// ---- 8. 最小化：E_AGENT_MINIMIZED（帧循环照跑、绘制跳过；不许回空图/旧图）----
	{
		if (frameHost.hwnd == nullptr)
		{
			fail("E_AGENTCONTROL_MIN_HWND", "没有主窗 HWND，最小化用例不可执行");
		}
		::ShowWindow(frameHost.hwnd, SW_MINIMIZE);
		pumpUntil([&]() { return readInt("shell_minimized") == 1; }, 20000, "窗口进入最小化（shell_minimized=1）");
		int const requestId = 601;
		std::string const result =
			sendCommand(requestId, agentCommandJson(requestId, "ui-screenshot", "{\"target\":\"window\"}"));
		if (JsonErrorCode(result) != "E_AGENT_MINIMIZED")
		{
			fail("E_AGENTCONTROL_MINIMIZED", "最小化时 ui-screenshot 应回 E_AGENT_MINIMIZED，实际：" + result);
		}
		if (JsonStringField(result, "path").size() != 0)
		{
			fail("E_AGENTCONTROL_MIN_NO_IMAGE", "最小化时不许回图（应答里出现了 path）：" + result);
		}
		CA_LOG("TestEditorAgentControl 最小化：ui-screenshot 回 E_AGENT_MINIMIZED（不是空图/旧图）");
		// SW_SHOWNOACTIVATE：还原但**不**置前（用例全程不做 SetForegroundWindow）。
		::ShowWindow(frameHost.hwnd, SW_SHOWNOACTIVATE);
		pumpUntil([&]() { return readInt("shell_minimized") == 0; }, 20000, "窗口还原（shell_minimized=0）");
		runFrames(5);
	}

	// ---- 9. 关停 ----
	client.Close();
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
	for (int index = 0; index < 10; ++index)
	{
		(void)host->Tick(0.016);
		runFrames(1);
	}
	CA_LOG("TestEditorAgentControl 全部断言通过：三命令 + 五红态（门控关 / wrong-src / no-inject / stale-query / 最小化）");
}

void TestCefWebPanel(TestContext& ctx)
{
	auto fail = [](char const* code, std::string const& detail) {
		std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", code, detail.c_str());
		CA_LOG("[TestCefWebPanel 失败] {}: {}", code, detail.c_str());
		throw std::runtime_error(code);
	};

	CefPanelEnvGuard envGuard;

	cs_script::IScriptHost* host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
	if (host == nullptr || !host->IsAvailable())
	{
		fail("E_CEFWEBPANEL_HOST", "IScriptHost 取不到或托管侧不可用");
	}
	if (ctx.pIMGUIContext == nullptr)
	{
		fail("E_CEFWEBPANEL_CONTEXT", "IMGUIContext 取不到");
	}

	std::filesystem::create_directories("test_output");
	char const* const readingsPath = "test_output/TestCefWebPanel_editor.txt";
	{
		std::error_code ignored;
		std::filesystem::remove(readingsPath, ignored);
	}
	// 端口 18492（避开 18390-18399、18490-18499 的既有占用）。
	int const port = 18492;
	std::filesystem::path const rootPath = std::filesystem::path(ctx.resourcePath).parent_path();
	std::wstring const testPage = (rootPath / "Test" / "CefOsrSpike" / "resources" / "test-page.html").wstring();
	std::string testPageUrl = "file:///";
	for (wchar_t character : testPage)
	{
		testPageUrl.push_back(character == L'\\' ? '/' : static_cast<char>(character));
	}
	std::string const assetsUrl = "http://localhost:" + std::to_string(port) + "/assets.html";
	std::string const gate = EnvTextA("CASCADED_CEF_GATE");
	// asset-browser-v2 3.1 的三条前端红态门控（PROTOCOL.md §5 握手字段 assetV2）：走资产页 URL 查询串，
	// 不是 CASCADED_CEF_GATE（那个是 CEF 面板本身的门控）。只认三个写死取值，其它值判红。
	std::string const assetGate = EnvTextA("CASCADED_CEF_ASSET_GATE");
	if (!assetGate.empty() && assetGate != "off-selection" && assetGate != "off-filter" &&
	    assetGate != "off-modules")
	{
		fail("E_CEFWEBPANEL_ASSET_GATE", "未知资产页门控 CASCADED_CEF_ASSET_GATE=" + assetGate +
			"（只认 off-selection / off-filter / off-modules）");
	}
	std::string const assetsPageUrl = assetsUrl + (assetGate.empty() ? "" : "?assetV2=" + assetGate);

	::SetEnvironmentVariableA("CASCADED_EDITOR", "1");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PORT", std::to_string(port).c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_READINGS_FILE", readingsPath);
	::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_SELFTEST", nullptr);
	::SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", "on");
	::SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_ROOT", rootPath.string().c_str());
	::SetEnvironmentVariableA("CASCADED_EDITOR_UI", "imgui");
	::SetEnvironmentVariableA("CASCADED_EDITOR_SHELL", nullptr);
	::SetEnvironmentVariableA("CASCADED_IMGUI_DOCKING_FRAME", "1");
	::SetEnvironmentVariableA("CASCADED_IMGUI_CJK_FONT", "1");
	::SetEnvironmentVariableA("CASCADED_CEF_CDP_PORT", "18395");
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE", nullptr);
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", nullptr);
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_WHEEL", nullptr);
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_URL", gate.empty() ? testPageUrl.c_str() : assetsUrl.c_str());
	::SetEnvironmentVariableA("CASCADED_CEF_GATE", gate.empty() ? nullptr : gate.c_str());

	EditorImGuiFrameHost frameHost;
	frameHost.ctx = &ctx;
	frameHost.host = host;
	frameHost.readings = readingsPath;
	frameHost.syntheticMouse = true;
	frameHost.allowCallback = true;
	std::string initError;
	if (!frameHost.Initialize(&initError))
	{
		fail("E_CEFWEBPANEL_INIT", initError);
	}
	// 3.3：D1a 页的条纹区在画布坐标 x=448..832、y=24..56；画布由页面 CSS 缩放到 CEF 视口，视图又
	// 跟随面板内容区，所以把测试窗放大到内容区足够大（每比特在纹理里约 8 个物理像素），解码有裕量。
	// 1800×700 只是测试夹具的窗口尺寸（内容区由 dock 比例与实测读数决定，不是产品规格）。
	frameHost.window->SetWindowSize(1800, 700);
	{
		int appliedWidth = 0;
		int appliedHeight = 0;
		frameHost.window->GetWindowSize(appliedWidth, appliedHeight);
		CA_LOG("TestCefWebPanel 3.3：测试窗 {}x{}（面板内容区随 dock 布局实测，内容区尺寸由读数判据核）",
		       appliedWidth, appliedHeight);
	}
	host->Tick(0.016);

	auto readText = [&readingsPath](char const* key) { return ReadProbeValueTail(readingsPath, key); };
	auto readError = [&readingsPath]() {
		std::string const text = ReadProbeValueTail(readingsPath, "cef_error");
		return text.empty() ? std::string("-") : text;
	};
	auto readInt = [&readingsPath](char const* key) -> long long {
		return std::strtoll(ReadProbeValueTail(readingsPath, key).c_str(), nullptr, 10);
	};
	auto runFrames = [&frameHost](int count) {
		for (int index = 0; index < count; ++index)
		{
			frameHost.RunFrame(ImageHandle());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	};
	auto waitFor = [&](std::function<bool()> const& predicate, int timeoutMs) -> bool {
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			if (predicate())
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrames(1);
		}
	};
	// 3.3 视图跟随判据（能失败）：CDP oracle 的 window.innerWidth/innerHeight 与 cef_view_rect 宽高
	// 逐值相等（容差 ≤1 物理像素）；当前视图与纹理也必须是内容区尺寸（纹理即内容区宽高比、显示 1:1）。
	auto parseCefSize = [](std::string const& text, int* width, int* height) {
		return std::sscanf(text.c_str(), "%dx%d", width, height) == 2;
	};
	auto cefViewMatchesContent = [&]() {
		CefPanelRect const rect = ParseCefRect(readText("cef_view_rect"));
		int pageWidth = 0;
		int pageHeight = 0;
		int viewWidth = 0;
		int viewHeight = 0;
		int textureWidth = 0;
		int textureHeight = 0;
		if (!rect.valid || !parseCefSize(readText("cef_page_size"), &pageWidth, &pageHeight) ||
		    !parseCefSize(readText("cef_view_size"), &viewWidth, &viewHeight) ||
		    !parseCefSize(readText("cef_texture"), &textureWidth, &textureHeight) || pageWidth <= 0 ||
		    pageHeight <= 0 || viewWidth <= 0 || viewHeight <= 0)
		{
			return false;
		}
		int const rectWidth = static_cast<int>(std::lround(rect.width));
		int const rectHeight = static_cast<int>(std::lround(rect.height));
		return std::abs(pageWidth - rectWidth) <= 1 && std::abs(pageHeight - rectHeight) <= 1 &&
		       std::abs(viewWidth - rectWidth) <= 1 && std::abs(viewHeight - rectHeight) <= 1 &&
		       std::abs(textureWidth - viewWidth) <= 1 && std::abs(textureHeight - viewHeight) <= 1;
	};
	auto waitForCefViewMatch = [&](int timeoutMs) {
		auto const startedAt = std::chrono::steady_clock::now();
		int consecutive = 0;
		while (true)
		{
			consecutive = cefViewMatchesContent() ? consecutive + 1 : 0;
			if (consecutive >= 3)
			{
				return true;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > static_cast<double>(timeoutMs))
			{
				return false;
			}
			runFrames(1);
		}
	};
	auto requireCefViewMatch = [&](char const* stage) {
		if (!waitForCefViewMatch(40000))
		{
			fail("E_CEFWEBPANEL_VIEW_MATCH",
				std::string(stage) + "：CEF 视图没有跟随面板内容区（cef_view_rect=" + readText("cef_view_rect") +
					"、cef_view_size=" + readText("cef_view_size") + "、cef_page_size=" + readText("cef_page_size") +
					"、cef_texture=" + readText("cef_texture") + "、resizes=" + readText("cef_view_resizes") +
					"、follow_off=" + readText("cef_view_follow_off") + "、oracle_error=" +
					readText("cef_oracle_error") + "）—— 判据要求页面视口/视图/内容区逐值相等（±1 物理像素）");
		}
		CA_LOG("TestCefWebPanel 3.3（{}）视图跟随：内容区 {}、CEF 视图 {}、页面 innerWidth×innerHeight {}、"
		       "纹理 {}、Resize 次数 {}（逐值相等，容差 ≤1 物理像素）",
		       stage, readText("cef_view_rect"), readText("cef_view_size"), readText("cef_page_size"),
		       readText("cef_texture"), readText("cef_view_resizes"));
	};

	// 等 C# 壳起帧宿主（与 TestEditorImGuiShell 同一条链）。
	if (!waitFor([&]() { return frameHost.callbackSet; }, 40000))
	{
		fail("E_CEFWEBPANEL_NO_UI", "40 秒内没有读到 shell_ui_handle（shell_error=" + readText("shell_error") +
			"、cef_error=" + readText("cef_error") + "）");
	}

	cef_webview::ICefPanel* panel =
		ctx.pModuleManager->GetInstance<cef_webview::ICefPanel>(CANAME("CefPanel"));
	if (panel == nullptr)
	{
		fail("E_CEFWEBPANEL_PANEL", "取不到 ICefPanel 实例 \"CefPanel\"（CefWebView 模块没登记？）");
	}
	// ---- 红态门控（三条各自判红；由调用方用环境变量逐一构造）----
	// 放在「等面板启动」之前：snapshot-fallback 不建面板、也不写错误码，只写 cef_fallback=1；
	// 先等 40 秒正常启动会把门控的 20 秒预算白吃掉（实测会误报"无信号"）。
	// 3.3 的 `no-view-follow` 是第四条（视图不跟随内容区）：面板正常建、正常出帧，只是不做 Resize，
	// 所以它不进这段"提前判红"，而是走正常路径由尺寸判据判红（E_CEFWEBPANEL_VIEW_MATCH）。
	if (gate == "no-view-follow")
	{
		CA_LOG("TestCefWebPanel 门控 no-view-follow：视图不跟随面板内容区（红态构造）—— 尺寸判据必须判红");
	}
	else if (!gate.empty())
	{
		// 门控的"有信号"= 有帧 / 有命名错误码 / 明确退回快照（snapshot-fallback 既不泵 CEF 也不报错，
		// 只有 cef_fallback=1 这一个信号；不认它就会误报"无信号"）。
		if (!waitFor([&]() {
			    return readInt("cef_frame_count") > 0 || readError() != "-" || readInt("cef_fallback") == 1;
		    }, 20000))
		{
			fail("E_CEFWEBPANEL_GATE_NO_SIGNAL",
				"门控 " + gate + " 下 20 秒内既没有帧、没有错误码、也没有 fallback 读数（frames=" +
					std::to_string(readInt("cef_frame_count")) + "、fallback=" +
					std::to_string(readInt("cef_fallback")) + "、cef_started=" +
					std::to_string(readInt("cef_started")) + "、cef_error=" + readError() + "）");
		}
		long long const frames = readInt("cef_frame_count");
		long long const fallback = readInt("cef_fallback");
		std::string const error = readError();
		if (gate == "no-cef-init")
		{
			if (frames == 0 && error.find("E_CEF_GATE_NO_INIT") != std::string::npos)
			{
				fail("E_CEF_GATE_NO_INIT_RED",
					"红态构造通过（面板显式错误态：" + error + "，帧数 " + std::to_string(frames) +
						"）—— 用例必须判红");
			}
			fail("E_CEF_GATE_NO_INIT_NOT_RED", "门控 no-cef-init 没有让面板进错误态（frames=" +
				std::to_string(frames) + "、cef_error=" + error + "）");
		}
		if (gate == "snapshot-fallback")
		{
			if (fallback == 1 && frames == 0)
			{
				fail("E_CEF_GATE_SNAPSHOT_RED",
					"红态构造通过（退回快照纹理：cef_fallback=1、帧数 0）—— 实时性断言必须判红");
			}
			fail("E_CEF_GATE_SNAPSHOT_NOT_RED", "门控 snapshot-fallback 没有退回快照（fallback=" +
				std::to_string(fallback) + "、frames=" + std::to_string(frames) + "）");
		}
		if (gate == "no-vulkan-ext")
		{
			if (frames == 0 && (error.find("E_CEF_NO_EXTERNAL_MEMORY") != std::string::npos ||
				readInt("cef_external_memory") == 0))
			{
				fail("E_CEF_GATE_NO_VULKAN_EXT_RED",
					"红态构造通过（缺扩展：cef_external_memory=0、cef_error=" + error + "、frames=0）—— "
					"用例必须判红");
			}
			fail("E_CEF_GATE_NO_VULKAN_EXT_NOT_RED", "门控 no-vulkan-ext 没有让面板进错误态（frames=" +
				std::to_string(frames) + "、cef_error=" + error + "、external_memory=" +
				std::to_string(readInt("cef_external_memory")) + "）");
		}
		fail("E_CEFWEBPANEL_GATE_UNKNOWN", "未知门控 CASCADED_CEF_GATE=" + gate +
			"（只认 no-cef-init / no-vulkan-ext / snapshot-fallback）");
	}

	// 面板创建是懒的（C# Start 里做）：等"有帧"或"有命名错误码"（绿态路径）。
	waitFor([&]() { return readInt("cef_started") == 1 || readError() != "-"; }, 40000);

	// ---- 1.1：宿主 exe 的 Optimus / PowerXpress 导出（驱动只读主模块导出表，design D1）----
	{
		HMODULE const self = ::GetModuleHandleW(nullptr);
		FARPROC const nv = ::GetProcAddress(self, "NvOptimusEnablement");
		FARPROC const amd = ::GetProcAddress(self, "AmdPowerXpressRequestHighPerformance");
		if (nv == nullptr || amd == nullptr)
		{
			fail("E_CEFWEBPANEL_OPTIMUS",
				"宿主 exe 缺少 NvOptimusEnablement / AmdPowerXpressRequestHighPerformance 数据导出"
				"（gpu_exports.def 没参与链接？）");
		}
		unsigned long const nvValue = *reinterpret_cast<unsigned long const*>(nv);
		unsigned long const amdValue = *reinterpret_cast<unsigned long const*>(amd);
		if (nvValue != 1 || amdValue != 1)
		{
			fail("E_CEFWEBPANEL_OPTIMUS_VALUE", "Optimus/PowerXpress 导出值不是 1（Nv=" +
				std::to_string(nvValue) + "、Amd=" + std::to_string(amdValue) + "）");
		}
		CA_LOG("TestCefWebPanel 1.1：宿主导出 NvOptimusEnablement=1、AmdPowerXpressRequestHighPerformance=1");
	}

	if (readError() != "-" || readInt("cef_started") != 1)
	{
		fail("E_CEFWEBPANEL_CREATE", "面板没有启动：cef_started=" + readText("cef_started") +
			"、cef_error=" + readError());
	}

	// ---- 1.1：版本 / 帧率锚 / 两侧适配器 id 相等 / 加速通路（CPU OnPaint 为 0）----
	if (panel->CefVersion() != "158.0.6")
	{
		fail("E_CEFWEBPANEL_VERSION", "CEF 版本读数为 \"" + std::string(panel->CefVersion().c_str()) +
			"\"，期望 158.0.6");
	}
	if (panel->WindowlessFrameRate() != 60)
	{
		fail("E_CEFWEBPANEL_FRAMERATE", "windowless_frame_rate=" + std::to_string(panel->WindowlessFrameRate()) +
			"，期望 60（CEF 默认 30，必须显式设）");
	}
	if (!panel->HasExternalMemorySupport())
	{
		fail("E_CEFWEBPANEL_EXTERNAL_MEMORY", "后端报告不支持外部内存导入（" + std::string(ctx.backendName.c_str()) + "）");
	}
	if (!waitFor([&]() { return panel->FrameCount() > 0; }, 30000))
	{
		fail("E_CEFWEBPANEL_NO_FRAME", "30 秒内没有收到任何加速帧（cef_error=" + readText("cef_error") + "）");
	}
	// 3.3：视图尺寸跟随面板内容区。判据读实际尺寸（不写死 1280×720）：内容区矩形、CEF 视图、
	// 纹理、CDP oracle 读的 window.innerWidth/innerHeight 四者逐值相等（容差 ≤1 物理像素）。
	// 红态门控 no-view-follow 下这里必须判红（视图停在首帧前的主窗尺寸）。
	requireCefViewMatch(gate.empty() ? "D1a 页" : "门控页");
	if (panel->TextureWidth() <= 0 || panel->TextureHeight() <= 0)
	{
		fail("E_CEFWEBPANEL_VIEW_SIZE", "纹理尺寸非法 " + std::to_string(panel->TextureWidth()) + "x" +
			std::to_string(panel->TextureHeight()) + "（CEF 视图 " + std::to_string(panel->ViewWidth()) + "x" +
			std::to_string(panel->ViewHeight()) + "）");
	}
	CA_LOG("TestCefWebPanel 1.1：CEF 版本 {}、windowless_frame_rate={}、纹理 {}x{}（视图 {}x{}）、"
	       "后端适配器 vendor=0x{:04X} device=0x{:04X}、CEF 纹理适配器 vendor=0x{:04X} device=0x{:04X}",
	       panel->CefVersion().c_str(), panel->WindowlessFrameRate(), panel->TextureWidth(), panel->TextureHeight(),
	       panel->ViewWidth(), panel->ViewHeight(), panel->AdapterVendorId(), panel->AdapterDeviceId(),
	       panel->TextureAdapterVendorId(), panel->TextureAdapterDeviceId());
	if (panel->AdapterVendorId() == 0 || panel->AdapterDeviceId() == 0 ||
	    panel->AdapterVendorId() != panel->TextureAdapterVendorId() ||
	    panel->AdapterDeviceId() != panel->TextureAdapterDeviceId())
	{
		fail("E_CEFWEBPANEL_ADAPTER_MISMATCH", "两侧适配器 id 不相等（后端 vendor=0x" +
			std::to_string(panel->AdapterVendorId()) + " device=0x" + std::to_string(panel->AdapterDeviceId()) +
			"；CEF 纹理 vendor=0x" + std::to_string(panel->TextureAdapterVendorId()) + " device=0x" +
			std::to_string(panel->TextureAdapterDeviceId()) + "）—— spec 场景要求相等");
	}

	// ---- 2.1/4.1 实时性：D1a 页条纹连续 120 个回调帧前进（像素读回，不靠 oracle）----
	{
		long long lastFrameCount = panel->FrameCount();
		int accepted = 0;
		int firstBarcode = -1;
		int lastBarcode = -1;
		int monotonicBreaks = 0;
		int duplicates = 0;
		auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
		while (accepted < 120)
		{
			if (std::chrono::steady_clock::now() > deadline)
			{
				fail("E_CEFWEBPANEL_REALTIME_TIMEOUT", "120 秒内只收齐 " + std::to_string(accepted) +
					" / 120 个可读回的帧");
			}
			runFrames(1);
			long long const current = panel->FrameCount();
			if (current <= lastFrameCount)
			{
				continue;
			}
			lastFrameCount = current;
			castl::shared_ptr<graphics_backend::GPUTexture> texture = panel->LatestTexture();
			if (texture == nullptr)
			{
				fail("E_CEFWEBPANEL_TEXTURE", "帧计数 " + std::to_string(current) + " 但 LatestTexture 为空");
			}
			bool ok = false;
			// 3.3：读回**实际纹理尺寸**（视图跟随内容区，不再是 1280×720）；条纹采样点按画布比例换算。
			int const textureWidth = panel->TextureWidth();
			int const textureHeight = panel->TextureHeight();
			if (textureWidth <= 0 || textureHeight <= 0)
			{
				fail("E_CEFWEBPANEL_TEXTURE", "纹理尺寸非法 " + std::to_string(textureWidth) + "x" +
					std::to_string(textureHeight) + "（CEF 视图 " + std::to_string(panel->ViewWidth()) + "x" +
					std::to_string(panel->ViewHeight()) + "）");
			}
			std::vector<uint8_t> const pixels =
				ReadbackRGBA(ctx, ImageHandle(texture), static_cast<uint32_t>(textureWidth),
				             static_cast<uint32_t>(textureHeight), &ok);
			if (!ok)
			{
				fail("E_CEFWEBPANEL_READBACK", "第 " + std::to_string(accepted) + " 个采样帧纹理读回失败（" +
					std::to_string(textureWidth) + "x" + std::to_string(textureHeight) + "）");
			}
			int const barcode = DecodeCefBarcode(pixels, static_cast<uint32_t>(textureWidth),
			                                     static_cast<uint32_t>(textureHeight));
			if (barcode < 0)
			{
				// 条纹采样点必须全部落在纹理内（画布铺满视口）；落在外面说明条纹区不可见，判红。
				fail("E_CEFWEBPANEL_BARCODE", "帧计数器条纹解码失败（纹理 " + std::to_string(textureWidth) + "x" +
					std::to_string(textureHeight) + "，条纹采样点越界或像素数不足）");
			}
			if (firstBarcode < 0)
			{
				firstBarcode = barcode;
			}
			else
			{
				if (barcode < lastBarcode)
				{
					++monotonicBreaks;
				}
				if (barcode == lastBarcode)
				{
					++duplicates;
				}
			}
			lastBarcode = barcode;
			++accepted;
		}
		CA_LOG("TestCefWebPanel 4.1 实时性：纹理 {}x{}（视图 {}x{}）120 个回调帧读回，帧计数器 {} → {}"
		       "（前进 {}，重复 {} 次、倒退 {} 次）",
		       panel->TextureWidth(), panel->TextureHeight(), panel->ViewWidth(), panel->ViewHeight(), firstBarcode,
		       lastBarcode, lastBarcode - firstBarcode, duplicates, monotonicBreaks);
		if (monotonicBreaks != 0)
		{
			fail("E_CEFWEBPANEL_REALTIME_MONOTONIC", "帧计数器条纹出现倒退 " + std::to_string(monotonicBreaks) +
				" 次（同一张静态图/旧帧缓存会这样）");
		}
		if (lastBarcode - firstBarcode < 100)
		{
			fail("E_CEFWEBPANEL_REALTIME_ADVANCE", "120 帧里帧计数器只前进 " + std::to_string(lastBarcode - firstBarcode) +
				"（< 100）—— 不是实时帧");
		}
	}

	// ---- 4.4 生命周期测量入口（spike 修订 19/20：预热基线 + CefShutdown 后取点）----
	// 模块导出：CefWebViewLifecycleSnapshot（句柄数 + CEF 直接子进程数）/ CefWebViewShutdownCef。
	using LifecycleSnapshotFn = int (*)(unsigned long*, int*);
	using ShutdownCefFn = int (*)();
	HMODULE const cefModuleHandle = ::GetModuleHandleW(L"CefWebView.dll");
	auto const lifecycleSnapshot = cefModuleHandle == nullptr
		? nullptr
		: reinterpret_cast<LifecycleSnapshotFn>(::GetProcAddress(cefModuleHandle, "CefWebViewLifecycleSnapshot"));
	auto const shutdownCef = cefModuleHandle == nullptr
		? nullptr
		: reinterpret_cast<ShutdownCefFn>(::GetProcAddress(cefModuleHandle, "CefWebViewShutdownCef"));
	if (lifecycleSnapshot == nullptr || shutdownCef == nullptr)
	{
		fail("E_CEFWEBPANEL_LIFECYCLE_EXPORT", "CefWebView.dll 缺少生命周期测量导出（CefWebViewLifecycleSnapshot / "
			"CefWebViewShutdownCef）—— 4.4 的 CefShutdown 后取点不可执行");
	}
	unsigned long baselineHandles = 0;
	int baselineChildren = -1;
	if (lifecycleSnapshot(&baselineHandles, &baselineChildren) == 0)
	{
		fail("E_CEFWEBPANEL_LIFECYCLE_BASELINE", "预热基线取点失败（GetProcessHandleCount 返回假）");
	}
	CA_LOG("TestCefWebPanel 4.4 预热基线：handles={}、CEF 子进程={}（120 帧实时性通过后取点）", baselineHandles,
	       baselineChildren);

	// ---- 3.2/4.1 内容：切到 assets.html，用 C# 迷你 CDP oracle 读 DOM 真值 ----
	::SetEnvironmentVariableA("CASCADED_CEF_PANEL_URL", assetsPageUrl.c_str());
	if (!waitFor([&]() {
		    std::string const files = readText("cef_tree_files");
		    return !files.empty() && files != "-" && files != "0";
	    }, 40000))
	{
		fail("E_CEFWEBPANEL_CONTENT", "40 秒内 oracle 没读到资产（cef_tree_files=" +
			readText("cef_tree_files") + "、cef_oracle_error=" + readText("cef_oracle_error") + "）");
	}

	// ---- asset-browser-v2 3.1：每库模块数（后端读数 asset_modules_* vs DOM 库目录子行数）----
	HostProbeReadings moduleReadings;
	if (!ReadEditorReadings(readingsPath, &moduleReadings))
	{
		fail("E_CEFWEBPANEL_MODULE_READING", "读数文件里没有编辑器读数行（asset_modules_* 取不到）");
	}
	std::string const vulkanModules = moduleReadings.Get("asset_modules_vulkan");
	std::string const d3d12Modules = moduleReadings.Get("asset_modules_d3d12");
	auto const counts = ReadPublishedAssetCounts(readingsPath);
	if (vulkanModules != "15" || d3d12Modules != "15")
		fail("E_CEFWEBPANEL_MODULE_READING", "Expected 15 repository shader modules per library: " +
			vulkanModules + "/" + d3d12Modules);
	auto moduleSubRows = [](std::string const& text, char const* library) -> long long {
		std::string const needle = std::string(library) + "=";
		std::size_t const at = text.find(needle);
		if (at == std::string::npos)
		{
			return -1;
		}
		std::size_t const begin = at + needle.size();
		std::size_t const end = text.find('|', begin);
		return std::strtoll(text.substr(begin, end == std::string::npos ? std::string::npos : end - begin).c_str(),
			nullptr, 10);
	};
	long long const vulkanRows = moduleSubRows(readText("cef_tree_module_counts"), "VulkanShaderLibrary.shLib");
	long long const d3d12Rows = moduleSubRows(readText("cef_tree_module_counts"), "D3D12ShaderLibrary.shLib");
	if (vulkanRows != 15 || d3d12Rows != 15)
	{
		fail("E_CEFWEBPANEL_MODULE_ROWS",
			"库目录子行数 " + std::to_string(vulkanRows) + "/" + std::to_string(d3d12Rows) +
			" ≠ 读数 15/15（cef_tree_module_counts=" + readText("cef_tree_module_counts") +
			"；门控 off-modules 下这里必须判红）");
	}
	CA_LOG("TestCefWebPanel 3.1 模块：asset_modules_vulkan={}、asset_modules_d3d12={}、DOM 库子行={}（逐值相等）",
		vulkanModules, d3d12Modules, readText("cef_tree_module_counts"));

	if (!waitFor([&]() { return readText("cef_tree_files") == counts.total; }, 40000))
	{
		fail("E_CEFWEBPANEL_CONTENT", "oracle 条目数 " + readText("cef_tree_files") +
			" 与 list-assets 不一致（cef_oracle_error=" + readText("cef_oracle_error") + "）");
	}
	{
		std::string const top = readText("cef_tree_top");
		for (char const* name : { "Game", "Images", "Models", "Shaders" })
		{
			if (top.find(name) == std::string::npos)
			{
				fail("E_CEFWEBPANEL_CONTENT_TOP", "顶层目录读数缺 " + std::string(name) + "（cef_tree_top=" + top + "）");
			}
		}
		if (readText("cef_tree_present") != "1")
		{
			fail("E_CEFWEBPANEL_CONTENT_TREE", "资产树没有显示（cef_tree_present=" + readText("cef_tree_present") + "）");
		}
		if (readText("cef_tree_summary") != counts.Summary())
		{
			fail("E_CEFWEBPANEL_CONTENT_SUMMARY",
				"计数文本 \"" + readText("cef_tree_summary") + "\"，期望「" + counts.Summary() + "」");
		}
		CA_LOG("TestCefWebPanel 4.1 内容：oracle 条目数={}、顶层目录=[{}]、open=[{}]、计数={}（CDP 客户端）",
		       readText("cef_tree_files"), top, readText("cef_tree_open"), readText("cef_tree_summary"));
	}

	// ---- asset-browser-v2 3.1：测试侧独立数据源（list-assets 原始条目；期望值不读前端自报）----
	WsClient testClient;
	std::string wsError;
	if (!testClient.Connect(port, wsError))
	{
		fail("E_CEFWEBPANEL_WS", wsError);
	}
	std::string sendError;
	{
		if (!testClient.SendText("{\"type\":\"hello\",\"protocolVersion\":1}", sendError))
		{
			fail("E_CEFWEBPANEL_WS", sendError);
		}
		bool welcomed = false;
		auto const welcomeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while (std::chrono::steady_clock::now() < welcomeDeadline)
		{
			std::string message;
			std::string receiveError;
			if (testClient.ReceiveText(message, 100, receiveError))
			{
				if (message.find("\"type\":\"welcome\"") != std::string::npos)
				{
					welcomed = true;
					break;
				}
				continue;
			}
			if (receiveError.find("超时") == std::string::npos)
			{
				fail("E_CEFWEBPANEL_WS", "握手期间连接被关闭：" + receiveError);
			}
			host->Tick(0.016);
			ctx.pWindowSystem->UpdateSystem();
		}
		if (!welcomed)
		{
			fail("E_CEFWEBPANEL_WS", "5 秒内没有收到 welcome");
		}
	}
	std::vector<std::string> testEvents;
	std::string listResult;
	if (!testClient.SendText("{\"type\":\"command\",\"requestId\":701,\"command\":\"list-assets\"}", sendError))
	{
		fail("E_CEFWEBPANEL_WS", sendError);
	}
	if (!PumpUntilResult(host, ctx, testClient, 701, listResult, testEvents, 10000))
	{
		fail("E_CEFWEBPANEL_WS", "测试侧 list-assets 10 秒内没有 result");
	}
	std::vector<std::string> const entries = JsonAssetObjects(listResult);
	if (std::to_string(entries.size()) != counts.total)
	{
		fail("E_CEFWEBPANEL_WS", "测试侧独立清点条目数 " + std::to_string(entries.size()) + " 与 list-assets 不一致：" + listResult);
	}

	// ---- asset-browser-v2 3.1：CEF 原生单击第一个可见文件行 → 选中 + 详情区 ----
	auto clickPagePoint = [&](float pageX, float pageY) {
		CefPanelRect const view = ParseCefRect(readText("cef_view_rect"));
		int pageWidth = 0;
		int pageHeight = 0;
		if (!view.valid || !parseCefSize(readText("cef_page_size"), &pageWidth, &pageHeight) || pageWidth <= 0 ||
		    pageHeight <= 0)
		{
			fail("E_CEFWEBPANEL_SELECT_COORDS",
				"点击坐标前提不成立（cef_view_rect=" + readText("cef_view_rect") + "、cef_page_size=" +
					readText("cef_page_size") + "）");
		}
		float const x = view.x + pageX * view.width / static_cast<float>(pageWidth);
		float const y = view.y + pageY * view.height / static_cast<float>(pageHeight);
		std::string const mouse = std::to_string(static_cast<int>(std::lround(x))) + "," +
		                          std::to_string(static_cast<int>(std::lround(y)));
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE", mouse.c_str());
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", "1");
		runFrames(2);
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", "0");
		runFrames(2);
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE", nullptr);
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", nullptr);
	};
	if (!waitFor([&]() {
		    std::string const first = readText("cef_tree_first_file");
		    return !first.empty() && first != "-";
	    }, 20000))
	{
		fail("E_CEFWEBPANEL_SELECT", "20 秒内 oracle 没有给出第一个可见文件行（cef_tree_first_file=" +
			readText("cef_tree_first_file") + "）");
	}
	std::string const firstFileText = readText("cef_tree_first_file");
	std::size_t const firstFileEq = firstFileText.rfind('=');
	if (firstFileText.empty() || firstFileText == "-" || firstFileEq == std::string::npos)
	{
		fail("E_CEFWEBPANEL_SELECT", "oracle 没给出第一个可见文件行（cef_tree_first_file=" + firstFileText + "）");
	}
	std::string const firstFilePath = firstFileText.substr(0, firstFileEq);
	CefPanelRect const firstFileRect = ParseCefRect(firstFileText.substr(firstFileEq + 1));
	if (!firstFileRect.valid)
	{
		fail("E_CEFWEBPANEL_SELECT", "第一个可见文件行矩形无法解析：" + firstFileText);
	}
	clickPagePoint(firstFileRect.x + firstFileRect.width * 0.5f, firstFileRect.y + firstFileRect.height * 0.5f);
	if (!waitFor([&]() { return readText("cef_tree_selected") == firstFilePath; }, 20000))
	{
		fail("E_CEFWEBPANEL_SELECT", "单击后选中行不是 " + firstFilePath + "（cef_tree_selected=" +
			readText("cef_tree_selected") + "；门控 off-selection 下这里必须判红）");
	}
	if (!waitFor([&]() {
		    std::string const detailText = readText("cef_tree_details_text");
		    return readText("cef_tree_details_path") == firstFilePath && detailText.find("路径") != std::string::npos &&
		           detailText.find(firstFilePath) != std::string::npos;
	    }, 20000))
	{
		fail("E_CEFWEBPANEL_DETAILS", "详情区没有显示 " + firstFilePath + " 的详情（data-path=" +
			readText("cef_tree_details_path") + "、文本=" + readText("cef_tree_details_text") + "）");
	}
	// 详情区文本与后端读数一致：同一 path + kind 再发一次 asset-details，拿后端字段逐项对照 DOM。
	{
		std::string firstFileKind;
		std::string entry;
		if (!FindAssetObject(entries, firstFilePath, entry) || !JsonFieldOf(entry, "kind", firstFileKind))
		{
			fail("E_CEFWEBPANEL_DETAILS", "测试侧 list-assets 里找不到 " + firstFilePath);
		}
		std::string const detailsRequest = "{\"type\":\"command\",\"requestId\":702,\"command\":\"asset-details\"," +
		                                   std::string("\"args\":{\"path\":\"") + firstFilePath + "\",\"kind\":\"" +
		                                   firstFileKind + "\"}}";
		if (!testClient.SendText(detailsRequest, sendError))
		{
			fail("E_CEFWEBPANEL_DETAILS", sendError);
		}
		std::string detailsResult;
		std::vector<std::string> detailsEvents;
		if (!PumpUntilResult(host, ctx, testClient, 702, detailsResult, detailsEvents, 10000))
		{
			fail("E_CEFWEBPANEL_DETAILS", "asset-details（requestId=702）10 秒内没有 result");
		}
		if (detailsResult.find("\"ok\":true") == std::string::npos)
		{
			fail("E_CEFWEBPANEL_DETAILS", "asset-details 不是 ok：" + detailsResult);
		}
		std::string fieldValue;
		if (!JsonFieldOf(detailsResult, "path", fieldValue) || fieldValue != firstFilePath ||
		    !JsonFieldOf(detailsResult, "kind", fieldValue) || fieldValue != firstFileKind)
		{
			fail("E_CEFWEBPANEL_DETAILS", "详情回填的 path/kind 与请求不一致：" + detailsResult);
		}
		std::string const detailText = readText("cef_tree_details_text");
		if (firstFileKind == "shader-module")
		{
			if (!JsonFieldOf(detailsResult, "library", fieldValue) || fieldValue.empty() ||
			    !JsonFieldOf(detailsResult, "sourcePath", fieldValue) || fieldValue.empty() ||
			    !JsonFieldOf(detailsResult, "sourceExists", fieldValue))
			{
				fail("E_CEFWEBPANEL_DETAILS", "模块详情缺 library/sourcePath/sourceExists：" + detailsResult);
			}
		}
		else
		{
			std::string sizeText;
			if (!JsonFieldOf(detailsResult, "sizeBytes", sizeText) || sizeText.empty())
			{
				fail("E_CEFWEBPANEL_DETAILS", "文件详情缺 sizeBytes：" + detailsResult);
			}
			if (!JsonFieldOf(detailsResult, "modifiedUtc", fieldValue) || fieldValue.empty())
			{
				fail("E_CEFWEBPANEL_DETAILS", "文件详情缺 modifiedUtc：" + detailsResult);
			}
			if (detailText.find(sizeText) == std::string::npos)
			{
				fail("E_CEFWEBPANEL_DETAILS", "详情区文本没有后端 sizeBytes=" + sizeText + "：" + detailText);
			}
		}
		// 非法/不存在路径：显式 E_ASSET_DETAILS（不返回 exists:false 冒充）。
		std::string const badRequest =
			"{\"type\":\"command\",\"requestId\":703,\"command\":\"asset-details\",\"args\":{\"path\":\"NoSuch/"
			"DoesNotExist.txt\",\"kind\":\"file\"}}";
		if (!testClient.SendText(badRequest, sendError))
		{
			fail("E_CEFWEBPANEL_DETAILS", sendError);
		}
		std::string badResult;
		std::vector<std::string> badEvents;
		if (!PumpUntilResult(host, ctx, testClient, 703, badResult, badEvents, 10000))
		{
			fail("E_CEFWEBPANEL_DETAILS", "非法路径的 asset-details 10 秒内没有 result");
		}
		std::string errorCode;
		if (badResult.find("\"ok\":true") != std::string::npos || !JsonFieldOf(badResult, "code", errorCode) ||
		    errorCode != "E_ASSET_DETAILS")
		{
			fail("E_CEFWEBPANEL_DETAILS", "不存在路径没有回 E_ASSET_DETAILS：" + badResult);
		}
		CA_LOG("TestCefWebPanel 3.1 选中+详情：选中 {}（kind={}）、详情区 data-path 与后端读数一致、"
		       "不存在路径回 E_ASSET_DETAILS", firstFilePath, firstFileKind);
	}

	// ---- asset-browser-v2 3.1：过滤（期望命中数由测试侧从 list-assets 独立计算，不读前端计数当期望）----
	long long expectedHits = 0;
	for (std::string const& entry : entries)
	{
		std::string path;
		JsonFieldOf(entry, "path", path);
		std::string lower = path;
		for (char& ch : lower)
		{
			if (ch >= 'A' && ch <= 'Z')
			{
				ch = static_cast<char>(ch - 'A' + 'a');
			}
		}
		if (lower.find("slang") != std::string::npos)
		{
			++expectedHits;
		}
	}
	// 期望值自证非空且不是全集（否则「收窄」判据退化）。
	if (expectedHits <= 0 || expectedHits >= static_cast<long long>(entries.size()))
	{
		fail("E_CEFWEBPANEL_FILTER", "测试侧独立计算的命中数不合理：" + std::to_string(expectedHits) + " / " +
			std::to_string(entries.size()));
	}
	auto evalPage = [&](std::string const& script, std::string* result) -> bool {
		long long const seqBefore = readInt("cef_eval_seq");
		if (!::SetEnvironmentVariableA("CASCADED_CEF_PANEL_EVAL", script.c_str()))
		{
			return false;
		}
		if (!waitFor([&]() { return readInt("cef_eval_seq") > seqBefore; }, 20000))
		{
			::SetEnvironmentVariableA("CASCADED_CEF_PANEL_EVAL", nullptr);
			return false;
		}
		*result = readText("cef_eval_result");
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_EVAL", nullptr);
		return true;
	};
	// 读编辑器读数行里的某个整数 token（行中间的值，ReadProbeValueTail 只认行首 key，不能用它）：
	// 取尾部 128KB、找最后一条 `[编辑器 读数]` 行再按空格切 token。
	auto editorReadoutLong = [&](char const* key) -> long long {
		std::ifstream in(readingsPath, std::ios::in | std::ios::binary);
		if (!in)
		{
			return -1;
		}
		in.seekg(0, std::ios::end);
		std::streamoff const size = in.tellg();
		if (size <= 0)
		{
			return -1;
		}
		constexpr std::streamoff kTailBytes = 128 * 1024;
		std::streamoff const start = size > kTailBytes ? size - kTailBytes : 0;
		in.seekg(start, std::ios::beg);
		std::string text;
		text.resize(static_cast<std::size_t>(size - start));
		in.read(text.data(), static_cast<std::streamsize>(text.size()));
		std::size_t const marker = text.rfind("[编辑器 读数]");
		if (marker == std::string::npos)
		{
			return -1;
		}
		std::size_t const lineEnd = text.find('\n', marker);
		std::string const line =
			text.substr(marker, lineEnd == std::string::npos ? std::string::npos : lineEnd - marker);
		std::string const needle = std::string(" ") + key + "=";
		std::size_t const at = line.find(needle);
		if (at == std::string::npos)
		{
			return -1;
		}
		return std::strtoll(line.c_str() + at + needle.size(), nullptr, 10);
	};
	std::string evalResult;
	if (!evalPage("(function(){var e=document.getElementById('asset-filter');if(!e){return 'no-filter';}"
	              "e.value='slang';e.dispatchEvent(new Event('input',{bubbles:true}));return 'ok';})()",
	              &evalResult) ||
	    evalResult != "ok")
	{
		fail("E_CEFWEBPANEL_FILTER", "过滤输入注入失败（eval_result=" + evalResult + "）");
	}
	std::string const expectedCountText = "命中 " + std::to_string(expectedHits) + " / " + counts.Summary();
	if (!waitFor([&]() {
		    return readText("cef_tree_filter") == "slang" &&
		           readText("cef_tree_visible") == std::to_string(expectedHits) &&
		           readText("cef_tree_summary") == expectedCountText;
	    }, 20000))
	{
		fail("E_CEFWEBPANEL_FILTER", "过滤 'slang' 后可见行/计数不是独立计算值 " + std::to_string(expectedHits) +
			"（可见=" + readText("cef_tree_visible") + "、计数=" + readText("cef_tree_summary") +
			"、输入=" + readText("cef_tree_filter") + "；门控 off-filter 下这里必须判红）");
	}
	if (!evalPage("(function(){var e=document.getElementById('asset-filter');e.value='zzz-no-such-path';"
	              "e.dispatchEvent(new Event('input',{bubbles:true}));return 'ok';})()",
	              &evalResult) ||
	    evalResult != "ok")
	{
		fail("E_CEFWEBPANEL_FILTER", "无命中串注入失败（eval_result=" + evalResult + "）");
	}
	if (!waitFor([&]() {
		    return readText("cef_tree_summary") == "无命中" && readText("cef_tree_visible") == "0";
	    }, 20000))
	{
		fail("E_CEFWEBPANEL_FILTER_NOHIT", "不存在串没有显示「无命中」/可见 0（计数=" +
			readText("cef_tree_summary") + "、可见=" + readText("cef_tree_visible") + "）");
	}
	if (!evalPage("(function(){var e=document.getElementById('asset-filter');e.value='';"
	              "e.dispatchEvent(new Event('input',{bubbles:true}));return 'ok';})()",
	              &evalResult) ||
	    evalResult != "ok")
	{
		fail("E_CEFWEBPANEL_FILTER", "清空过滤注入失败（eval_result=" + evalResult + "）");
	}
	// 清空后：可见回到基线 35（库目录默认折叠，34 个模块行不计可见），计数回「共 69 条」。
	if (!waitFor([&]() {
		    return readText("cef_tree_visible") == counts.visible && readText("cef_tree_summary") == counts.Summary() &&
		           readText("cef_tree_filter").empty();
	    }, 20000))
	{
		fail("E_CEFWEBPANEL_FILTER", "清空过滤后没有还原（可见=" + readText("cef_tree_visible") + "、计数=" +
			readText("cef_tree_summary") + "、输入=" + readText("cef_tree_filter") + "）");
	}
	// 过滤中刷新：重放过滤串并重算计数（用编辑器读数 cmdRequest 增长证明这次重拉真的执行了）。
	{
		if (!evalPage("(function(){var e=document.getElementById('asset-filter');e.value='slang';"
		              "e.dispatchEvent(new Event('input',{bubbles:true}));return 'ok';})()",
		              &evalResult) ||
		    evalResult != "ok" ||
		    !waitFor([&]() { return readText("cef_tree_visible") == std::to_string(expectedHits); }, 20000))
		{
			fail("E_CEFWEBPANEL_FILTER", "刷新前重新过滤失败（可见=" + readText("cef_tree_visible") + "）");
		}
		long long const commandBefore = editorReadoutLong("cmds");
		if (!evalPage("(function(){var b=document.getElementById('refresh-assets');if(!b){return 'no-refresh';}"
		              "b.click();return 'ok';})()",
		              &evalResult) ||
		    evalResult != "ok")
		{
			fail("E_CEFWEBPANEL_FILTER", "刷新按钮点击注入失败（eval_result=" + evalResult + "）");
		}
		if (!waitFor([&]() { return editorReadoutLong("cmds") > commandBefore; }, 10000))
		{
			fail("E_CEFWEBPANEL_FILTER", "刷新没有让编辑器执行 list-assets（cmds " +
				std::to_string(commandBefore) + " → " + std::to_string(editorReadoutLong("cmds")) + "）");
		}
		if (!waitFor([&]() {
			    return readText("cef_tree_filter") == "slang" &&
			           readText("cef_tree_visible") == std::to_string(expectedHits) &&
			           readText("cef_tree_summary") == expectedCountText;
		    }, 20000))
		{
			fail("E_CEFWEBPANEL_FILTER_REPLAY", "刷新后过滤串没有重放（可见=" + readText("cef_tree_visible") +
				"、计数=" + readText("cef_tree_summary") + "、输入=" + readText("cef_tree_filter") + "）");
		}
		// 收尾：清空过滤，后续 Shaders 折叠判据在完整树上执行。
		if (!evalPage("(function(){var e=document.getElementById('asset-filter');e.value='';"
		              "e.dispatchEvent(new Event('input',{bubbles:true}));return 'ok';})()",
		              &evalResult) ||
		    !waitFor([&]() { return readText("cef_tree_visible") == counts.visible; }, 20000))
		{
			fail("E_CEFWEBPANEL_FILTER", "过滤收尾清空失败（可见=" + readText("cef_tree_visible") + "）");
		}
		CA_LOG("TestCefWebPanel 3.1 过滤：串 'slang' 命中 {}（测试侧独立计算）、无命中串显示「无命中」、"
		       "清空还原 30 可见；刷新后重放过滤串（编辑器读数 cmds 累计条数增长证明重拉执行）", expectedHits);
	}

	// ---- asset-browser-v2 3.1：过期丢弃（单次 Runtime.evaluate 同步点两条目 + MutationObserver 记录序列）----
	{
		// 先把选中挪到第三个可见文件行：否则下面双点第一行时前端把「同一条目」当重复点击、不发第二个请求，
		// 过期丢弃就没有两笔在途响应可判（构造失效会假绿）。
		std::string preselectPath;
		if (!evalPage("(function(){function vis(el){var n=el.parentElement;"
		              "while(n&&n.id!=='asset-tree'){if(n.tagName==='DETAILS'&&!n.open){return false;}"
		              "n=n.parentElement;}return true;}"
		              "var n=document.querySelectorAll('#asset-tree .tree-file');var f=[];"
		              "for(var i=0;i<n.length;i++){if(vis(n[i])){f.push(n[i]);}if(f.length===3){break;}}"
		              "if(f.length<3){return 'few';}f[2].dispatchEvent(new MouseEvent('click',{bubbles:true}));"
		              "return f[2].getAttribute('data-path');})()",
		              &preselectPath) ||
		    preselectPath == "few" || preselectPath.empty())
		{
			fail("E_CEFWEBPANEL_STALE", "预选第三个可见文件行失败（eval_result=" + preselectPath + "）");
		}
		if (!waitFor([&]() {
			    return readText("cef_tree_selected") == preselectPath &&
			           readText("cef_tree_details_path") == preselectPath;
		    }, 20000))
		{
			fail("E_CEFWEBPANEL_STALE", "预选行详情没有先落地（选中=" + readText("cef_tree_selected") + "、详情=" +
				readText("cef_tree_details_path") + "）");
		}
		std::string clickResult;
		std::string const clickScript =
			"(function(){window.__detailHistory=[];var d=document.getElementById('asset-details');"
			"if(d){var o=new MutationObserver(function(){if(d.getAttribute('data-state')==='ready'){"
			"var t=d.querySelector('dl dd')?.textContent||'';var h=window.__detailHistory;"
			"if(h.length===0||h[h.length-1]!==t){h.push(t);}}});"
			"o.observe(d,{childList:true,characterData:true,subtree:true});}"
			// 可见 = 祖先 details 全开（折叠的 details 内容在 Chrome 里仍有布局矩形，不能只看矩形）。
			"function vis(el){var n=el.parentElement;while(n&&n.id!=='asset-tree'){"
			"if(n.tagName==='DETAILS'&&!n.open){return false;}n=n.parentElement;}return true;}"
			"var f=[];var n=document.querySelectorAll('#asset-tree .tree-file');"
			"for(var i=0;i<n.length;i++){if(vis(n[i])){f.push(n[i]);}if(f.length===2){break;}}"
			"if(f.length<2){return JSON.stringify({error:'need-two-visible-rows',found:f.length});}"
			"var a=f[0].getAttribute('data-path');var b=f[1].getAttribute('data-path');"
			"f[0].dispatchEvent(new MouseEvent('click',{bubbles:true}));"
			"f[1].dispatchEvent(new MouseEvent('click',{bubbles:true}));"
			"return JSON.stringify({a:a,b:b});})()";
		if (!evalPage(clickScript, &clickResult))
		{
			fail("E_CEFWEBPANEL_STALE", "双击构造求值失败");
		}
		std::string pathA;
		std::string pathB;
		if (!JsonFieldOf(clickResult, "a", pathA) || !JsonFieldOf(clickResult, "b", pathB) || pathA == pathB)
		{
			fail("E_CEFWEBPANEL_STALE", "双击构造没有拿到两个不同条目：" + clickResult);
		}
		// MutationObserver 是异步批处理：再泵 2 秒帧让两笔详情响应与 DOM 变更全部落地。
		auto const staleDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
		while (std::chrono::steady_clock::now() < staleDeadline)
		{
			runFrames(1);
		}
		std::string history;
		if (!evalPage("(function(){var h=window.__detailHistory||[];"
		              "return JSON.stringify({n:h.length,h:h.length?h[0]:''});})()",
		              &history))
		{
			fail("E_CEFWEBPANEL_STALE", "读取 __detailHistory 失败");
		}
		std::string historyCount;
		std::string historyFirst;
		if (!JsonFieldOf(history, "n", historyCount) || !JsonFieldOf(history, "h", historyFirst))
		{
			fail("E_CEFWEBPANEL_STALE", "详情文本序列读数不完整：" + history);
		}
		// 正确实现只渲染第二条（第一条的响应在到达时已过期 ⇒ 丢弃）：序列长度必须是 1，内容含第二条 path。
		// 未按 path/requestId 对账的实现会把第一条也渲染出来 ⇒ 长度 2 ⇒ 判红。
		if (historyCount != "1" || historyFirst != pathB)
		{
			fail("E_CEFWEBPANEL_STALE", "详情响应过期没有丢弃（序列长度=" + historyCount + "、首条=" +
				historyFirst + "；点 A=" + pathA + " → B=" + pathB + "）");
		}
		CA_LOG("TestCefWebPanel 3.1 过期丢弃：同步点 A={} → B={}，MutationObserver 记录序列长度={}（只渲染 B）",
		       pathA, pathB, historyCount);
	}
	testClient.Close();
	// 3.3：真实 assets.html 上再核一次视图跟随（判据同上：页面视口/视图/内容区逐值相等 ±1）。
	requireCefViewMatch("assets.html");

	// ---- 3.2/4.1 输入：headless 直调 CEF 原生 SendMouse*（主视口相对坐标 → 视图坐标）----
	{
		std::string shadersRectText;
		if (!evalPage(kRevealShadersRow, &shadersRectText))
			fail("E_CEFWEBPANEL_INPUT_RECT", "Shaders row could not be revealed");
		CefPanelRect const shadersRect = ParseCefRect(shadersRectText);
		CefPanelRect const viewRect = ParseCefRect(readText("cef_view_rect"));
		if (!shadersRect.valid || !viewRect.valid || viewRect.width <= 0.0f || viewRect.height <= 0.0f)
		{
			fail("E_CEFWEBPANEL_INPUT_COORDS", "坐标前提不成立（Shaders rect=" + shadersRectText +
				"、view rect=" + readText("cef_view_rect") + "）");
		}
		// 坐标换算（3.3）：页面坐标 → 主视口相对 = 内容区原点 + 页面坐标 × 内容区宽高 / 页面视口宽高。
		// 页面视口 = CDP oracle 读的 window.innerWidth/innerHeight（= 当前 CEF 视图尺寸），不写死 1280×720。
		int pageWidth = 0;
		int pageHeight = 0;
		if (!parseCefSize(readText("cef_page_size"), &pageWidth, &pageHeight) || pageWidth <= 0 || pageHeight <= 0)
		{
			fail("E_CEFWEBPANEL_PAGE_SIZE", "oracle 没有给出页面视口尺寸（cef_page_size=" +
				readText("cef_page_size") + "、oracle_error=" + readText("cef_oracle_error") + "）");
		}
		float const pageToViewX = viewRect.width / static_cast<float>(pageWidth);
		float const pageToViewY = viewRect.height / static_cast<float>(pageHeight);
		float const clickX = viewRect.x + (shadersRect.x + shadersRect.width * 0.5f) * pageToViewX;
		float const clickY = viewRect.y + (shadersRect.y + shadersRect.height * 0.5f) * pageToViewY;
		std::string const openBefore = readText("cef_tree_open");
		CA_LOG("TestCefWebPanel 4.1 输入：Shaders 页面坐标 ({:.1f},{:.1f} {:.1f}x{:.1f})、页面视口 {}x{}、"
		       "面板内容区 {}、点击主视口坐标 ({:.1f},{:.1f})；open 前=[{}]",
		       shadersRect.x, shadersRect.y, shadersRect.width, shadersRect.height, pageWidth, pageHeight,
		       readText("cef_view_rect"), clickX, clickY, openBefore);

		std::string const mouse = std::to_string(static_cast<int>(std::lround(clickX))) + "," +
		                          std::to_string(static_cast<int>(std::lround(clickY)));
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE", mouse.c_str());
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", "1");
		runFrames(2);
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", "0");
		runFrames(2);
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE", nullptr);
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_BUTTON", nullptr);

		if (!waitFor([&]() { return readInt("cef_input_reflect_frame") > 0; }, 20000))
		{
			fail("E_CEFWEBPANEL_INPUT_NO_REFLECT", "点击后 20 秒内 oracle 没看到 details.open 变化（输入帧=" +
				readText("cef_input_inject_frame") + "、forward_inject=" + readText("cef_forward_inject") +
				"、open=" + readText("cef_tree_open") + "、timeout=" + readText("cef_input_timeout") + "）");
		}
		long long const inject = readInt("cef_input_inject_frame");
		long long const reflect = readInt("cef_input_reflect_frame");
		long long const delta = readInt("cef_input_frame_delta");
		std::string const openAfter = readText("cef_tree_open");
		if (delta < 0 || delta > 2)
		{
			fail("E_CEFWEBPANEL_INPUT_DELTA", "输入帧号差 " + std::to_string(delta) + "（注入 " +
				std::to_string(inject) + " → 反映 " + std::to_string(reflect) + "），容差 ≤2 个回调帧");
		}
		if (openAfter.find("Shaders=0") == std::string::npos && openBefore.find("Shaders=1") == std::string::npos)
		{
			fail("E_CEFWEBPANEL_INPUT_OPEN", "点击后 details.open 读数没有出现 Shaders=0（前=[" + openBefore +
				"]、后=[" + openAfter + "]）");
		}
		CA_LOG("TestCefWebPanel 4.1 输入：CEF 原生点击生效（open 前=[{}] 后=[{}]；输入帧 {} → 反映帧 {}，差 {}）",
		       openBefore, openAfter, inject, reflect, delta);

		// 滚轮：真实滚轮回调 → CEF 原生 SendMouseWheelEvent（读数 cef_forward_wheel 增长）。
		long long const wheelBefore = readInt("cef_forward_wheel");
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE", mouse.c_str());
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_WHEEL", "120");
		runFrames(3);
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE_WHEEL", nullptr);
		::SetEnvironmentVariableA("CASCADED_CEF_PANEL_MOUSE", nullptr);
		long long const wheelAfter = readInt("cef_forward_wheel");
		if (wheelAfter <= wheelBefore)
		{
			fail("E_CEFWEBPANEL_INPUT_WHEEL", "滚轮没有经 CEF 原生接口转发（cef_forward_wheel " +
				std::to_string(wheelBefore) + " → " + std::to_string(wheelAfter) + "）");
		}
		CA_LOG("TestCefWebPanel 4.1 输入：滚轮转发计数 {} → {}", wheelBefore, wheelAfter);
	}

	// ---- 4.1 性能：回调内「打开+拷贝+等完成」p95 ≤ 16.667ms ----
	{
		uint64_t const p95 = static_cast<uint64_t>(panel->CallbackP95Microseconds());
		CA_LOG("TestCefWebPanel 4.1 性能：回调内 p95={} us（界限 16667 us；回调数 {}、失败帧 {}、CPU OnPaint {}）",
		       p95, panel->CallbackCount(), panel->CallbackCount() - panel->FrameCount(), panel->CpuPaintCount());
		if (p95 == 0 || p95 > 16667ull)
		{
			fail("E_CEFWEBPANEL_PERF", "回调内 p95=" + std::to_string(p95) + " us，超过 16667 us 预算");
		}
		if (panel->CallbackCount() - panel->FrameCount() != 0)
		{
			fail("E_CEFWEBPANEL_FRAME_FAILURES", "有 " + std::to_string(panel->CallbackCount() - panel->FrameCount()) +
				" 个回调帧拷贝失败（cef_error=" + readText("cef_error") + "）");
		}
		if (panel->CpuPaintCount() != 0)
		{
			fail("E_CEFWEBPANEL_CPU_PATH", "出现 " + std::to_string(panel->CpuPaintCount()) +
				" 次 CPU OnPaint（加速共享纹理通路异常）");
		}
	}

	// ---- 3.3 尺寸跟随（第二次驱动）：窗口宽度改到 1000（内容区约 176x349），
	//      视图/纹理/页面视口必须再次逐值收敛。放在资产面板输入之后：窄面板里 assets.html 的目录行
	//      会大量换行（Shaders 落到 1200px 之外），而本段只核尺寸、不再点击。 ----
	{
		frameHost.window->SetWindowSize(1000, 640);
		int appliedWidth = 0;
		int appliedHeight = 0;
		auto const startedAt = std::chrono::steady_clock::now();
		while (true)
		{
			frameHost.window->GetWindowSize(appliedWidth, appliedHeight);
			if (appliedWidth >= 900 && appliedHeight >= 600)
			{
				break;
			}
			double const elapsedMs =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedMs > 20000.0)
			{
				fail("E_CEFWEBPANEL_RESIZE", "SetWindowSize(1000,640) 后 20 秒内窗口尺寸没跟上（实际 " +
					std::to_string(appliedWidth) + "x" + std::to_string(appliedHeight) + "）");
			}
			runFrames(1);
		}
		frameHost.width = appliedWidth;
		frameHost.height = appliedHeight;
		runFrames(3);
		requireCefViewMatch("改尺寸 1000x640");
	}

	// ---- 4.4 生命周期：关停面板 → 显式 CefShutdown → 终态取点（句柄 / 子进程）----
	{
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
		if (!waitFor([&]() { return readText("shell_shutdown") == "1"; }, 20000))
		{
			fail("E_CEFWEBPANEL_SHUTDOWN", "20 秒内没有关停读数 shell_shutdown=1（cef_error=" +
				readText("cef_error") + "）");
		}
		if (!waitFor([&]() { return readText("cef_closed") == "1"; }, 20000))
		{
			fail("E_CEFWEBPANEL_CEF_CLOSED", "关停后没有 cef_closed=1（cef_browser_closed=" +
				readText("cef_browser_closed") + "）");
		}
		::SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
		CA_LOG("TestCefWebPanel 4.4：面板关停通过（shell_shutdown=1、cef_closed=1、cef_browser_closed={}）",
		       readText("cef_browser_closed"));

		// 显式关 CEF（spike 修订 19：终态必须取在 CefShutdown 之后 —— 关浏览器不等于关运行时，
		// 运行时自带的 GPU/网络/备用进程与 OSR 句柄池要到 CefShutdown 才统一释放）。
		if (shutdownCef() != 1)
		{
			fail("E_CEFWEBPANEL_CEF_SHUTDOWN", "CefWebViewShutdownCef 返回 0（没有活动面板可关）");
		}
		unsigned long finalHandles = 0;
		int finalChildren = -1;
		auto const childDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (true)
		{
			if (lifecycleSnapshot(&finalHandles, &finalChildren) == 0)
			{
				fail("E_CEFWEBPANEL_LIFECYCLE_FINAL", "CefShutdown 后取点失败（GetProcessHandleCount 返回假）");
			}
			if (finalChildren <= 0 || std::chrono::steady_clock::now() > childDeadline)
			{
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
		if (finalChildren != 0)
		{
			fail("E_CEFWEBPANEL_CEF_CHILDREN", "CefShutdown 10 秒后仍有 " + std::to_string(finalChildren) +
				" 个 CEF 子进程残留");
		}
		if (finalHandles > baselineHandles)
		{
			fail("E_CEFWEBPANEL_HANDLE_LEAK", "CefShutdown 后句柄 " + std::to_string(finalHandles) +
				" > 预热基线 " + std::to_string(baselineHandles) + "（净增长 " +
				std::to_string(finalHandles - baselineHandles) + "）");
		}
		CA_LOG("TestCefWebPanel 4.4：CefShutdown 后取点通过（handles {} ≤ 预热基线 {}、CEF 子进程 0）",
		       finalHandles, baselineHandles);
	}

	CA_LOG("TestCefWebPanel 通过：CEF 158.0.6 + 帧率锚 60 + 两侧适配器一致、D1a 条纹 120 帧前进、"
	       "assets.html oracle 69 条（35 + 34 模块）+ 顶层目录、选中+详情（CEF 原生点击，后端读数对照）、"
	       "过滤收窄（独立计算命中数）+ 无命中 + 刷新重放、模块子行数 == asset_modules_*、过期丢弃（MutationObserver）、"
	       "CEF 原生点击（帧号差 ≤2）与滚轮、回调内 p95 ≤16.667ms、"
	       "两后端、关停挂 CefShutdown 且无句柄净增长/无子进程残留");
}

// cef-realtime-web-panel 1.1 / design D1（影响面 003）：CEF 子进程分派 MUST 在 `main` 最前、
// 早于 MiniDump::EnableAutoDump 与 _CrtSetReportHook2 —— 否则每个 CEF 子进程继承崩溃处理器，
// 把 crash_*.dmp 写进工作目录（check_csharp_host_failures.py 的 new_dumps==0 会被打破）。
// CefWebView.dll 走 LoadLibrary + GetProcAddress：模块由 CA_ADD_MODULE 加载，exe 不静态链它
// （bin/cef 未落位时模块仍能加载，只有 CEF 面板不可用）。
namespace
{
	int DispatchCefSubprocessIfAny()
	{
		HMODULE cefModule = ::LoadLibraryW(L"CefWebView.dll");
		if (cefModule == nullptr)
		{
			return -1;
		}
		using DispatchFn = int (*)();
		auto dispatch = reinterpret_cast<DispatchFn>(::GetProcAddress(cefModule, "CefWebViewDispatchSubprocess"));
		if (dispatch == nullptr)
		{
			return -1;
		}
		return dispatch();
	}

	// 只有 CEF 子进程（renderer/gpu/utility 等）才需要 `CefExecuteProcess`：它们的命令行带
	// `--type=<name>`（CEF 子进程启动参数）。**普通用例进程不装载 libcef** —— 实测依据
	// （2026-12-02）：bin/cef 落位后 `TestCSharpImporter` 的 shLib 字节锚立刻判红（实际
	// 4ffe2f1f… vs 期望 5de89fb1…，两后端同现象），把 bin/cef 挪走再跑同一条用例立刻回绿
	// （471ms pass）—— 装载 libcef 改变了进程模块/堆布局，而 shLib 序列化里有未初始化填充字节，
	// 锚就随布局漂。CEF 面板用例在真正建面板时 delay-load libcef，不受这里跳过的影响。
	bool IsCefSubprocess(int argc, char* argv[])
	{
		for (int index = 1; index < argc; ++index)
		{
			if (argv[index] != nullptr && std::strncmp(argv[index], "--type=", 7) == 0)
			{
				return true;
			}
		}
		return false;
	}
}

#include "ShaderLibraryTests.inc"

struct TestEntry
{
	const char* name;
	void (*run)(TestContext&);
	bool legacy, quiet, desktop;
};

static constexpr TestEntry testEntries[] = {
#define CASE(name, legacy, quiet, desktop) {#name, name, legacy, quiet, desktop},
#include "TestSuites.inc"
#undef CASE
};

int main(int argc, char* argv[])
{
	// 第一行：CEF 子进程必须在这里返回（不碰 COM、不继承 MiniDump / CRT 钩子）。
	if (IsCefSubprocess(argc, argv))
	{
		int const cefProcessExitCode = DispatchCefSubprocessIfAny();
		if (cefProcessExitCode >= 0)
		{
			return cefProcessExitCode;
		}
	}

	// Task 1.7 + 3.4: Must be first line BEFORE any I/O
	std::ios::sync_with_stdio(false);


	mi_version();

	// Task 1.7: Enable crash handler early
	MiniDump::EnableAutoDump(true);

	// CRT assert/error dialogs: keep them VISIBLE but auto-dismiss. In a Debug
	// build, assert() (incl. VMA_ASSERT) would otherwise pop a modal
	// "Abort/Retry/Ignore" box that blocks forever until a human clicks it.
	// AutoDismissAssertHook shows the message (MessageBoxTimeout, 4s) so a problem
	// is still visible, then closes itself — no click needed. The CRT still aborts
	// afterward and MiniDump::EnableAutoDump above captures the crash. _CRT_WARN
	// is left at its default (no dialog).
	_CrtSetReportHook2(0, AutoDismissAssertHook);

	// ---- CLI Argument Parsing ----
	castl::string backendName = "vulkan";
	castl::string testName;
	castl::string suite;
	bool listOnly = false;
	bool showHelp = false;
	int headlessFrames = 0;
	int headlessTimeout = 60;
	int captureFrame = -1;
	// 任务 3.1：0 = 不进入保持循环（没有默认时长，必须是显式传参）
	int showWindowSeconds = 0;
	castl::string reportPath;

	for (int i = 1; i < argc; ++i)
	{
		if (strcmp(argv[i], "--help") == 0)
		{
			showHelp = true;
		}
		else if (strcmp(argv[i], "--suite") == 0)
		{
			if (++i >= argc || (strcmp(argv[i], "quiet") && strcmp(argv[i], "desktop")))
			{
				std::cerr << "Error: --suite requires quiet or desktop\n";
				return 1;
			}
			suite = argv[i];
		}
		else if (strcmp(argv[i], "--list") == 0)
		{
			listOnly = true;
		}
		else if (strcmp(argv[i], "--backend") == 0)
		{
			if (i + 1 >= argc)
			{
				std::cerr << "Error: --backend requires a value (vulkan or d3d12)" << std::endl;
				return 1;
			}
			backendName = argv[++i];
		}
		else if (strcmp(argv[i], "--test") == 0)
		{
			if (i + 1 >= argc)
			{
				std::cerr << "Error: --test requires a test name" << std::endl;
				return 1;
			}
			testName = argv[++i];
		}
		else if (strcmp(argv[i], "--headless") == 0)
		{
			if (i + 1 >= argc)
			{
				std::cerr << "Error: --headless requires a frame count" << std::endl;
				return 1;
			}
			++i;
			char* end = nullptr;
			long val = strtol(argv[i], &end, 10);
			if (*end != '\0' || val < 0)
			{
				std::cerr << "Error: --headless value must be a non-negative integer, got: " << argv[i] << std::endl;
				return 1;
			}
			headlessFrames = static_cast<int>(val);
		}
		else if (strcmp(argv[i], "--headless-timeout") == 0)
		{
			if (i + 1 >= argc)
			{
				std::cerr << "Error: --headless-timeout requires a value in seconds" << std::endl;
				return 1;
			}
			++i;
			char* end = nullptr;
			long val = strtol(argv[i], &end, 10);
			if (*end != '\0' || val <= 0)
			{
				std::cerr << "Error: --headless-timeout must be a positive integer, got: " << argv[i] << std::endl;
				return 1;
			}
			headlessTimeout = static_cast<int>(val);
		}
		else if (strcmp(argv[i], "--report") == 0)
		{
			if (i + 1 >= argc)
			{
				std::cerr << "Error: --report requires a file path" << std::endl;
				return 1;
			}
			reportPath = argv[++i];
		}
		else if (strcmp(argv[i], "--show-window-seconds") == 0)
		{
			// 任务 3.1：保持可见的时长。**不许有默认值** —— 不传就不进入保持循环。
			// 只收正整数：0、负数、非数字、溢出都当非法（`strtol` 对 9999999999 会饱和成
			// 2147483647 并置 errno=ERANGE，只看 `> 0` 会把它当合法值收下）。
			if (i + 1 >= argc)
			{
				std::cerr << "Error: --show-window-seconds requires a positive integer (seconds)" << std::endl;
				return 1;
			}
			const char* text = argv[++i];
			errno = 0;
			char* end = nullptr;
			long val = strtol(text, &end, 10);
			if (end == text || *end != '\0' || errno == ERANGE || val <= 0 || val > INT_MAX)
			{
				std::cerr << "Error: --show-window-seconds value must be a positive integer, got: " << text
				          << std::endl;
				return 1;
			}
			showWindowSeconds = static_cast<int>(val);
		}
		else if (strcmp(argv[i], "--capture") == 0)
		{
			if (i + 1 >= argc)
			{
				std::cerr << "Error: --capture requires a frame index" << std::endl;
				return 1;
			}
			++i;
			char* end = nullptr;
			long val = strtol(argv[i], &end, 10);
			if (*end != '\0' || val < 0)
			{
				std::cerr << "Error: --capture value must be a non-negative integer, got: " << argv[i] << std::endl;
				return 1;
			}
			captureFrame = static_cast<int>(val);
		}
		else
		{
			std::cerr << "Error: Unknown argument: " << argv[i] << std::endl;
			std::cerr << "Use --help to see available options." << std::endl;
			return 1;
		}
	}

	// --help
	if (showHelp)
	{
		std::cout << "GPUBackendTester - GPU Backend Automated Testing Tool\n\n";
		std::cout << "Usage: GPUBackendTester.exe [options]\n\n";
		std::cout << "Options:\n";
		std::cout << "  --backend <vulkan|d3d12>   Select GPU backend (default: vulkan)\n";
		std::cout << "  --test <name>              Run a specific test by name\n";
		std::cout << "  --suite <quiet|desktop>    Select offscreen or desktop integration tests\n";
		std::cout << "  --show-window-seconds <N>   Keep the desktop session visible for N seconds\n";
		std::cout << "  --list                     List all available tests\n";
		std::cout << "  --headless <N>             Run N frames then exit (headless mode)\n";
		std::cout << "  --headless-timeout <N>     Headless timeout in seconds (default: 60)\n";
		std::cout << "  --report <path>            Output test results as JSON (headless default: test_output/result.json)\n";
		std::cout << "  --capture <N>              Read back headless frame N to test_output/<test>.png\n";
		std::cout << "                             (headless only; interactive mode writes a PNG only on TestReadback)\n";
		std::cout << "  --help                     Show this help message\n";
		return 0;
	}

	bool const quiet = suite == "quiet";
	std::vector<const TestEntry*> selected;
	for (auto const& entry : testEntries)
	{
		if (!testName.empty() && testName != entry.name) continue;
		if (quiet && !entry.quiet) continue;
		if (suite == "desktop" && !entry.desktop) continue;
		if (suite.empty() && !listOnly && testName.empty() && !entry.legacy) continue;
		selected.push_back(&entry);
	}
	if (selected.empty() || (quiet && showWindowSeconds > 0))
	{
		std::cerr << "Unknown test or incompatible suite/window selection: "
		          << suite.c_str() << " " << testName.c_str() << std::endl;
		return 1;
	}
	if (listOnly)
	{
		std::cout << "Available tests:\n";
		for (auto const* entry : selected) std::cout << "  " << entry->name << '\n';
		return 0;
	}
	if (quiet)
	{
		if (headlessFrames == 0) headlessFrames = 10;
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", "1");
	}
	// 任务 2.2（design D4）：非 headless 带 --capture —— 写图仅在 headless 生效，但交互模式
	// TestReadback 的单帧路径确实会写 PNG（依赖 test_output 目录已存在），所以只警告、不拒绝。
	if (headlessFrames <= 0 && captureFrame >= 0)
	{
		std::cerr << "[capture] 警告：--capture 的写图仅在 headless 生效；交互模式只有 TestReadback 的单帧路径会写 PNG"
		             "（依赖 test_output 目录已存在），其余测试只建回读 RT 不写图。" << std::endl;
	}

	// Task 2.4: Headless default JSON path
	if (headlessFrames > 0 && reportPath.empty())
	{
		reportPath = "test_output/result.json";
	}

	// Task 3.1: Ensure test_output directory exists in headless mode
	if (headlessFrames > 0)
	{
		createDirectoryIfNeeded("test_output");
		// 任务 2.1（D3）：跑前清既有 `*.log` 并打印计数；交互运行不进这个分支，故不清理。
		const int cleanedLogs = std::getenv("CASCADED_NESTED_GPU_CASE") ? 0 : CleanupStaleLogs("test_output");
		std::cout << "test_output 跑前清理：" << cleanedLogs << " 个日志" << std::endl;
	}

	// ---- Initialize TestContext ----
	TestContext ctx;
	ctx.quiet = quiet;
	ctx.headlessFrames = headlessFrames;
	ctx.captureFrame = captureFrame;
	ctx.backendName = backendName;

	// Decision 4: Derive project root from exe path via sentinel file traversal
	// This replaces the fragile CWD-dependent "../../../../" which breaks at wrong CWD depths.
	std::filesystem::path rootPath;
	{
		wchar_t exePath[MAX_PATH];
		GetModuleFileNameW(NULL, exePath, MAX_PATH);
		std::filesystem::path p(exePath);
		p = p.parent_path();
		bool found = false;
		while (!p.empty() && p != p.root_path())
		{
			if (std::filesystem::exists(p / "CAResources") && std::filesystem::exists(p / "CLAUDE.md"))
			{
				rootPath = p;
				found = true;
				break;
			}
			p = p.parent_path();
		}
		if (!found)
		{
			std::cerr << "WARNING: Project root not found via exe path traversal, falling back to CWD-relative ../../../../" << std::endl;
			std::filesystem::path rootPathFS{ "../../../../" , std::filesystem::path::format::native_format };
			rootPath = std::filesystem::absolute(rootPathFS);
		}
	}

	ctx.resourcePath = (rootPath / "CAResources").string();
	ctx.assetPath = (rootPath / "CAAssets").string();
	ctx.editorConfigPath = (rootPath / "EditorConfigs").string();

	const bool editorHost = testName == "TestEditorImGuiShell" || testName == "TestEditorAgentControl";
	const bool webviewEmpty = testName == "TestEditorWindowPanel" && std::getenv("CASCADED_WEBVIEW_EMPTY");
	if (editorHost || webviewEmpty)
	{
		if (auto project = std::getenv("CASCADED_EDITOR_PROJECT_ROOT"); project && *project)
		{
			ctx.resourcePath = (std::filesystem::path(project) / "CAResources").string();
			ctx.assetPath = (std::filesystem::path(project) / "CAAssets").string();
		}
		if (auto assets = std::getenv("CASCADED_EDITOR_ASSET_ROOT"); assets && *assets)
			ctx.assetPath = assets;
	}

    std::filesystem::path shaderSource(ctx.resourcePath);
    bool meshFixture = testName == "TestReferencedSceneMeshes" || testName == "TestCSharpScene" ||
        testName == "TestScopedScriptTasks" ||
        (editorHost && headlessFrames > 0 && !std::getenv("CASCADED_EDITOR_PROJECT_ROOT"));
    bool pipelineFixture = testName == "TestProjectRenderPipelines";
    bool panelFixture = testName == "TestEditorWindowPanel";
    if ((meshFixture || pipelineFixture || panelFixture) && !std::getenv("CASCADED_GAME_ASSEMBLY"))
    {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::string fixture = meshFixture ? "Mesh3D" : panelFixture ? "WebViewTriangle" : "ViewportLifecycle";
        auto assembly = std::filesystem::path(exe).parent_path().parent_path() / "render-fixtures" / fixture / "GameScripts.dll";
        if (!std::filesystem::is_regular_file(assembly))
        {
            std::cerr << "Missing " << fixture << " test assembly. Build with build.bat --config Debug --render-fixtures\n";
            return 1;
        }
        SetEnvironmentVariableW(L"CASCADED_GAME_ASSEMBLY", assembly.c_str());
        auto work = cacore::CascadedTemp::Root() / ("render-fixture-" + std::to_string(GetCurrentProcessId()));
        if (meshFixture)
        {
            shaderSource = work / "content";
            std::filesystem::create_directories(shaderSource);
            std::filesystem::copy(rootPath / "CAResources/Shaders", shaderSource / "Shaders",
                std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing);
            std::filesystem::copy(rootPath / "Samples/Mesh3D/CAResources/Shaders", shaderSource / "Shaders",
                std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing);
        }
        else if (pipelineFixture) shaderSource = rootPath / "Samples/TwoPass2D/CAResources";
        ctx.assetPath = (work / "assets").string();
        std::filesystem::create_directories(ctx.assetPath);
    }

	// ---- Headless: Enable Vulkan Validation Layer ----
	if (headlessFrames > 0)
	{
		// _putenv
	}

	// ---- Load Modules ----
	// The editor's initial game assembly must already be collectible at Host.Boot.
	if (testName == "TestEditorImGuiShell" || testName == "TestEditorAgentControl")
		SetEnvironmentVariableA("CASCADED_EDITOR", "1");
	ctx.pModuleManager = &ctx.moduleManager;

	CA_ADD_MODULE(ctx.pModuleManager, TimerSystem_Impl);
	CA_ADD_MODULE(ctx.pModuleManager, ThreadManager);

	if (strcmp(backendName.c_str(), "d3d12") == 0)
	{
		CA_ADD_MODULE(ctx.pModuleManager, D3D12RenderBackend);
	}
	else if (strcmp(backendName.c_str(), "vulkan") == 0)
	{
		CA_ADD_MODULE(ctx.pModuleManager, VulkanRenderBackend);
	}
	else
	{
		std::cerr << "Error: Unknown backend: " << backendName.c_str() << ". Use 'vulkan' or 'd3d12'." << std::endl;
		return 1;
	}

	CA_ADD_MODULE(ctx.pModuleManager, ShaderCompilerSlang);
	CA_ADD_MODULE(ctx.pModuleManager, WindowSystem);
	CA_ADD_MODULE(ctx.pModuleManager, IOManager_FS);
	CA_ADD_MODULE(ctx.pModuleManager, CAGeneralReourceSystem);
	CA_ADD_MODULE(ctx.pModuleManager, IMGUIContext);
	CA_ADD_MODULE(ctx.pModuleManager, CSharpHost);
	// cef-realtime-web-panel 1.1：CEF 面板模块。必须在 CSharpHost 之后登记 —— 它的模块 link 阶段
	// 要把 ICefPanel 默认实例登记给 IScriptHost，而 CSharpHost 先 link 才有 IScriptHost 实例。
	CA_ADD_MODULE(ctx.pModuleManager, CefWebView);

	ctx.pModuleManager->LinkModules();

	// C# 宿主模块：先打一行"能不能取到 IScriptHost"（csharp-hostfxr-bootstrap 任务 1.2 的验收读数）。
	// 跨边界调用的真正断言在 TestScriptHost 里（docs/testing.md 的第 ② 层），这里不再自己调 Tick ——
	// 那会让托管侧的 Tick 计数提前走一格，测试里的"第一次 Tick 应为 1"就对不上了。
	if (auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>())
	{
		CA_LOG("IScriptHost 已取到：IsAvailable = {}", pScriptHost->IsAvailable() ? "true" : "false");
		if (!pScriptHost->IsAvailable())
		{
			CA_LOG_ERR("托管侧不可用：{}", pScriptHost->LastError());
		}
	}
	else
	{
		CA_LOG("IScriptHost 取不到（CSharpHost 模块没加载成功）");
	}

	// Task 4.4: Get SetValidationLogFile function pointer from Vulkan DLL
	using SetValidationLogFileFn = void(*)(FILE*);
	SetValidationLogFileFn SetValidationLogFilePtr = nullptr;
	if (strcmp(backendName.c_str(), "vulkan") == 0)
	{
		HMODULE hVulkanDll = GetModuleHandleA("VulkanRenderBackend.dll");
		if (hVulkanDll)
		{
			SetValidationLogFilePtr = (SetValidationLogFileFn)GetProcAddress(hVulkanDll, "SetValidationLogFile");
		}
	}

	// ---- Initialize Systems ----
	SetGlobalTimerSystem(ctx.pModuleManager->GetInstance<catimer::TimerSystem>());

	ctx.pWindowSystem = ctx.pModuleManager->GetInstance<IWindowSystem>();
	ctx.pThreadManager = ctx.pModuleManager->GetInstance<CThreadManager>();
	ctx.pIMGUIContext = ctx.pModuleManager->GetInstance<imgui_display::IMGUIContext>();

	ctx.pResourceManagingSystem = ctx.pModuleManager->GetInstance<ResourceManagingSystem>();
	ctx.pResourceManagingSystem->SetResourceRootPath(ctx.assetPath);

	ctx.pImportingSystem = ctx.pModuleManager->GetInstance<ResourceImportingSystem>();

	ctx.pGPUBackend = ctx.pModuleManager->GetInstance<CRenderBackend>();

	// Null checks
	if (!ctx.pGPUBackend)
	{
		std::cerr << "Error: Failed to initialize GPU backend (CRenderBackend is null)" << std::endl;
		return 1;
	}
	if (!ctx.pWindowSystem)
	{
		std::cerr << "Error: Failed to initialize Window System (IWindowSystem is null)" << std::endl;
		return 1;
	}

	auto* mounts = dynamic_cast<IShaderLibraryMounts*>(ctx.pGPUBackend);
	if (!mounts) return 1;
	std::string filename = backendName == "vulkan" ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib";
	ctx.uiLibrary = testName == "TestIMGUI" ? "DemoUI" : "Editor";
	if (!quiet && !editorHost)
	{
		wchar_t exe[MAX_PATH]{};
		GetModuleFileNameW(nullptr, exe, MAX_PATH);
		auto file = std::filesystem::path(exe).parent_path() / "PresentationShaders" / filename;
		auto result = mounts->MountShaderLibrary("Presentation", file, ShaderManifestPath(file));
		if (!result) { std::cerr << result.error << '\n'; return 1; }
	}
	if (editorHost)
	{
		try { ctx.PrepareUiShader(); }
		catch (std::exception const& error) { std::cerr << error.what() << '\n'; return 1; }
	}

	if (testName != "TestIMGUI")
	{
		ctx.pImportingSystem->ScanSourceDirectory(shaderSource.generic_string());
		auto file = std::filesystem::path(ctx.assetPath) / filename;
		std::string diagnostic = mounts->ProjectImportError();
		bool requested = !(editorHost || webviewEmpty) || EnvTextA("CASCADED_REQUIRE_PROJECT_SHADERS") == "1" || !diagnostic.empty() || std::filesystem::exists(file) ||
			std::filesystem::exists(ShaderManifestPath(file));
		if (requested)
		{
			auto project = mounts->MountShaderLibrary("Project", file, ShaderManifestPath(file));
			if (!project) diagnostic += "\n" + project.error;
			else if (!diagnostic.empty()) diagnostic += "\nUsing last successful Project shader library: " + project.digest;
			if (!diagnostic.empty())
			{
				diagnostic = "Project [" + std::string(backendName) + "] " + diagnostic;
				std::cerr << diagnostic << '\n';
			}
			if (editorHost)
			{
				SetEnvironmentVariableW(L"CASCADED_REJECTED_PROJECT_SHADER_PATH", project ? nullptr : file.c_str());
				int size = MultiByteToWideChar(CP_UTF8, 0, diagnostic.c_str(), -1, nullptr, 0);
				std::wstring wide(size, L'\0');
				MultiByteToWideChar(CP_UTF8, 0, diagnostic.c_str(), -1, wide.data(), size);
				SetEnvironmentVariableW(L"CASCADED_PROJECT_SHADER_STATUS", wide.c_str());
			}
		}
		else
		{
			SetEnvironmentVariableW(L"CASCADED_PROJECT_SHADER_STATUS", nullptr);
			SetEnvironmentVariableW(L"CASCADED_REJECTED_PROJECT_SHADER_PATH", nullptr);
		}
	}


	// editor-asset-browser 3.2⑦：交互式视觉验收的**空根构造路径** —— 资源根可用环境变量覆盖（默认仍是
	// 仓库根/CAAssets，不设时行为与之前逐字相同）。必须放在 ScanSourceDirectory **之后**：导入器会把
	// 着色器库写进资源根，先覆盖的话空的临时目录会被写入 shLib 就不再是空根（4.2 的空态截图要真空目录）。
	// 也不动用户的 CAAssets 文件（AGENTS §2 截图纪律的同一诉求）。
	{
		const char* assetRootOverride = std::getenv("CASCADED_EDITOR_ASSET_ROOT");
		if (assetRootOverride != nullptr && assetRootOverride[0] != '\0')
		{
			ctx.pResourceManagingSystem->SetResourceRootPath(assetRootOverride);
			CA_LOG("资源根被 CASCADED_EDITOR_ASSET_ROOT 覆盖：{}（默认是 {}）", assetRootOverride,
			       ctx.assetPath.c_str());
		}
	}

	// ---- JSON report setup ----
	std::ofstream jsonFile;
	bool jsonFirst = true;
	if (!reportPath.empty())
	{
		jsonFile.open(reportPath.c_str(), std::ios::out | std::ios::trunc);
	}

	// ---- Test runner with diagnostics wrapper ----
	// vulkan-gpu-queries 任务 1.2：进程退出码必须反映测试结果（此前 `main` 无条件返回 EXIT_SUCCESS，
	// 而任务 1.2/2.1/3.1/4.1/5.1 都以 tester 的退出码 0/1 作为验收读数）。判定仍以 `result.json`
	// 的 `status` 为准；退出码只是让"脚本跑一条命令"能直接看到红绿。
	bool anyTestFailed = false;
	auto runTestWithDiagnostics = [&](const char* name, auto testFunc)
	{
		FILE* validationLogFile = nullptr;
		ctx.captureWrites = 0; // 任务 2.3：本测试写出的 capture PNG 数，按测试重置

		if (headlessFrames > 0)
		{
			// Task 3.2: Redirect stdout to log file (headless only, stderr preserved)
			castl::string logPath = castl::string("test_output/") + name + ".log";
			if (regression_log::Token())
				regression_log::Control(stdout, name);
			else
				freopen(logPath.c_str(), "w", stdout);

			// Task 4.4: Set validation log file for Vulkan backend
			if (SetValidationLogFilePtr)
			{
				castl::string validationPath = castl::string("test_output/") + name + "_validation.log";
				if (regression_log::Token())
				{
					validationLogFile = regression_log::ValidationStream();
					regression_log::Control(validationLogFile, name);
				}
				else
					validationLogFile = fopen(validationPath.c_str(), "w");
				SetValidationLogFilePtr(validationLogFile);
			}
		}

		// Task 2.2: Time the test
		auto startTime = std::chrono::steady_clock::now();
		int exitCode = 0;
		const char* status = "pass";
		castl::string errorMsg;

		try
		{
			std::cout << "Running: " << name << std::endl;
			testFunc(ctx);
		}
		catch (const std::exception& e)
		{
			status = "fail";
			exitCode = 1;
			errorMsg = e.what();
			std::cerr << "Test " << name << " threw exception: " << e.what() << std::endl;
		}
		catch (...)
		{
			status = "fail";
			exitCode = 1;
			errorMsg = "unknown exception";
			std::cerr << "Test " << name << " threw unknown exception" << std::endl;
		}
		auto endTime = std::chrono::steady_clock::now();
		auto durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime).count();

		// Task 3.3: Restore stdout
		if (headlessFrames > 0)
		{
			fflush(stdout);
			if (regression_log::Token())
				regression_log::Control(stdout, "end");
			else
				freopen("CON", "w", stdout);
		}

		// 任务 2.3（design D4）：headless 运行里请求了 capture 却没写出 PNG（帧号越界或回读无效）——
		// 在测试的帧循环结束之后点名测试与帧号；交互运行不发这条（误用由参数校验那一条覆盖）。
		// 测试本身已失败时不再补警告：失败原因已经由它自己的异常 / 错误码报出来了。
		if (headlessFrames > 0 && captureFrame >= 0 && exitCode == 0 && ctx.captureWrites == 0)
		{
			std::cerr << "[capture] 警告：测试 " << name << " 请求 capture 帧 " << captureFrame
			          << "，但本次运行未写出 PNG（帧号越界或回读无效）" << std::endl;
		}

		// Task 4.4: Clear and close validation log
		if (validationLogFile)
		{
			fflush(validationLogFile);
			SetValidationLogFilePtr(nullptr);
			if (regression_log::Token())
				regression_log::Control(validationLogFile, "end");
			else
				fclose(validationLogFile);
		}

		// Task 2.3: Write JSON result
		// 失败详情优先取静态缓冲（见 `g_errorDetail` 那段注释：长字符串走堆会在 catch 前被释放）
		appendJsonResult(jsonFile, jsonFirst, name, status, durationMs, exitCode,
			g_errorDetail[0] != '\0' ? g_errorDetail : (errorMsg.empty() ? nullptr : errorMsg.c_str()));
		g_errorDetail[0] = '\0';

		if (exitCode != 0)
		{
			anyTestFailed = true;
		}

		return (exitCode == 0);
	};

	// A project assembly is selected before hostfxr starts. Run cases that need a
	// different project in their own host, preserving the shared host for the rest.
	for (auto const* entry : selected)
	{
		std::string_view name(entry->name);
		bool ownsProject = name == "TestCSharpScene" || name == "TestEditorWindowPanel" ||
			name == "TestProjectRenderPipelines" || name == "TestReferencedSceneMeshes";
		if (selected.size() == 1 || !ownsProject)
		{
			runTestWithDiagnostics(entry->name, entry->run);
			continue;
		}
		std::filesystem::create_directories("test_output");
		std::string childReport = "test_output/" + std::string(name) + "_result.json";
		std::filesystem::remove(childReport);
		std::vector<std::string> arguments = { "GPUBackendTester", "--backend", backendName.c_str(),
			"--test", entry->name, "--headless", std::to_string(headlessFrames), "--report", childReport };
		if (!suite.empty()) { arguments.push_back("--suite"); arguments.emplace_back(suite.c_str()); }
		if (captureFrame >= 0) { arguments.push_back("--capture"); arguments.push_back(std::to_string(captureFrame)); }
		std::vector<char const*> argvChild;
		for (auto const& arg : arguments) argvChild.push_back(arg.c_str());
		argvChild.push_back(nullptr);
		_putenv_s("CASCADED_NESTED_GPU_CASE", "1");
		auto status = _spawnv(_P_WAIT, argv[0], argvChild.data());
		_putenv_s("CASCADED_NESTED_GPU_CASE", "");
		std::ifstream child(childReport);
		std::string result((std::istreambuf_iterator<char>(child)), {});
		auto first = result.find('{'), last = result.rfind('}');
		if (first == std::string::npos || last == std::string::npos)
		{
			anyTestFailed = true;
			appendJsonResult(jsonFile, jsonFirst, entry->name, "fail", 0, 1, "Isolated project host did not report");
			continue;
		}
		if (jsonFile.is_open())
		{
			jsonFile << (jsonFirst ? "[\n" : ",\n") << result.substr(first, last-first+1);
			jsonFirst = false;
			jsonFile.flush();
		}
		if (status != 0) anyTestFailed = true;
	}

	// 任务 3.2：`--show-window-seconds N` —— 所有选中的测试跑完之后，再保持 N 秒：
	// 每轮 `Tick()` + `UpdateSystem()`，期间不关脚本建的窗口（脚本本来就没关，这里也不去动它）。
	// 判据落在日志里，由三条计数决定，不看墙钟自报：
	//   ① `Tick` 调用次数 > 0；② 它等于循环次数（循环真的每轮都泵帧）；③ 保持结束时计数不回落。
	if (showWindowSeconds > 0)
	{
		auto* pKeepScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
		int32_t const countBeforeKeep = ctx.pWindowSystem ? ctx.pWindowSystem->GetWindowCount() : -1;
		int32_t loopCount = 0;
		int32_t tickCalls = 0;
		auto const startedAt = std::chrono::steady_clock::now();
		double elapsedSeconds = 0.0;
		while (true)
		{
			elapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - startedAt).count();
			if (elapsedSeconds >= static_cast<double>(showWindowSeconds))
			{
				break;
			}
			++loopCount;
			if (pKeepScriptHost != nullptr)
			{
				pKeepScriptHost->Tick(0.016);
				++tickCalls;
			}
			if (ctx.pWindowSystem != nullptr)
			{
				ctx.pWindowSystem->UpdateSystem();
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		int32_t const countAfterKeep = ctx.pWindowSystem ? ctx.pWindowSystem->GetWindowCount() : -1;
		bool const keepOk = tickCalls > 0 && tickCalls == loopCount && countAfterKeep == countBeforeKeep;
		// 这一行必须在**测试自己的日志文件已关闭、stdout/stderr 都被改道之后**还能读到，所以单独落一个文件。
		std::string const keepLogPath = "test_output/keep_window.log";
		if (FILE* keepLog = std::fopen(keepLogPath.c_str(), "w"))
		{
			std::fprintf(keepLog,
			             "保持窗口判据：%s（循环 %d 次 / Tick 调用 %d 次 / 实际 %.2f 秒、要求 %d 秒 / 计数 %d → %d）\n",
			             keepOk ? "通过" : "失败", loopCount, tickCalls, elapsedSeconds, showWindowSeconds,
			             countBeforeKeep, countAfterKeep);
			std::fclose(keepLog);
		}
	}

	// Task 2.5: Close JSON array
	closeJsonArray(jsonFile, jsonFirst);

	// 托管运行时的关闭由 CSharpHost 实例的析构负责（在模块被卸载之前），这里只打一行读数
	if (auto* pScriptHost = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>())
	{
		CA_LOG("引擎：托管侧在退出前的状态 IsAvailable = {}（关闭由模块析构负责）",
			pScriptHost->IsAvailable() ? "true" : "false");
	}

	// vulkan-gpu-queries 任务 1.2：有测试失败时进程退出码为 1（见 `anyTestFailed` 那段注释）。
	return anyTestFailed ? EXIT_FAILURE : EXIT_SUCCESS;
}
