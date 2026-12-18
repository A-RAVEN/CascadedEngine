#include "FrameConsumer.h"

#include <d3d11_1.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace cef_webview
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

		double NowMicroseconds()
		{
			using Clock = std::chrono::steady_clock;
			return std::chrono::duration<double, std::micro>(Clock::now().time_since_epoch()).count();
		}

		std::string FormatHResult(HRESULT value)
		{
			char buffer[24] = {};
			std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned int>(value));
			return buffer;
		}

		bool IsSupportedFormat(DXGI_FORMAT format)
		{
			return format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM;
		}

		struct D3D11OpenResult
		{
			ComPtr<ID3D11Texture2D> texture;
			DXGI_ADAPTER_DESC1 adapterDesc{};
			bool hasAdapter = false;
		};

		// 逐个适配器试 OpenSharedResource1：成功的那张卡就是 CEF 纹理真正落的位置。
		bool OpenD3D11SharedTexture(HANDLE handle, D3D11OpenResult& out, std::string& error,
		                            ComPtr<ID3D11Device1>& cached, DXGI_ADAPTER_DESC1& adapterDesc)
		{
			if (cached)
			{
				if (SUCCEEDED(cached->OpenSharedResource1(handle, IID_PPV_ARGS(&out.texture))))
				{
					out.adapterDesc = adapterDesc;
					out.hasAdapter = true;
					return true;
				}
				cached.Reset();
			}
			ComPtr<IDXGIFactory1> factory;
			HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
			if (FAILED(hr))
			{
				error = "CreateDXGIFactory1 失败：" + FormatHResult(hr);
				return false;
			}
			std::string lastFailure = "没有枚举到适配器";
			for (UINT index = 0;; ++index)
			{
				ComPtr<IDXGIAdapter1> adapter;
				if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND)
				{
					break;
				}
				if (adapter == nullptr)
				{
					break;
				}
				ComPtr<ID3D11Device> device;
				ComPtr<ID3D11DeviceContext> context;
				UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
				Log("CEF descriptor device create adapter=%u", index);
				hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, nullptr, 0,
				                       D3D11_SDK_VERSION, &device, nullptr, &context);
				if (FAILED(hr) || device == nullptr)
				{
					lastFailure = "D3D11CreateDevice 失败（适配器 #" + std::to_string(index) + "）：" +
					              FormatHResult(hr);
					continue;
				}
				ComPtr<ID3D11Device1> device1;
				if (FAILED(device.As(&device1)) || device1 == nullptr)
				{
					lastFailure = "ID3D11Device1 取不到（适配器 #" + std::to_string(index) + "）";
					continue;
				}
				ComPtr<ID3D11Texture2D> texture;
				hr = device1->OpenSharedResource1(handle, IID_PPV_ARGS(&texture));
				if (FAILED(hr) || texture == nullptr)
				{
					lastFailure = "OpenSharedResource1 失败（适配器 #" + std::to_string(index) + "）：" +
					              FormatHResult(hr);
					continue;
				}
				DXGI_ADAPTER_DESC1 desc{};
				if (SUCCEEDED(adapter->GetDesc1(&desc)))
				{
					adapterDesc = desc;
					cached = device1;
					out.adapterDesc = desc;
					out.hasAdapter = true;
				}
				out.texture = texture;
				return true;
			}
			error = "所有适配器都打不开 CEF 共享句柄（最后一次：" + lastFailure + "）";
			return false;
		}
	}  // namespace

	bool FrameConsumer::EnsureDescriptor(HANDLE sharedHandle, uint32_t codedWidth, uint32_t codedHeight,
	                                     std::string& error)
	{
		D3D11OpenResult opened;
		if (!OpenD3D11SharedTexture(sharedHandle, opened, error, queryDevice_, queryAdapter_))
		{
			return false;
		}
		D3D11_TEXTURE2D_DESC desc{};
		opened.texture->GetDesc(&desc);
		ComPtr<IDXGIKeyedMutex> keyedMutex;
		const HRESULT keyedHr = opened.texture.As(&keyedMutex);

		descriptor_ = {};
		descriptor_.width = desc.Width;
		descriptor_.height = desc.Height;
		descriptor_.dxgiFormat = static_cast<int32_t>(desc.Format);
		descriptor_.mipLevels = desc.MipLevels;
		descriptor_.arraySize = desc.ArraySize;
		descriptor_.sampleCount = desc.SampleDesc.Count;
		descriptor_.miscFlags = desc.MiscFlags;
		if (opened.hasAdapter)
		{
			descriptor_.adapterVendorId = opened.adapterDesc.VendorId;
			descriptor_.adapterDeviceId = opened.adapterDesc.DeviceId;
			descriptor_.adapterLuid = (static_cast<uint64_t>(opened.adapterDesc.AdapterLuid.HighPart) << 32) |
			                          opened.adapterDesc.AdapterLuid.LowPart;
		}
		hasDescriptor_ = false;

		Log("首帧共享纹理：ID3D11Texture2D::GetDesc() width=%u height=%u format=%d mipLevels=%u arraySize=%u "
		    "sampleCount=%u miscFlags=0x%08X",
		    desc.Width, desc.Height, static_cast<int>(desc.Format), desc.MipLevels, desc.ArraySize,
		    desc.SampleDesc.Count, desc.MiscFlags);
		Log("MISC_SHARED_NTHANDLE=%s；QueryInterface(IDXGIKeyedMutex)=%s", (desc.MiscFlags & D3D11_RESOURCE_MISC_SHARED_NTHANDLE) ? "已置位" : "未置位",
		    SUCCEEDED(keyedHr) ? "有" : "空");
		if (opened.hasAdapter)
		{
			Log("CEF 纹理所在适配器：vendor=0x%04X device=0x%04X LUID=%016llX", descriptor_.adapterVendorId,
			    descriptor_.adapterDeviceId, static_cast<unsigned long long>(descriptor_.adapterLuid));
		}
		// 适配器一致性（spec：两侧 vendor/device id 相等）：CEF 的 --gpu-vendor-id/--gpu-device-id
		// 用的是后端设备那张卡；纹理真正落的那张也必须相同，否则后续 OpenSharedHandle/导入会失败或错卡。
		uint32_t sinkVendor = 0;
		uint32_t sinkDevice = 0;
		if (sink_ != nullptr && sink_->GetAdapterIds(&sinkVendor, &sinkDevice) && opened.hasAdapter)
		{
			Log("后端适配器 vendor=0x%04X device=0x%04X；CEF 纹理适配器 vendor=0x%04X device=0x%04X；两侧 %s",
			    sinkVendor, sinkDevice, descriptor_.adapterVendorId, descriptor_.adapterDeviceId,
			    (sinkVendor == descriptor_.adapterVendorId && sinkDevice == descriptor_.adapterDeviceId) ? "相等"
			                                                                                            : "不等");
			if (sinkVendor != descriptor_.adapterVendorId || sinkDevice != descriptor_.adapterDeviceId)
			{
				error = "E_CEF_ADAPTER_MISMATCH：CEF 纹理适配器（vendor=0x" + FormatHResult(descriptor_.adapterVendorId) +
				        " device=0x" + FormatHResult(descriptor_.adapterDeviceId) + "）与后端设备（vendor=0x" +
				        FormatHResult(sinkVendor) + " device=0x" + FormatHResult(sinkDevice) + "）不一致";
				return false;
			}
		}
		if (codedWidth != 0 && desc.Width != codedWidth)
		{
			error = "E_CEF_TEXTURE_DESC：纹理宽 " + std::to_string(desc.Width) + " 与 coded_size.width " +
			        std::to_string(codedWidth) + " 不符";
			return false;
		}
		if (codedHeight != 0 && desc.Height != codedHeight)
		{
			error = "E_CEF_TEXTURE_DESC：纹理高 " + std::to_string(desc.Height) + " 与 coded_size.height " +
			        std::to_string(codedHeight) + " 不符";
			return false;
		}
		if (!opened.hasAdapter)
		{
			error = "E_CEF_ADAPTER: failed to identify source";
			return false;
		}
		if (!Validate(error))
		{
			// 失败帧在下一回调重试：置回“无描述”让下一帧重开句柄，而不是拿一张无效描述一直喂后端。
			hasDescriptor_ = false;
			return false;
		}
		return true;
	}

	bool FrameConsumer::Validate(std::string& error) const
	{
		if (descriptor_.width == 0 || descriptor_.height == 0)
		{
			error = "E_CEF_TEXTURE_DESC：尺寸为 0";
			return false;
		}
		if (!IsSupportedFormat(static_cast<DXGI_FORMAT>(descriptor_.dxgiFormat)))
		{
			error = "E_CEF_TEXTURE_DESC：格式不是 B8G8R8A8_UNORM/R8G8B8A8_UNORM（实际 DXGI_FORMAT=" +
			        std::to_string(descriptor_.dxgiFormat) + "）";
			return false;
		}
		if (descriptor_.mipLevels != 1)
		{
			error = "E_CEF_TEXTURE_DESC：MipLevels=" + std::to_string(descriptor_.mipLevels) + "（要求 1）";
			return false;
		}
		if (descriptor_.arraySize != 1)
		{
			error = "E_CEF_TEXTURE_DESC：ArraySize=" + std::to_string(descriptor_.arraySize) + "（要求 1）";
			return false;
		}
		if (descriptor_.sampleCount != 1)
		{
			error = "E_CEF_TEXTURE_DESC：SampleDesc.Count=" + std::to_string(descriptor_.sampleCount) + "（要求 1）";
			return false;
		}
		return true;
	}

	bool FrameConsumer::OnAcceleratedPaint(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth,
	                                       uint32_t codedHeight, std::string& error)
	{
		++callbackCount_;
		if (callbackCount_ == 1)
			verifyCopies_ = EnvText("CASCADED_CEF_VERIFY_COPY") == "1";
		if (verifyCopies_ && callbackCount_ == 45)
		{
			auto const gate = EnvText(kGateVariable);
			omitCopy_ = gate == "stale-frame";
			if (gate == "fail-frame")
			{
				error = lastError_ = "E_CEF_INJECTED_COPY";
				return false;
			}
		}
		const double start = NowMicroseconds();
		if (sink_ == nullptr)
		{
			error = "E_CEF_NO_SINK：后端没有登记 CEF 帧落点";
			lastError_ = error;
			return false;
		}
		if (sharedHandle == nullptr)
		{
			error = "E_CEF_NULL_HANDLE：OnAcceleratedPaint 的共享句柄为空";
			lastError_ = error;
			return false;
		}
		// 视图尺寸跟随面板内容区（3.3）：CEF 在 WasResized 后交出的共享纹理尺寸会变，描述必须重读；
		// 只读一次首帧描述会让后端拿旧宽高去开新尺寸的句柄（D3D12 侧直接报“源尺寸与描述不符”）。
		// 注意 `EnsureDescriptor` 会清空 descriptor_（cefColorType 回到 -1），所以颜色类型要在它之后补回；
		// 否则“-1 != cefFormat”每帧都成立，会每帧重开一次 D3D11 设备（实测：60 次/秒的设备创建/销毁
		// 在 NVIDIA 驱动的销毁路径里卡死主线程，never returns）。
		const bool codedSizeChanged =
			(codedWidth != 0 && descriptor_.width != codedWidth) ||
			(codedHeight != 0 && descriptor_.height != codedHeight);
		if (sink_->ReadsSourceDescriptor())
		{
			descriptor_ = {};
			descriptor_.width = codedWidth;
			descriptor_.height = codedHeight;
			descriptor_.cefColorType = cefFormat;
		}
		else if (!hasDescriptor_ || codedSizeChanged || descriptor_.cefColorType != cefFormat)
		{
			const uint32_t previousWidth = descriptor_.width;
			const uint32_t previousHeight = descriptor_.height;
			const int32_t previousFormat = descriptor_.cefColorType;
			std::string descError;
			if (!EnsureDescriptor(sharedHandle, codedWidth, codedHeight, descError))
			{
				error = descError;
				lastError_ = error;
				return false;
			}
			descriptor_.cefColorType = cefFormat;
			if (previousWidth != 0 || previousHeight != 0)
			{
				Log("CEF 帧描述更新：%ux%u fmt=%d → %ux%u fmt=%d", previousWidth, previousHeight, previousFormat,
				    descriptor_.width, descriptor_.height, descriptor_.cefColorType);
			}
		}
		graphics_backend::CefFrameCopyProbe probe{omitCopy_};
		char sinkError[1024] = {};
		if (!sink_->CopyFrame(reinterpret_cast<uint64_t>(sharedHandle), descriptor_, verifyCopies_ ? &probe : nullptr, sinkError,
		                      static_cast<uint32_t>(sizeof(sinkError))))
		{
			error = std::string("E_CEF_COPY：") + (sinkError[0] != '\0' ? sinkError : "后端未给原因");
			lastError_ = error;
			return false;
		}
		if (verifyCopies_ && !probe.matched)
		{
			omitCopy_ = false;
			error = "E_CEF_STALE_FRAME: source and target barcode rows differ";
			lastError_ = error;
			return false;
		}
		if (verifyCopies_ && callbackCount_ == 120 && lastError_.empty()) Log("CEF verified 120 consecutive source/target rows");
		hasDescriptor_ = true;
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
