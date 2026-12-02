#pragma once
// 帧消费者（从 cef-accelerated-osr-spike 的 FrameConsumer 提炼的产品化窄面）：
// CEF 的 OnAcceleratedPaint → 用 D3D11 打开共享句柄读**真实描述**（格式/尺寸/misc/适配器）→
// 校验 → 交给后端 sink 在引擎设备上拷进 pooled 目标纹理 → 统计回调数与回调内耗时。
//
// 为什么描述要由 CefWebView 读：sink 只拿到 HANDLE；CEF 的 cef_color_type_t 不是 DXGI 格式，
// 而目标纹理的格式必须以真实 D3D11 描述为准（spike 1.1 实测：format=87 = B8G8R8A8_UNORM）。
// 适配器一致性（spec：两侧 vendor/device id 相等）也在这里核对：打开成功的那个 D3D11 设备所在
// 适配器就是 CEF 纹理真正落的那张卡。

#include "CefCommon.h"
#include <CefWebView/ICefFrameSink.h>

#include <cstdint>
#include <string>
#include <vector>

namespace cef_webview
{
	class FrameConsumer
	{
	public:
		void SetSink(graphics_backend::ICefFrameSink* sink) { sink_ = sink; }
		graphics_backend::ICefFrameSink* Sink() const { return sink_; }

		// 返回 true = 本帧成功进了后端纹理；false 时 error 为点名原因（调用方补帧号）。
		bool OnAcceleratedPaint(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth, uint32_t codedHeight,
		                        std::string& error);
		void OnCpuPaint();

		int32_t frame_count() const { return frameCount_; }
		int32_t callback_count() const { return callbackCount_; }
		int32_t cpu_paint_count() const { return cpuPaintCount_; }
		uint64_t p95_microseconds() const;
		int32_t last_frame_index() const { return lastFrameIndex_; }
		bool has_descriptor() const { return hasDescriptor_; }
		graphics_backend::CefFrameTextureDesc const& descriptor() const { return descriptor_; }
		std::string const& last_error() const { return lastError_; }

	private:
		bool EnsureDescriptor(HANDLE sharedHandle, uint32_t codedWidth, uint32_t codedHeight, std::string& error);
		bool Validate(std::string& error) const;

		graphics_backend::ICefFrameSink* sink_ = nullptr;
		bool hasDescriptor_ = false;
		graphics_backend::CefFrameTextureDesc descriptor_{};
		int32_t frameCount_ = 0;
		int32_t callbackCount_ = 0;
		int32_t cpuPaintCount_ = 0;
		int32_t lastFrameIndex_ = 0;
		std::string lastError_;
		std::vector<double> pathMicroseconds_;
	};
}  // namespace cef_webview
