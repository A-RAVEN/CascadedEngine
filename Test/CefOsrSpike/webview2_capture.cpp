#include "webview2_capture.h"

#include "probe_common.h"

#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <wrl/event.h>
#include <wrl/implements.h>

#include <cstdio>

namespace cef_spike {

namespace {

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

void PumpMessagesFor(uint32_t milliseconds) {
    const DWORD start = GetTickCount();
    while (GetTickCount() - start < milliseconds) {
        MSG message = {};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(1);
    }
}

bool WaitForEvent(HANDLE eventHandle, uint32_t timeoutMilliseconds) {
    const DWORD start = GetTickCount();
    while (WaitForSingleObject(eventHandle, 0) == WAIT_TIMEOUT) {
        MSG message = {};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (GetTickCount() - start > timeoutMilliseconds) {
            return false;
        }
        Sleep(1);
    }
    return true;
}

std::wstring TakeComString(LPWSTR value) {
    if (value == nullptr) {
        return {};
    }
    std::wstring result(value);
    CoTaskMemFree(value);
    return result;
}

// CEF 初始化/关闭可能改变本线程的 COM 套间状态；WebView2 需要 STA，这里做一次自平衡的 CoInitializeEx。
class ComApartmentScope {
public:
    ComApartmentScope() {
        result_ = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        owned_ = SUCCEEDED(result_);
    }
    ~ComApartmentScope() {
        if (owned_) {
            CoUninitialize();
        }
    }
    bool ok() const { return SUCCEEDED(result_); }

private:
    HRESULT result_ = E_FAIL;
    bool owned_ = false;
};

}  // namespace

bool CaptureWebView2Page(const std::wstring& url, const std::wstring& pngPath, const std::wstring& userDataDir,
                         WebView2CaptureResult& result) {
    result = {};
    ComApartmentScope comScope;
    if (!comScope.ok()) {
        result.error = "WebView2 前 CoInitializeEx(STA) 失败（CEF 可能改过套间状态）";
        return false;
    }
    const std::wstring parent = GetParentDir(pngPath);
    if (!parent.empty() && !EnsureDirectory(parent)) {
        result.error = "无法创建 WebView2 基准图目录：" + WideToUtf8(parent);
        return false;
    }
    if (!EnsureDirectory(userDataDir)) {
        result.error = "无法创建 WebView2 用户数据目录：" + WideToUtf8(userDataDir);
        return false;
    }

    LPWSTR availableVersion = nullptr;
    const HRESULT versionResult = GetAvailableCoreWebView2BrowserVersionString(nullptr, &availableVersion);
    if (FAILED(versionResult) || availableVersion == nullptr) {
        result.error = "本机没有可用的 WebView2 运行时（GetAvailableCoreWebView2BrowserVersionString 返回 " +
                       HResultString(versionResult) + "）";
        return false;
    }
    result.browserVersion = TakeComString(availableVersion);
    Log("[6.2] 本机 WebView2 运行时版本=%s", WideToUtf8(result.browserVersion).c_str());

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const wchar_t* className = L"CefOsrSpikeWebView2Window";
    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = DefWindowProcW;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = className;
    if (RegisterClassExW(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        result.error = "注册 WebView2 宿主窗口类失败";
        return false;
    }
    // 离屏窗口：不置前、不抢焦点；WebView2 需要窗口处于可见（渲染）状态，所以放到屏幕外。
    HWND window = CreateWindowExW(0, className, L"", WS_POPUP, -32000, -32000, static_cast<int>(kWidth),
                                  static_cast<int>(kHeight), nullptr, nullptr, instance, nullptr);
    if (window == nullptr) {
        result.error = "创建 WebView2 宿主窗口失败";
        return false;
    }
    ShowWindow(window, SW_SHOWNOACTIVATE);

    ComPtr<CoreWebView2EnvironmentOptions> options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    if (options == nullptr) {
        DestroyWindow(window);
        result.error = "创建 CoreWebView2EnvironmentOptions 失败";
        return false;
    }
    options->put_AdditionalBrowserArguments(
        L"--force-color-profile=srgb --force-device-scale-factor=1 --lang=zh-CN");

    HANDLE environmentEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE controllerEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE navigationEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE captureEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (environmentEvent == nullptr || controllerEvent == nullptr || navigationEvent == nullptr ||
        captureEvent == nullptr) {
        DestroyWindow(window);
        result.error = "创建 WebView2 等待事件失败";
        return false;
    }

    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webView;
    std::string asyncError;

    const HRESULT environmentResult = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, userDataDir.c_str(), options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [&](HRESULT environmentHr, ICoreWebView2Environment* createdEnvironment) -> HRESULT {
                if (FAILED(environmentHr) || createdEnvironment == nullptr) {
                    asyncError = "创建 WebView2 环境失败：" + HResultString(environmentHr);
                    SetEvent(environmentEvent);
                    return S_OK;
                }
                environment = createdEnvironment;
                LPWSTR version = nullptr;
                if (SUCCEEDED(environment->get_BrowserVersionString(&version)) && version != nullptr) {
                    result.browserVersion = TakeComString(version);
                }
                const HRESULT controllerResult = environment->CreateCoreWebView2Controller(
                    window,
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                        [&](HRESULT controllerHr, ICoreWebView2Controller* createdController) -> HRESULT {
                            if (FAILED(controllerHr) || createdController == nullptr) {
                                asyncError = "创建 WebView2 控制器失败：" + HResultString(controllerHr);
                                SetEvent(controllerEvent);
                                return S_OK;
                            }
                            controller = createdController;
                            RECT bounds = {0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight)};
                            controller->put_Bounds(bounds);
                            controller->put_IsVisible(TRUE);
                            const HRESULT webViewResult = controller->get_CoreWebView2(&webView);
                            if (FAILED(webViewResult) || webView == nullptr) {
                                asyncError = "取 CoreWebView2 失败：" + HResultString(webViewResult);
                                SetEvent(controllerEvent);
                                return S_OK;
                            }
                            EventRegistrationToken token = {};
                            webView->add_NavigationCompleted(
                                Callback<ICoreWebView2NavigationCompletedEventHandler>(
                                    [&](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                                        BOOL success = FALSE;
                                        if (args != nullptr) {
                                            args->get_IsSuccess(&success);
                                        }
                                        if (!success) {
                                            asyncError = "WebView2 导航失败（IsSuccess=false）";
                                        }
                                        SetEvent(navigationEvent);
                                        return S_OK;
                                    })
                                    .Get(),
                                &token);
                            const HRESULT navigationResult = webView->Navigate(url.c_str());
                            if (FAILED(navigationResult)) {
                                asyncError = "WebView2 Navigate 失败：" + HResultString(navigationResult);
                                SetEvent(navigationEvent);
                            }
                            SetEvent(controllerEvent);
                            return S_OK;
                        })
                        .Get());
                if (FAILED(controllerResult)) {
                    asyncError = "CreateCoreWebView2Controller 调用失败：" + HResultString(controllerResult);
                    SetEvent(controllerEvent);
                }
                SetEvent(environmentEvent);
                return S_OK;
            })
            .Get());
    if (FAILED(environmentResult)) {
        asyncError = "CreateCoreWebView2EnvironmentWithOptions 调用失败：" + HResultString(environmentResult);
    }

    bool ok = asyncError.empty();
    if (ok) {
        ok = WaitForEvent(environmentEvent, 20000) && WaitForEvent(controllerEvent, 20000) &&
             WaitForEvent(navigationEvent, 20000);
    }
    if (ok) {
        // 等首帧合成；静态页没有动画，500ms 足够让合成器落一帧。
        PumpMessagesFor(500);
        ComPtr<IStream> stream;
        const HRESULT streamResult =
            SHCreateStreamOnFileEx(pngPath.c_str(), STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE,
                                   FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream);
        if (FAILED(streamResult) || stream == nullptr) {
            asyncError = "创建 WebView2 基准 PNG 输出流失败：" + HResultString(streamResult);
            ok = false;
        } else {
            const HRESULT captureResult = webView->CapturePreview(
                COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream.Get(),
                Callback<ICoreWebView2CapturePreviewCompletedHandler>(
                    [&](HRESULT captureHr) -> HRESULT {
                        if (FAILED(captureHr)) {
                            asyncError = "CapturePreview 失败：" + HResultString(captureHr);
                        }
                        SetEvent(captureEvent);
                        return S_OK;
                    })
                    .Get());
            if (FAILED(captureResult)) {
                asyncError = "CapturePreview 调用失败：" + HResultString(captureResult);
                ok = false;
            } else if (!WaitForEvent(captureEvent, 20000)) {
                asyncError = "CapturePreview 20 秒内未完成";
                ok = false;
            } else if (!asyncError.empty()) {
                ok = false;
            } else {
                stream->Commit(STGC_DEFAULT);
            }
        }
    }

    if (controller != nullptr) {
        controller->Close();
    }
    if (window != nullptr) {
        DestroyWindow(window);
    }
    UnregisterClassW(className, instance);
    CloseHandle(environmentEvent);
    CloseHandle(controllerEvent);
    CloseHandle(navigationEvent);
    CloseHandle(captureEvent);

    if (!ok) {
        result.ok = false;
        result.error = asyncError.empty() ? "WebView2 基准渲染失败（未知原因）" : asyncError;
        Log("[6.2] WebView2 基准失败：%s", result.error.c_str());
        return false;
    }
    result.ok = true;
    Log("[6.2] WebView2 基准已落盘：%s（版本 %s）", WideToUtf8(pngPath).c_str(),
        WideToUtf8(result.browserVersion).c_str());
    return true;
}

}  // namespace cef_spike
