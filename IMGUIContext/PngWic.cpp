// editor-agent-control 1.2：WIC PNG 编解码的产品化实现（先例 `Test/CefOsrSpike/png_wic.cpp`）。
#include "IMGUIContext/PngWic.h"

#include <windows.h>
#include <wincodec.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <cstring>

namespace imgui_display
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

		std::string HResultText(HRESULT result)
		{
			char text[32] = {};
			std::snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned int>(result));
			return std::string(text);
		}

		std::string WideToUtf8(std::wstring const& text)
		{
			if (text.empty())
			{
				return std::string();
			}
			int const bytes = ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr,
				0, nullptr, nullptr);
			if (bytes <= 0)
			{
				return std::string();
			}
			std::string result(static_cast<size_t>(bytes), '\0');
			::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), bytes,
				nullptr, nullptr);
			return result;
		}

		/// WIC 工厂的 COM 初始化收尾（与调用方的 COM 状态配对：我们自己初始化过才 uninit）。
		struct ComScope
		{
			bool owns = false;
			HRESULT result = E_FAIL;
			ComScope()
			{
				result = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
				// S_OK / S_FALSE = 本次初始化成功（S_FALSE 表示已经初始化过，仍要配对 CoUninitialize）；
				// RPC_E_CHANGED_MODE = 本线程已用别的套间初始化过，可直接用 WIC，不需要也不允许再 uninit。
				owns = SUCCEEDED(result);
			}
			~ComScope()
			{
				if (owns)
				{
					::CoUninitialize();
				}
			}
		};

		bool CreateWicFactory(ComPtr<IWICImagingFactory>& factory, std::string* error)
		{
			HRESULT const result =
				::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
			if (FAILED(result) || factory == nullptr)
			{
				*error = "创建 WIC 工厂失败：" + HResultText(result);
				return false;
			}
			return true;
		}
	}

	bool DecodePngRgba(std::wstring const& path, uint32_t* width, uint32_t* height, std::vector<uint8_t>* rgba,
		std::string* error)
	{
		if (width == nullptr || height == nullptr || rgba == nullptr)
		{
			*error = "PNG 解码参数为空";
			return false;
		}
		rgba->clear();
		ComScope com;
		ComPtr<IWICImagingFactory> factory;
		if (!CreateWicFactory(factory, error))
		{
			return false;
		}
		ComPtr<IWICBitmapDecoder> decoder;
		HRESULT result = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
			WICDecodeMetadataCacheOnLoad, &decoder);
		if (FAILED(result) || decoder == nullptr)
		{
			*error = "WIC 打开 PNG 失败（" + WideToUtf8(path) + "）：" + HResultText(result);
			return false;
		}
		ComPtr<IWICBitmapFrameDecode> frame;
		result = decoder->GetFrame(0, &frame);
		if (FAILED(result) || frame == nullptr)
		{
			*error = "WIC 取 PNG 第一帧失败：" + HResultText(result);
			return false;
		}
		UINT pixelWidth = 0;
		UINT pixelHeight = 0;
		result = frame->GetSize(&pixelWidth, &pixelHeight);
		if (FAILED(result) || pixelWidth == 0 || pixelHeight == 0)
		{
			*error = "WIC 读 PNG 尺寸失败：" + HResultText(result);
			return false;
		}
		ComPtr<IWICFormatConverter> converter;
		result = factory->CreateFormatConverter(&converter);
		if (FAILED(result) || converter == nullptr)
		{
			*error = "WIC 创建格式转换器失败：" + HResultText(result);
			return false;
		}
		result = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr,
			0.0, WICBitmapPaletteTypeCustom);
		if (FAILED(result))
		{
			*error = "WIC 转换到 32bppBGRA 失败：" + HResultText(result);
			return false;
		}
		size_t const rowBytes = static_cast<size_t>(pixelWidth) * 4ull;
		std::vector<uint8_t> bgra(rowBytes * pixelHeight);
		result = converter->CopyPixels(nullptr, static_cast<UINT>(rowBytes), static_cast<UINT>(bgra.size()),
			bgra.data());
		if (FAILED(result))
		{
			*error = "WIC CopyPixels 失败：" + HResultText(result);
			return false;
		}
		rgba->resize(bgra.size());
		for (size_t index = 0; index < bgra.size(); index += 4)
		{
			(*rgba)[index + 0] = bgra[index + 2];
			(*rgba)[index + 1] = bgra[index + 1];
			(*rgba)[index + 2] = bgra[index + 0];
			(*rgba)[index + 3] = bgra[index + 3];
		}
		*width = pixelWidth;
		*height = pixelHeight;
		return true;
	}

	namespace
	{
		bool EncodePng(std::wstring const& path, uint32_t width, uint32_t height, uint8_t const* rgba,
			std::string* error)
		{
			if (rgba == nullptr || width == 0 || height == 0)
			{
				*error = "PNG 编码参数为空";
				return false;
			}
			ComScope com;
			ComPtr<IWICImagingFactory> factory;
			if (!CreateWicFactory(factory, error))
			{
				return false;
			}
			ComPtr<IWICBitmapEncoder> encoder;
			HRESULT result = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
			if (FAILED(result) || encoder == nullptr)
			{
				*error = "WIC 创建 PNG 编码器失败：" + HResultText(result);
				return false;
			}
			ComPtr<IStream> stream;
			result = ::SHCreateStreamOnFileEx(path.c_str(), STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE,
				FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream);
			if (FAILED(result) || stream == nullptr)
			{
				*error = "创建 PNG 输出流失败（" + WideToUtf8(path) + "）：" + HResultText(result);
				return false;
			}
			result = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
			if (FAILED(result))
			{
				*error = "WIC 编码器 Initialize 失败：" + HResultText(result);
				return false;
			}
			ComPtr<IWICBitmapFrameEncode> frame;
			ComPtr<IPropertyBag2> properties;
			result = encoder->CreateNewFrame(&frame, &properties);
			if (FAILED(result) || frame == nullptr)
			{
				*error = "WIC CreateNewFrame 失败：" + HResultText(result);
				return false;
			}
			result = frame->Initialize(properties.Get());
			if (FAILED(result))
			{
				*error = "WIC 帧 Initialize 失败：" + HResultText(result);
				return false;
			}
			result = frame->SetSize(width, height);
			if (FAILED(result))
			{
				*error = "WIC SetSize 失败：" + HResultText(result);
				return false;
			}
			WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppBGRA;
			result = frame->SetPixelFormat(&pixelFormat);
			if (FAILED(result))
			{
				*error = "WIC SetPixelFormat 失败：" + HResultText(result);
				return false;
			}
			size_t const pixelCount = static_cast<size_t>(width) * height;
			if (!::IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppBGRA) &&
				!::IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppPBGRA))
			{
				*error = "WIC PNG 编码器返回了不支持的像素格式（既不是 32bppBGRA 也不是 32bppPBGRA）";
				return false;
			}
			// RGBA → BGRA：通道序在编码这一步处理，写进 PNG 的仍是 RGBA（PNG 的通道序由解码器还原）。
			std::vector<uint8_t> bgra(pixelCount * 4ull);
			for (size_t index = 0; index < pixelCount; ++index)
			{
				bgra[index * 4 + 0] = rgba[index * 4 + 2];
				bgra[index * 4 + 1] = rgba[index * 4 + 1];
				bgra[index * 4 + 2] = rgba[index * 4 + 0];
				bgra[index * 4 + 3] = rgba[index * 4 + 3];
			}
			result = frame->WritePixels(height, width * 4, static_cast<UINT>(bgra.size()), bgra.data());
			if (FAILED(result))
			{
				*error = "WIC WritePixels 失败：" + HResultText(result);
				return false;
			}
			result = frame->Commit();
			if (FAILED(result))
			{
				*error = "WIC 帧 Commit 失败：" + HResultText(result);
				return false;
			}
			result = encoder->Commit();
			if (FAILED(result))
			{
				*error = "WIC 编码器 Commit 失败：" + HResultText(result);
				return false;
			}
			return true;
		}
	}

	bool EncodePngWithVerification(std::wstring const& path, uint32_t width, uint32_t height, uint8_t const* rgba,
		std::string* error)
	{
		if (!EncodePng(path, width, height, rgba, error))
		{
			return false;
		}
		// 往返自校验：解码回来逐字节比对（PNG 无损；不一致 = 编码链某一步错了，必须当场报出来）。
		uint32_t decodedWidth = 0;
		uint32_t decodedHeight = 0;
		std::vector<uint8_t> decoded;
		if (!DecodePngRgba(path, &decodedWidth, &decodedHeight, &decoded, error))
		{
			*error = "PNG 往返自校验失败（解码不回来）：" + *error;
			return false;
		}
		if (decodedWidth != width || decodedHeight != height)
		{
			*error = "PNG 往返自校验失败：尺寸回读为 " + std::to_string(decodedWidth) + "x" +
				std::to_string(decodedHeight) + "，期望 " + std::to_string(width) + "x" + std::to_string(height);
			return false;
		}
		size_t const bytes = static_cast<size_t>(width) * height * 4ull;
		if (decoded.size() != bytes || std::memcmp(decoded.data(), rgba, bytes) != 0)
		{
			size_t firstDiff = bytes;
			for (size_t index = 0; index < bytes && index < decoded.size(); ++index)
			{
				if (decoded[index] != rgba[index])
				{
					firstDiff = index;
					break;
				}
			}
			*error = "PNG 往返自校验失败：逐字节比对不一致（首次差异偏移 " +
				(firstDiff == bytes ? std::string("无") : std::to_string(firstDiff)) + "）";
			return false;
		}
		return true;
	}
}
