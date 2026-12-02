#include "png_wic.h"

#include <wincodec.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace cef_spike {

namespace {

using Microsoft::WRL::ComPtr;

bool CreateWicFactory(ComPtr<IWICImagingFactory>& factory, std::string& error) {
    const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&factory));
    if (FAILED(hr) || factory == nullptr) {
        error = "创建 WIC 工厂失败：" + HResultString(hr);
        return false;
    }
    return true;
}

bool IsSampleNeighborhood(int x, int y) {
    for (const SamplePoint& point : kSamplePoints) {
        if (std::abs(x - point.x) <= 8 && std::abs(y - point.y) <= 8) {
            return true;
        }
    }
    return false;
}

bool IsCornerBlock(int x, int y) {
    const bool left = x < 160;
    const bool right = x >= static_cast<int>(kWidth) - 160;
    const bool top = y < 160;
    const bool bottom = y >= static_cast<int>(kHeight) - 160;
    return (left && top) || (right && top) || (left && bottom) || (right && bottom);
}

}  // namespace

bool DecodePng(const std::wstring& path, ImageRgba& image, std::string& error) {
    image = {};
    ComPtr<IWICImagingFactory> factory;
    if (!CreateWicFactory(factory, error)) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                    WICDecodeMetadataCacheOnLoad, &decoder);
    if (FAILED(hr) || decoder == nullptr) {
        error = "WIC 打开 PNG 失败（" + WideToUtf8(path) + "）：" + HResultString(hr);
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr) || frame == nullptr) {
        error = "WIC 取 PNG 第一帧失败：" + HResultString(hr);
        return false;
    }
    UINT width = 0;
    UINT height = 0;
    hr = frame->GetSize(&width, &height);
    if (FAILED(hr) || width == 0 || height == 0) {
        error = "WIC 读 PNG 尺寸失败：" + HResultString(hr);
        return false;
    }
    ComPtr<IWICFormatConverter> converter;
    hr = factory->CreateFormatConverter(&converter);
    if (FAILED(hr) || converter == nullptr) {
        error = "WIC 创建格式转换器失败：" + HResultString(hr);
        return false;
    }
    hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                               WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) {
        error = "WIC 转换到 32bppBGRA 失败：" + HResultString(hr);
        return false;
    }
    const size_t rowBytes = static_cast<size_t>(width) * 4ull;
    std::vector<uint8_t> bgra(rowBytes * height);
    hr = converter->CopyPixels(nullptr, static_cast<UINT>(rowBytes), static_cast<UINT>(bgra.size()), bgra.data());
    if (FAILED(hr)) {
        error = "WIC CopyPixels 失败：" + HResultString(hr);
        return false;
    }

    image.width = width;
    image.height = height;
    image.pixels.resize(rowBytes * height);
    for (size_t i = 0; i < bgra.size(); i += 4) {
        image.pixels[i + 0] = bgra[i + 2];
        image.pixels[i + 1] = bgra[i + 1];
        image.pixels[i + 2] = bgra[i + 0];
        image.pixels[i + 3] = bgra[i + 3];
    }
    return true;
}

bool EncodePng(const std::wstring& path, uint32_t width, uint32_t height, const uint8_t* rgba, std::string& error) {
    if (rgba == nullptr || width == 0 || height == 0) {
        error = "PNG 编码参数为空";
        return false;
    }
    ComPtr<IWICImagingFactory> factory;
    if (!CreateWicFactory(factory, error)) {
        return false;
    }
    ComPtr<IWICBitmapEncoder> encoder;
    HRESULT hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (FAILED(hr) || encoder == nullptr) {
        error = "WIC 创建 PNG 编码器失败：" + HResultString(hr);
        return false;
    }
    ComPtr<IStream> stream;
    hr = SHCreateStreamOnFileEx(path.c_str(), STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, FILE_ATTRIBUTE_NORMAL,
                                TRUE, nullptr, &stream);
    if (FAILED(hr) || stream == nullptr) {
        error = "创建 PNG 输出流失败（" + WideToUtf8(path) + "）：" + HResultString(hr);
        return false;
    }
    hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (FAILED(hr)) {
        error = "WIC 编码器 Initialize 失败：" + HResultString(hr);
        return false;
    }
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    hr = encoder->CreateNewFrame(&frame, &properties);
    if (FAILED(hr) || frame == nullptr) {
        error = "WIC CreateNewFrame 失败：" + HResultString(hr);
        return false;
    }
    hr = frame->Initialize(properties.Get());
    if (FAILED(hr)) {
        error = "WIC 帧 Initialize 失败：" + HResultString(hr);
        return false;
    }
    hr = frame->SetSize(width, height);
    if (FAILED(hr)) {
        error = "WIC SetSize 失败：" + HResultString(hr);
        return false;
    }
    WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppBGRA;
    hr = frame->SetPixelFormat(&pixelFormat);
    if (FAILED(hr)) {
        error = "WIC SetPixelFormat 失败：" + HResultString(hr);
        return false;
    }

    const size_t pixelCount = static_cast<size_t>(width) * height;
    if (IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppBGRA) ||
        IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppPBGRA)) {
        std::vector<uint8_t> bgra(pixelCount * 4ull);
        for (size_t i = 0; i < pixelCount; ++i) {
            bgra[i * 4 + 0] = rgba[i * 4 + 2];
            bgra[i * 4 + 1] = rgba[i * 4 + 1];
            bgra[i * 4 + 2] = rgba[i * 4 + 0];
            bgra[i * 4 + 3] = rgba[i * 4 + 3];
        }
        const UINT stride = width * 4;
        hr = frame->WritePixels(height, stride, static_cast<UINT>(bgra.size()), bgra.data());
    } else if (IsEqualGUID(pixelFormat, GUID_WICPixelFormat24bppBGR)) {
        const size_t stride = static_cast<size_t>(width) * 3ull;
        std::vector<uint8_t> bgr(stride * height);
        for (size_t i = 0; i < pixelCount; ++i) {
            bgr[i * 3 + 0] = rgba[i * 4 + 2];
            bgr[i * 3 + 1] = rgba[i * 4 + 1];
            bgr[i * 3 + 2] = rgba[i * 4 + 0];
        }
        hr = frame->WritePixels(height, static_cast<UINT>(stride), static_cast<UINT>(bgr.size()), bgr.data());
    } else {
        error = "WIC PNG 编码器返回了不支持的像素格式";
        return false;
    }
    if (FAILED(hr)) {
        error = "WIC WritePixels 失败：" + HResultString(hr);
        return false;
    }
    hr = frame->Commit();
    if (FAILED(hr)) {
        error = "WIC 帧 Commit 失败：" + HResultString(hr);
        return false;
    }
    hr = encoder->Commit();
    if (FAILED(hr)) {
        error = "WIC 编码器 Commit 失败：" + HResultString(hr);
        return false;
    }
    return true;
}

bool SaveFrameAsPng(const std::wstring& path, const FramePixels& frame, std::string& error) {
    if (frame.Empty()) {
        error = "保存 PNG 时帧像素为空";
        return false;
    }
    std::vector<uint8_t> rgba(static_cast<size_t>(frame.width) * frame.height * 4ull);
    for (size_t i = 0; i < static_cast<size_t>(frame.width) * frame.height; ++i) {
        const uint8_t* source = frame.data.data() + i * 4;
        if (frame.bgra) {
            rgba[i * 4 + 0] = source[2];
            rgba[i * 4 + 1] = source[1];
            rgba[i * 4 + 2] = source[0];
        } else {
            rgba[i * 4 + 0] = source[0];
            rgba[i * 4 + 1] = source[1];
            rgba[i * 4 + 2] = source[2];
        }
        rgba[i * 4 + 3] = 255;
    }
    return EncodePng(path, frame.width, frame.height, rgba.data(), error);
}

bool CompareImages(const ImageRgba& left, const ImageRgba& right, ImageDiff& diff, std::string& error) {
    diff = {};
    if (left.width != right.width || left.height != right.height) {
        error = "比对图尺寸不同：左 " + std::to_string(left.width) + "×" + std::to_string(left.height) + "，右 " +
                std::to_string(right.width) + "×" + std::to_string(right.height);
        return false;
    }
    if (left.pixels.empty() || right.pixels.empty()) {
        error = "比对图像素为空";
        return false;
    }
    diff.diffImage.width = left.width;
    diff.diffImage.height = left.height;
    diff.diffImage.pixels.resize(left.pixels.size());

    size_t different = 0;
    size_t textPixels = 0;
    size_t textDifferent = 0;
    for (uint32_t y = 0; y < left.height; ++y) {
        for (uint32_t x = 0; x < left.width; ++x) {
            const size_t offset = (static_cast<size_t>(y) * left.width + x) * 4ull;
            const uint8_t leftR = left.pixels[offset + 0];
            const uint8_t leftG = left.pixels[offset + 1];
            const uint8_t leftB = left.pixels[offset + 2];
            const uint8_t rightR = right.pixels[offset + 0];
            const uint8_t rightG = right.pixels[offset + 1];
            const uint8_t rightB = right.pixels[offset + 2];
            const bool pixelDiffers = leftR != rightR || leftG != rightG || leftB != rightB;
            if (pixelDiffers) {
                ++different;
            }
            const bool textRegion = !IsSampleNeighborhood(static_cast<int>(x), static_cast<int>(y)) &&
                                    !IsCornerBlock(static_cast<int>(x), static_cast<int>(y));
            if (textRegion) {
                ++textPixels;
                if (pixelDiffers) {
                    ++textDifferent;
                }
            }
            if (pixelDiffers) {
                diff.diffImage.pixels[offset + 0] = 255;
                diff.diffImage.pixels[offset + 1] = 0;
                diff.diffImage.pixels[offset + 2] = 0;
            } else {
                diff.diffImage.pixels[offset + 0] = leftR / 4;
                diff.diffImage.pixels[offset + 1] = leftG / 4;
                diff.diffImage.pixels[offset + 2] = leftB / 4;
            }
            diff.diffImage.pixels[offset + 3] = 255;
        }
    }
    const size_t totalPixels = static_cast<size_t>(left.width) * left.height;
    diff.differentPixels = different;
    diff.differentRatio = totalPixels == 0 ? 0.0 : static_cast<double>(different) / static_cast<double>(totalPixels);
    diff.textRegionPixels = textPixels;
    diff.textRegionDifferentPixels = textDifferent;
    diff.textRegionDifferentRatio =
        textPixels == 0 ? 0.0 : static_cast<double>(textDifferent) / static_cast<double>(textPixels);
    return true;
}

Rgb SampleRgba(const ImageRgba& image, int x, int y) {
    Rgb rgb;
    if (x < 0 || y < 0 || static_cast<uint32_t>(x) >= image.width || static_cast<uint32_t>(y) >= image.height) {
        return rgb;
    }
    const size_t offset = (static_cast<size_t>(y) * image.width + static_cast<size_t>(x)) * 4ull;
    if (offset + 2 >= image.pixels.size()) {
        return rgb;
    }
    rgb.r = image.pixels[offset + 0];
    rgb.g = image.pixels[offset + 1];
    rgb.b = image.pixels[offset + 2];
    return rgb;
}

}  // namespace cef_spike
