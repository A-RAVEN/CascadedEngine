#pragma once
// The graph verifies the shared resource before the panel publishes a frame.
#include "CefCommon.h"
#include <CefWebView/ICefFrameRecorder.h>
#include <ExternalTexture.h>
#include <GPUTexture.h>

namespace graphics_backend { class CRenderBackend; }
namespace thread_management { class TaskScheduler; }

#include <cstdint>
#include <string>
#include <vector>

namespace cef_webview
{
	struct FrameDescriptor
	{
		uint32_t width{}, height{};
		uint32_t adapterVendorId{}, adapterDeviceId{};
	};

	class FrameConsumer
	{
	public:
		bool Initialize(graphics_backend::CRenderBackend* backend, castl::shared_ptr<thread_management::TaskScheduler> scheduler);
		void Release();
		auto const& capabilities() const { return capabilities_; }
		auto const& target() const { return target_; }

		// 返回 true = 本帧成功进了后端纹理；false 时 error 为点名原因（调用方补帧号）。
		bool OnAcceleratedPaint(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth, uint32_t codedHeight,
		                        ICefFrameRecorder* recorder, std::string& error);
		void OnCpuPaint();

		int32_t callback_count() const { return callbackCount_; }
		int32_t cpu_paint_count() const { return cpuPaintCount_; }
		uint64_t p95_microseconds() const;
		FrameDescriptor const& descriptor() const { return descriptor_; }

	private:
		graphics_backend::CRenderBackend* backend_{};
		graphics_backend::ExternalTextureCapabilities capabilities_{};
		castl::shared_ptr<thread_management::TaskScheduler> scheduler_;
		castl::shared_ptr<graphics_backend::GPUTexture> target_;
		FrameDescriptor descriptor_{};
		int32_t callbackCount_ = 0;
		int32_t cpuPaintCount_ = 0;
		static constexpr size_t sampleCapacity = 1024;
		size_t nextSample_ = 0;
		std::vector<double> pathMicroseconds_;
	};
}  // namespace cef_webview
