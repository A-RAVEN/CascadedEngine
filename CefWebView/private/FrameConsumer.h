#pragma once
// Only Vulkan needs a separate DXGI descriptor query. Never retain a CEF source.
#include "CefCommon.h"
#include <CefWebView/ICefFrameSink.h>

#include <cstdint>
#include <string>
#include <vector>
#include <d3d11_1.h>
#include <wrl/client.h>

namespace cef_webview
{
	class FrameConsumer
	{
	public:
		void SetSink(graphics_backend::ICefFrameSink* sink)
		{
			sink_ = sink;
			queryDevice_.Reset();
			hasDescriptor_ = false;
		}
		graphics_backend::ICefFrameSink* Sink() const { return sink_; }

		// 返回 true = 本帧成功进了后端纹理；false 时 error 为点名原因（调用方补帧号）。
		bool OnAcceleratedPaint(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth, uint32_t codedHeight,
		                        std::string& error);
		void OnCpuPaint();

		int32_t callback_count() const { return callbackCount_; }
		int32_t cpu_paint_count() const { return cpuPaintCount_; }
		uint64_t p95_microseconds() const;
		bool has_descriptor() const { return hasDescriptor_; }
		graphics_backend::CefFrameTextureDesc const& descriptor() const { return descriptor_; }
		std::string const& last_error() const { return lastError_; }

	private:
		bool EnsureDescriptor(HANDLE sharedHandle, uint32_t codedWidth, uint32_t codedHeight, std::string& error);
		bool Validate(std::string& error) const;

		graphics_backend::ICefFrameSink* sink_ = nullptr;
		bool hasDescriptor_ = false;
		graphics_backend::CefFrameTextureDesc descriptor_{};
		int32_t callbackCount_ = 0;
		bool verifyCopies_ = false;
		bool omitCopy_ = false;
		int32_t cpuPaintCount_ = 0;
		std::string lastError_;
		Microsoft::WRL::ComPtr<ID3D11Device1> queryDevice_;
		DXGI_ADAPTER_DESC1 queryAdapter_{};
		static constexpr size_t sampleCapacity = 1024;
		size_t nextSample_ = 0;
		std::vector<double> pathMicroseconds_;
	};
}  // namespace cef_webview
