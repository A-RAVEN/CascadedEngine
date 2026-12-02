#pragma once
// WIC PNG 编解码与 CEF/WebView2 静态帧比对（6.2）。

#include "probe_common.h"

#include <cstdint>
#include <string>
#include <vector>

namespace cef_spike {

struct ImageRgba {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels;  // 每像素 R,G,B,A，紧凑排列
};

bool DecodePng(const std::wstring& path, ImageRgba& image, std::string& error);
bool EncodePng(const std::wstring& path, uint32_t width, uint32_t height, const uint8_t* rgba, std::string& error);
bool SaveFrameAsPng(const std::wstring& path, const FramePixels& frame, std::string& error);

struct ImageDiff {
    size_t differentPixels = 0;
    double differentRatio = 0.0;
    size_t textRegionDifferentPixels = 0;
    double textRegionDifferentRatio = 0.0;
    size_t textRegionPixels = 0;
    ImageRgba diffImage;
};

// 逐像素比较（RGB 三通道，忽略 alpha）；diffImage 里不同的像素标红、相同的压暗。
bool CompareImages(const ImageRgba& left, const ImageRgba& right, ImageDiff& diff, std::string& error);

Rgb SampleRgba(const ImageRgba& image, int x, int y);

}  // namespace cef_spike
