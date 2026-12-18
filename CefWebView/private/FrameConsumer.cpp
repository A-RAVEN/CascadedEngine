#include "FrameConsumer.h"
#include <CRenderBackend.h>
#include <GPUGraph.h>
#include <ThreadManager.h>
#include <include/internal/cef_types_color.h>

#include <cmath>
#include <algorithm>
#include <chrono>

namespace cef_webview
{
	namespace
	{
		double NowMicroseconds()
		{
			using Clock = std::chrono::steady_clock;
			return std::chrono::duration<double, std::micro>(Clock::now().time_since_epoch()).count();
		}
	}

	bool FrameConsumer::Initialize(graphics_backend::CRenderBackend* backend,
	                               castl::shared_ptr<thread_management::TaskScheduler> scheduler)
	{
		Release();
		if (!backend || !scheduler) return false;
		backend_ = backend;
		capabilities_ = graphics_backend::QueryExternalTextures(*backend);
		scheduler_ = std::move(scheduler);
		return true;
	}

	void FrameConsumer::Release()
	{
		target_.reset();
		scheduler_.reset();
		descriptor_ = {};
		backend_ = nullptr;
		capabilities_ = {};
	}

	bool FrameConsumer::OnAcceleratedPaint(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth,
	                                       uint32_t codedHeight, ICefFrameRecorder* recorder, std::string& error)
	{
		using namespace graphics_backend;
		++callbackCount_;
		const double start = NowMicroseconds();
		if (!backend_ || !sharedHandle)
		{
			error = !backend_ ? "E_CEF_NO_RENDERER" : "E_CEF_NULL_HANDLE";
			return false;
		}
		if (cefFormat != CEF_COLOR_TYPE_BGRA_8888 && cefFormat != CEF_COLOR_TYPE_RGBA_8888)
		{
			error = "E_CEF_TEXTURE_DESC: unsupported color type " + std::to_string(cefFormat);
			return false;
		}
		if (!codedWidth || !codedHeight)
		{
			error = "E_CEF_TEXTURE_DESC: empty coded size";
			return false;
		}
		ExternalTextureSource source;
		source.handle = reinterpret_cast<uint64_t>(sharedHandle);
		source.adapterLuid = capabilities_.adapterLuid;
		source.width = codedWidth;
		source.height = codedHeight;
		source.format = cefFormat == CEF_COLOR_TYPE_BGRA_8888 ?
			ETextureFormat::E_B8G8R8A8_UNORM : ETextureFormat::E_R8G8B8A8_UNORM;
		auto desc = GPUTextureDescriptor::Create(source.width, source.height, source.format);
		auto candidate = target_;
		if (!candidate || candidate->GetDescriptor() != desc)
		{
			candidate = backend_->CreateGPUTexture(desc, ETextureAccessType::eSampled |
				ETextureAccessType::eTransferDst | ETextureAccessType::eTransferSrc);
			if (!candidate)
			{
				error = "E_CEF_TARGET_ALLOC";
				return false;
			}
			candidate->SetName("WebPanelFrame");
		}
		ExternalTextureBorrow borrow(source);
		auto graph = castl::make_shared<GPUGraph>();
		ImageHandle target(candidate);
		if (recorder)
		{
			if (!recorder->Record(callbackCount_, *graph, borrow, source, target, error)) return false;
		}
		else
			CopyExternalTexture(*graph, borrow, target);

		auto result = ExecuteGraphTracked(*backend_, scheduler_.get(), graph);
		if (!result.IsComplete())
		{
			error = "E_CEF_COPY: graph status=" + std::to_string(static_cast<int>(result.status)) +
			        " error=" + std::to_string(static_cast<int>(result.error));
			return false;
		}
		if (recorder && !recorder->Verify(target, error)) return false;
		target_ = std::move(candidate);
		descriptor_ = {codedWidth, codedHeight, capabilities_.vendorId, capabilities_.deviceId};
		const double elapsed = NowMicroseconds() - start;
		if (pathMicroseconds_.size() < sampleCapacity)
			pathMicroseconds_.push_back(elapsed);
		else
			pathMicroseconds_[nextSample_] = elapsed;
		nextSample_ = (nextSample_ + 1) % sampleCapacity;
		return true;
	}

	void FrameConsumer::OnCpuPaint()
	{
		++cpuPaintCount_;
	}

	uint64_t FrameConsumer::p95_microseconds() const
	{
		if (pathMicroseconds_.empty())
		{
			return 0;
		}
		std::vector<double> values = pathMicroseconds_;

		size_t index = static_cast<size_t>(std::ceil(0.95 * static_cast<double>(values.size()))) - 1;
		std::nth_element(values.begin(), values.begin() + index, values.end());
		return static_cast<uint64_t>(values[index]);
	}
}  // namespace cef_webview
