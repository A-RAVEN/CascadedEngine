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
// 屏障：用 **legacy `ResourceBarrier`**（与 spike 实测通过的 `Test/CefOsrSpike/d3d12_copy.cpp` 逐行对齐）：
// 复用目标前确认图读取完成并移交到 COMMON，之后仍走 COMMON ↔ COPY_DEST 的拷贝。源全程 COMMON；
// 拷完把引擎对该纹理的记录状态重置成 `InitializedState()`，下一次引擎使用时从 UNDEFINED 起跳。
// （初版用增强屏障 `ID3D12GraphicsCommandList7::Barrier`，实测首帧 Close 返回 0x80070057、命令列表卡在
//  未关闭状态导致后续 Reset 连环失败 —— 该通路不可用，见 evidence/1.1-2.1-红态-拷贝失败.txt。）
#include <CefWebView/ICefFrameSink.h>

#include <CASTL/CASharedPtr.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <memory>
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
		bool CopyFrame(uint64_t sharedHandle, CefFrameTextureDesc const& desc, char* error,
		               uint32_t errorCapacity) override;
		GPUTexture* TargetTexture() override;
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
