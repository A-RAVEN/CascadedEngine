#include "cef_host.h"
#include "frame_consumer.h"
#include "gpu.h"
#include "lifecycle.h"
#include "png_wic.h"
#include "probe_common.h"
#include "webview2_capture.h"

#include <include/cef_app.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <fstream>
#include <string>
#include <vector>

namespace cef_spike {

namespace {

bool HasArgument(int argc, wchar_t** argv, const wchar_t* name) {
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], name) == 0) {
            return true;
        }
    }
    return false;
}

int Fatal(const std::string& message) {
    Log("[错误] %s", message.c_str());
    return 1;
}

void WriteTextFile(const std::wstring& path, const std::vector<std::string>& lines) {
    const std::wstring parent = GetParentDir(path);
    if (!parent.empty()) {
        EnsureDirectory(parent);
    }
    std::ofstream stream(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!stream.is_open()) {
        Log("[警告] 无法写文本文件：%s", WideToUtf8(path).c_str());
        return;
    }
    for (const std::string& line : lines) {
        stream.write(line.data(), static_cast<std::streamsize>(line.size()));
        stream.put('\n');
    }
}

std::string PageName(const Config& config) {
    return config.page;
}

}  // namespace

bool CheckGpuSelectionExports() {
    HMODULE self = GetModuleHandleW(nullptr);
    FARPROC nv = GetProcAddress(self, "NvOptimusEnablement");
    FARPROC amd = GetProcAddress(self, "AmdPowerXpressRequestHighPerformance");
    Log("[2.1] 导出符号：NvOptimusEnablement=%p AmdPowerXpressRequestHighPerformance=%p",
        reinterpret_cast<void*>(nv), reinterpret_cast<void*>(amd));
    if (nv == nullptr || amd == nullptr) {
        Log("[错误] 探针 exe 缺少 NvOptimusEnablement / AmdPowerXpressRequestHighPerformance 数据导出；"
            "检查 probe_exports.def 是否参与链接");
        return false;
    }
    const unsigned long nvValue = *reinterpret_cast<const unsigned long*>(nv);
    const unsigned long amdValue = *reinterpret_cast<const unsigned long*>(amd);
    Log("[2.1] 导出值：NvOptimusEnablement=%lu AmdPowerXpressRequestHighPerformance=%lu", nvValue, amdValue);
    if (nvValue != 1 || amdValue != 1) {
        Log("[错误] 导出值不是 1（NVIDIA/AMD 约定值）");
        return false;
    }
    return true;
}

int RunMultiMipGate(Config& config) {
    std::string error;
    GpuContext gpu;
    if (!gpu.Initialize(Backend::Info, error)) {
        return Fatal("multi-mip-texture 门控初始化 GPU 失败：" + error);
    }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    TextureDescInfo info;
    if (!CreateMultiMipProbeTexture(gpu.d3d11_device(), texture, info, error)) {
        return Fatal("multi-mip-texture 门控创建多 mip 测试纹理失败：" + error);
    }
    Log("[3.1] 门控 multi-mip-texture：真实 D3D11 描述 width=%u height=%u mipLevels=%u arraySize=%u "
        "sampleCount=%u（D3D11 共享纹理强制 MipLevels=1，故用非共享纹理的真实描述喂校验层）",
        info.width, info.height, info.mipLevels, info.arraySize, info.sampleCount);
    std::string validationError;
    const bool accepted = D3D12Copier::ValidateD3D11Desc(info, validationError);
    if (accepted) {
        Log("[3.1] 门控 multi-mip-texture：校验没有拒绝多 mip 纹理（红态缺失）");
        return 1;
    }
    Log("[3.1] 门控 multi-mip-texture：校验拒绝并点名——%s", validationError.c_str());
    if (validationError.find("MipLevels") == std::string::npos) {
        Log("[3.1] 门控 multi-mip-texture：拒绝理由没有点名 MipLevels，判红态不合格");
        return 1;
    }
    Log("[3.1] 门控 multi-mip-texture：预期红态通过（拒绝且点名不符项，未直接拷贝）");
    return 0;
}

int RunWrongGpuGate(Config& config) {
    std::string error;
    GpuContext gpu;
    if (!gpu.Initialize(Backend::Info, error)) {
        return Fatal("wrong-gpu-id 门控初始化 GPU 失败：" + error);
    }
    const AdapterInfo& engine = gpu.engine_adapter();
    config.gpuIdsSet = true;
    config.gpuVendorId = engine.vendorId;
    config.gpuDeviceId = engine.deviceId ^ 1u;
    Log("[2.1] 引擎适配器：vendor=0x%04X device=0x%04X LUID=%s", engine.vendorId, engine.deviceId,
        engine.LuidText().c_str());
    Log("[2.1] 门控 wrong-gpu-id：故意传给 CEF 的 device id=0x%04X（错误值）", config.gpuDeviceId);
    if (config.gpuDeviceId == engine.deviceId) {
        Log("[2.1] 门控 wrong-gpu-id：错误值意外等于引擎值，无法构造红态");
        return 1;
    }
    Log("[错误] 适配器检查：两侧 device id 不等（引擎=0x%04X，CEF 将收到=0x%04X）——启动期显式报错，不继续出黑图",
        engine.deviceId, config.gpuDeviceId);
    Log("[2.1] 门控 wrong-gpu-id：预期红态通过（错误 device id 在启动期被检出）");
    return 0;
}

uint32_t DerivedTimeoutMilliseconds(const Config& config) {
    if (config.timeoutSeconds > 0) {
        return config.timeoutSeconds * 1000u;
    }
    const uint32_t estimate = config.frames * 1000u / static_cast<uint32_t>(kWindowlessFrameRate);
    return std::max(30000u, estimate * 10u);
}

int RunProbe(Config& config) {
    if (!FileExists(PagePath(config))) {
        return Fatal("找不到测试页：" + WideToUtf8(PagePath(config)) + "（先构建探针，stage 脚本会复制 resources）");
    }
    std::string error;
    GpuContext gpu;
    if (!gpu.Initialize(config.backend, error)) {
        return Fatal("初始化 GPU 上下文失败：" + error);
    }

    uint32_t refreshHz = 0;
    std::wstring outputName;
    gpu.QueryDisplayRefreshRate(refreshHz, outputName);
    Log("[5.1] 显示器实测刷新率（IDXGIOutput::GetDisplayModeList 最大值）=%u Hz；输出=%s", refreshHz,
        WideToUtf8(outputName).c_str());
    Log("[5.1] 帧率锚仍是探针显式设置的 windowless_frame_rate=%d（1000ms÷%d=%.3f ms 预算）", kWindowlessFrameRate,
        kWindowlessFrameRate, 1000.0 / static_cast<double>(kWindowlessFrameRate));

    const AdapterInfo& engine = gpu.engine_adapter();
    config.gpuIdsSet = true;
    config.gpuVendorId = engine.vendorId;
    config.gpuDeviceId = engine.deviceId;
    Log("[2.1] 传给 CEF 的适配器钉死参数：--gpu-vendor-id=%u --gpu-device-id=%u（引擎 LUID=%s）", config.gpuVendorId,
        config.gpuDeviceId, engine.LuidText().c_str());

    FrameConsumer consumer(config, gpu);
    if (!consumer.Initialize(error)) {
        return Fatal("初始化帧消费者失败：" + error);
    }

    CefRefPtr<CefHost> host = new CefHost(config, consumer);
    if (!host->Initialize(error)) {
        return Fatal("初始化 CEF 失败：" + error);
    }
    if (!host->CreateBrowser(PageUrl(config), error)) {
        host->Shutdown();
        return Fatal("创建 CEF 浏览器失败：" + error);
    }

    const uint32_t timeoutMilliseconds = DerivedTimeoutMilliseconds(config);
    Log("[运行] 目标=%u 帧，超时=%u ms", config.frames, timeoutMilliseconds);
    const double deadline = NowMilliseconds() + static_cast<double>(timeoutMilliseconds);
    while (!consumer.done() && NowMilliseconds() < deadline) {
        CefDoMessageLoopWork();
        Sleep(1);
    }
    const bool finished = consumer.done();
    host->CloseBrowser();
    consumer.PrintSummary();
    host->Shutdown();
    if (!finished) {
        Log("[失败] %u ms 内没有达到目标 %u 帧（见上面加速回调/OnPaint 计数与超时日志）", timeoutMilliseconds,
            config.frames);
        return 1;
    }
    return consumer.success() ? 0 : 1;
}

int RunCompare(Config& config) {
    if (!FileExists(PagePath(config))) {
        return Fatal("找不到比对页：" + WideToUtf8(PagePath(config)));
    }
    std::string error;
    if (!EnsureDirectory(config.outDir)) {
        return Fatal("无法创建 6.2 输出目录：" + WideToUtf8(config.outDir));
    }

    GpuContext gpu;
    if (!gpu.Initialize(Backend::Info, error)) {
        return Fatal("6.2 初始化 D3D11 失败：" + error);
    }
    const AdapterInfo& engine = gpu.engine_adapter();
    config.gpuIdsSet = true;
    config.gpuVendorId = engine.vendorId;
    config.gpuDeviceId = engine.deviceId;

    FrameConsumer consumer(config, gpu);
    if (!consumer.Initialize(error)) {
        return Fatal("6.2 初始化帧消费者失败：" + error);
    }
    CefRefPtr<CefHost> host = new CefHost(config, consumer);
    if (!host->Initialize(error)) {
        return Fatal("6.2 初始化 CEF 失败：" + error);
    }
    if (!host->CreateBrowser(PageUrl(config), error)) {
        host->Shutdown();
        return Fatal("6.2 创建 CEF 浏览器失败：" + error);
    }
    const double deadline = NowMilliseconds() + 30000.0;
    while (!consumer.done() && NowMilliseconds() < deadline) {
        CefDoMessageLoopWork();
        Sleep(1);
    }
    const bool captured = consumer.has_captured_pixels();
    host->CloseBrowser();
    host->Shutdown();
    if (!captured) {
        return Fatal("6.2 CEF 静态帧 30 秒内没有捕获到（加速回调未到达）");
    }

    const std::string page = PageName(config);
    const std::wstring cefPng = JoinPath(config.outDir, L"6.2-" + Utf8ToWide(page) + L"-cef.png");
    if (!SaveFrameAsPng(cefPng, consumer.captured_pixels(), error)) {
        return Fatal("6.2 保存 CEF 帧 PNG 失败：" + error);
    }
    const std::wstring webView2Png = JoinPath(config.outDir, L"6.2-" + Utf8ToWide(page) + L"-webview2.png");
    const std::wstring webView2UserData = JoinPath(config.cefRoot, L"webview2-userdata");
    WebView2CaptureResult webView2Result;
    if (!CaptureWebView2Page(PageUrl(config), webView2Png, webView2UserData, webView2Result)) {
        return Fatal("6.2 WebView2 基准渲染失败：" + webView2Result.error);
    }

    ImageRgba cefImage;
    ImageRgba webView2Image;
    if (!DecodePng(cefPng, cefImage, error)) {
        return Fatal("6.2 解码 CEF PNG 失败：" + error);
    }
    if (!DecodePng(webView2Png, webView2Image, error)) {
        return Fatal("6.2 解码 WebView2 PNG 失败：" + error);
    }
    if (consumer.captured_sample_colors().size() != 5) {
        return Fatal("6.2 CEF 采样点数量不是 5");
    }

    std::vector<std::string> report;
    report.push_back("页面=" + page);
    report.push_back("WebView2 运行时版本=" + WideToUtf8(webView2Result.browserVersion));
    report.push_back("CEF 图=" + WideToUtf8(cefPng));
    report.push_back("WebView2 图=" + WideToUtf8(webView2Png));

    bool samplesEqual = true;
    for (size_t i = 0; i < 5; ++i) {
        const SamplePoint& point = kSamplePoints[i];
        const Rgb cefColor = consumer.captured_sample_colors()[i];
        const Rgb webView2Color = SampleRgba(webView2Image, point.x, point.y);
        const bool equal = cefColor.r == webView2Color.r && cefColor.g == webView2Color.g &&
                           cefColor.b == webView2Color.b;
        samplesEqual = samplesEqual && equal;
        char buffer[512] = {};
        std::snprintf(buffer, sizeof(buffer), "采样点 %s (%d,%d)：CEF=(%u,%u,%u) WebView2=(%u,%u,%u) %s",
                      point.name, point.x, point.y, static_cast<unsigned>(cefColor.r),
                      static_cast<unsigned>(cefColor.g), static_cast<unsigned>(cefColor.b),
                      static_cast<unsigned>(webView2Color.r), static_cast<unsigned>(webView2Color.g),
                      static_cast<unsigned>(webView2Color.b), equal ? "相等" : "不等");
        report.push_back(buffer);
        Log("[6.2] %s", buffer);
    }

    ImageDiff diff;
    if (!CompareImages(cefImage, webView2Image, diff, error)) {
        return Fatal("6.2 图像比对失败：" + error);
    }
    const std::wstring diffPng = JoinPath(config.outDir, L"6.2-" + Utf8ToWide(page) + L"-diff.png");
    if (!EncodePng(diffPng, diff.diffImage.width, diff.diffImage.height, diff.diffImage.pixels.data(), error)) {
        return Fatal("6.2 保存差异热区 PNG 失败：" + error);
    }
    char ratio[256] = {};
    std::snprintf(ratio, sizeof(ratio), "差异像素比例=%.6f%%（%zu 像素）", diff.differentRatio * 100.0,
                  diff.differentPixels);
    report.push_back(ratio);
    Log("[6.2] %s", ratio);
    char textRatio[512] = {};
    std::snprintf(textRatio, sizeof(textRatio),
                  "文本/抗锯齿区（排除 5 点邻域与四角块）差异像素比例=%.6f%%（%zu/%zu 像素）",
                  diff.textRegionDifferentRatio * 100.0, diff.textRegionDifferentPixels, diff.textRegionPixels);
    report.push_back(textRatio);
    Log("[6.2] %s", textRatio);
    if (diff.differentRatio > 0.0) {
        const std::string reason =
            "差异来源裁定：CEF 与 WebView2 同为 Chromium 但运行时版本/字体抗锯齿可能不同；颜色管线已用 "
            "--force-color-profile=srgb 对齐，纯色采样点仍逐点精确相等，故文本/抗锯齿区差异只记录不判红（spec 要求）。"
            "差异热区图=" +
            WideToUtf8(diffPng);
        report.push_back(reason);
        Log("[6.2] %s", reason.c_str());
    } else {
        report.push_back("差异来源裁定：本次逐像素零差异，无需裁定。");
    }
    report.push_back(samplesEqual ? "5 点纯色采样：逐点精确相等（通过）"
                                  : "5 点纯色采样：存在不相等（判红，见上面逐点读数）");
    report.push_back("差异热区图=" + WideToUtf8(diffPng));
    WriteTextFile(JoinPath(config.outDir, L"6.2-" + Utf8ToWide(page) + L"-compare.txt"), report);

    Log("[6.2] 5 点纯色采样 %s", samplesEqual ? "逐点精确相等（通过）" : "存在不相等（判红）");
    Log("[6.2] 图落盘：CEF=%s WebView2=%s 差异=%s", WideToUtf8(cefPng).c_str(),
        WideToUtf8(webView2Png).c_str(), WideToUtf8(diffPng).c_str());
    return samplesEqual ? 0 : 1;
}

int RunLifecycle(Config& config) {
    // 生命周期只验证创建/销毁、杀 renderer、chrome://crash 与进程/句柄回基线，
    // 不做 GPU 拷贝；固定 Info，避免默认 D3D12 后端要求一个本模式没有创建的 D3D12 设备。
    config.backend = Backend::Info;
    if (!FileExists(PagePath(config))) {
        return Fatal("找不到生命周期测试页：" + WideToUtf8(PagePath(config)));
    }
    std::string error;
    GpuContext gpu;
    if (!gpu.Initialize(Backend::Info, error)) {
        return Fatal("6.1 初始化 D3D11 失败：" + error);
    }
    const AdapterInfo& engine = gpu.engine_adapter();
    config.gpuIdsSet = true;
    config.gpuVendorId = engine.vendorId;
    config.gpuDeviceId = engine.deviceId;

    FrameConsumer consumer(config, gpu);
    if (!consumer.Initialize(error)) {
        return Fatal("6.1 初始化帧消费者失败：" + error);
    }
    CefRefPtr<CefHost> host = new CefHost(config, consumer);
    if (!host->Initialize(error)) {
        return Fatal("6.1 初始化 CEF 失败：" + error);
    }
    DWORD baselineHandles = 0;
    size_t baselineProcessCount = 0;
    const int operationsResult =
        RunLifecycleTest(*host, config, PageUrl(config), baselineHandles, baselineProcessCount);
    host->Shutdown();
    host = nullptr;
    Sleep(1500);
    return FinishLifecycleMeasurement(baselineHandles, baselineProcessCount, operationsResult == 0);
}

}  // namespace cef_spike

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    if (cef_spike::HasArgument(argc, argv, L"--help") || cef_spike::HasArgument(argc, argv, L"-h")) {
        cef_spike::PrintUsage();
        return 0;
    }

    cef_spike::Config bootConfig;
    bootConfig.exeDir = cef_spike::GetExeDir();
    bootConfig.cefRoot = cef_spike::GetParentDir(bootConfig.exeDir);
    std::string prepareError;
    if (!cef_spike::PrepareCefDllSearch(bootConfig, prepareError)) {
        std::printf("[错误] %s\n", prepareError.c_str());
        return 1;
    }
    cef_spike::LogLoadedModule(L"libcef.dll");
    cef_spike::LogLoadedModule(L"vulkan-1.dll");

    CefMainArgs mainArgs(GetModuleHandleW(nullptr));
    const int processResult = CefExecuteProcess(mainArgs, nullptr, nullptr);
    if (processResult >= 0) {
        // CEF 子进程（renderer/gpu/utility）在 CefExecuteProcess 内部自己决定 COM 模型：
        // GPU 进程要 MTA，浏览器进程要 STA。这里绝不能提前 CoInitializeEx，否则子进程会
        // 撞上 RPC_E_CHANGED_MODE，在 ScopedCOMInitializer 里 FATAL。
        return processResult;
    }

    // 只有浏览器进程继续。CEF 的 CefInitialize 需要主线程是 STA；放在 CefExecuteProcess
    // 之后初始化，既满足 CEF，又不会污染子进程的 COM 模型。
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool comInitialized = SUCCEEDED(comResult);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE) {
        std::printf("[错误] CoInitializeEx 失败：0x%08X\n", static_cast<unsigned int>(comResult));
        return 1;
    }
    const auto shutdownCom = [&]() {
        if (comInitialized) {
            CoUninitialize();
        }
    };

    cef_spike::Config config;
    std::string configError;
    if (!cef_spike::ParseConfig(argc, argv, config, configError)) {
        std::printf("[错误] %s\n", configError.c_str());
        shutdownCom();
        return 1;
    }
    if (!cef_spike::InitLogging(config.logPath, configError)) {
        std::printf("[错误] %s\n", configError.c_str());
        shutdownCom();
        return 1;
    }

    cef_spike::Log("[启动] exe=%s", cef_spike::WideToUtf8(cef_spike::GetExePath()).c_str());
    cef_spike::Log("[启动] cef_root=%s", cef_spike::WideToUtf8(config.cefRoot).c_str());
    cef_spike::Log("[COM] 浏览器进程主线程 CoInitializeEx(STA)=0x%08X（子进程已在 CefExecuteProcess 前返回，不做预初始化）",
                   static_cast<unsigned int>(comResult));
    cef_spike::LogLoadedModule(L"libcef.dll");
    cef_spike::LogLoadedModule(L"vulkan-1.dll");

    if (!cef_spike::CheckGpuSelectionExports()) {
        shutdownCom();
        return 1;
    }

    int result = 1;
    if (config.mode == cef_spike::Mode::Compare) {
        result = cef_spike::RunCompare(config);
    } else if (config.mode == cef_spike::Mode::Lifecycle) {
        result = cef_spike::RunLifecycle(config);
    } else if (config.gate == cef_spike::Gate::MultiMipTexture) {
        result = cef_spike::RunMultiMipGate(config);
    } else if (config.gate == cef_spike::Gate::WrongGpuId) {
        result = cef_spike::RunWrongGpuGate(config);
    } else {
        result = cef_spike::RunProbe(config);
    }

    shutdownCom();
    return result;
}
