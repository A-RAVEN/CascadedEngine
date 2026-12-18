#pragma once
// D3D12 侧的 CEF 帧落点（cef-realtime-web-panel 2.1 / design D2）：**非绑定面**，不进
// CODEGEN_ANNOTATED。实现在 D3D12 模块里的原因：拷贝必须用引擎后端的 ID3D12Device 与一条
// 自有 direct 队列（目标纹理才是后端能采样的 GPUTexture），跨 DLL 不搬设备内部。
//
// 实现的参数组合沿用 cef-accelerated-osr-spike 的 D3D12 通路（evidence/3.1-d3d12.txt）：
//   * 每帧 `OpenSharedHandle` 直开（绝不按句柄缓存）；
//   * 源纹理来自 D3D11 共享纹理互操作，带 ALLOW_SIMULTANEOUS_ACCESS、全程保持 COMMON（不做源屏障）；
//   * 目标 pooled 复用（尺寸/格式不变就不重建），目标**不带** ALLOW_SIMULTANEOUS_ACCESS；
//   * CopyResource + 自有 fence CPU 等（回调内完成）。
//
// 图读取结束后将目标移交到 COMMON，用 legacy 屏障执行复制，再显式转到 SHADER_RESOURCE。
#include <CefWebView/ICefFrameSink.h>

#include <CASTL/CASharedPtr.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <memory>
#include <vector>
#include <string>

namespace graphics_backend
{
	class RenderBackend_D3D12;

	class D3D12CefFrameSink final : public ICefFrameSink
	{
	public:
		explicit D3D12CefFrameSink(RenderBackend_D3D12* backend);
		~D3D12CefFrameSink() override;

		bool GetAdapterIds(uint32_t* vendorId, uint32_t* deviceId) override;
		bool CopyFrame(uint64_t sharedHandle, CefFrameTextureDesc& desc, CefFrameCopyProbe* probe,
	                                  char* error,
		               uint32_t errorCapacity) override;
		castl::shared_ptr<GPUTexture> TargetTexture() const override { return m_Target; }
		bool ReadsSourceDescriptor() const override { return true; }
		bool HasExternalMemorySupport() const override { return true; }
		void Release() override;
		char const* LastError() const override { return m_LastError.c_str(); }

	private:
		bool EnsureCommandObjects(std::string& error);
		bool EnsureTarget(uint32_t width, uint32_t height, uint32_t dxgiFormat, std::string& error);
		bool SubmitAndWait(ID3D12Resource* source, std::string& error);
		bool Fail(std::string message) { m_LastError = std::move(message); return false; }
		void ReleaseTarget();

		RenderBackend_D3D12* m_Backend = nullptr;
		std::string m_LastError;

		Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_Queue;
		Microsoft::WRL::ComPtr<ID3D12CommandAllocator> m_Allocator;
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList7> m_CommandList;
		Microsoft::WRL::ComPtr<ID3D12Fence> m_Fence;
		HANDLE m_FenceEvent = nullptr;
		uint64_t m_FenceValue = 0;

		castl::shared_ptr<GPUTexture> m_Target;
		std::vector<castl::weak_ptr<GPUTexture>> m_LiveTargets;
		GPUTexture* m_TargetRaw = nullptr;
		uint32_t m_TargetWidth = 0;
		uint32_t m_TargetHeight = 0;
		uint32_t m_TargetFormat = 0;
		Microsoft::WRL::ComPtr<ID3D12Resource> m_UnconfirmedSource;
		bool m_SourceFlagLogged = false;
	};

	class D3D12CefFrameSinkProvider final : public ICefFrameSinkProvider
	{
	public:
		explicit D3D12CefFrameSinkProvider(RenderBackend_D3D12* backend);
		~D3D12CefFrameSinkProvider() override;

		ICefFrameSink* GetCefFrameSink() override;

	private:
		RenderBackend_D3D12* m_Backend = nullptr;
		std::unique_ptr<D3D12CefFrameSink> m_Sink;
	};
}  // namespace graphics_backend
