#pragma once
// 6.2 前端回归：用本机 WebView2 运行时现渲基准并落盘 PNG（不依赖 TestImGuiAssetBrowser）。

#include <string>

namespace cef_spike {

struct WebView2CaptureResult {
    bool ok = false;
    std::wstring browserVersion;
    std::string error;
};

bool CaptureWebView2Page(const std::wstring& url, const std::wstring& pngPath, const std::wstring& userDataDir,
                         WebView2CaptureResult& result);

}  // namespace cef_spike
