#pragma once
// CEF OSR spike 的公共类型、常量与日志/路径辅助（cef-accelerated-osr-spike）。
//
// 全部常量都从 design D1a/D5 与 spec 通用约定抄来，探针和测试页共用同一组坐标：
//   - 纹理尺寸 1280×720（探针与页面都按这个尺寸渲染；CEF 用 force_device_scale_factor=1）
//   - 采样点 5 个：中心 + 四角块中心
//   - 动画带只在 y=240..320，不覆盖中心点
//   - 帧计数器条纹：x=448 起每比特 24px、16 位、y=24..56
// 改这些常量会同时改变测试页与探针读数，属于判据变更，必须同步工件。

#include <windows.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_6.h>

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <string>
#include <vector>

namespace cef_spike {

constexpr uint32_t kWidth = 1280;
constexpr uint32_t kHeight = 720;
constexpr int kWindowlessFrameRate = 60;
constexpr uint32_t kMinSamples = 120;  // spec 通用约定③：60fps × 2 秒

// D1a 写死的 5 个采样点。四角块 160×160，中心点取块中心；中间点取页面中心（底色）。
struct SamplePoint {
    int x;
    int y;
    uint8_t r;
    uint8_t g;
    uint8_t b;
    const char* name;
};
extern const SamplePoint kSamplePoints[5];

// 帧计数器条纹（测试页与探针共用的版式）。
constexpr int kBarcodeX = 448;
constexpr int kBarcodeY = 24;
constexpr int kBarcodeBitWidth = 24;
constexpr int kBarcodeBitHeight = 32;
constexpr int kBarcodeBackgroundX = 440;
constexpr int kBarcodeBackgroundY = 16;
constexpr int kBarcodeBackgroundWidth = 400;
constexpr int kBarcodeBackgroundHeight = 48;

enum class Backend { D3D12, Vulkan, Info };
enum class Gate { None, CacheHandle, MultiMipTexture, WrongGpuId, NoSharedTexture };
enum class Mode { Run, Lifecycle, Compare };
enum class VulkanStrategy { Reopen, Pooled };

struct Config {
    Backend backend = Backend::D3D12;
    Gate gate = Gate::None;
    Mode mode = Mode::Run;
    VulkanStrategy vulkanStrategy = VulkanStrategy::Reopen;
    std::string page = "test";  // test | assets
    bool staticPage = false;
    bool controlled = false;
    std::string fault;
    bool TracePage() const {
        return mode == Mode::Run && page == "test" && !staticPage &&
               (backend != Backend::Info || gate == Gate::NoSharedTexture || gate == Gate::CacheHandle);
    }
    uint32_t frames = kMinSamples;
    uint32_t timeoutSeconds = 0;  // 0 = 由帧数推导
    uint32_t lifecycleCreateDestroy = 20;
    uint32_t lifecycleKillRenderer = 3;
    uint32_t lifecycleCrash = 1;
    std::wstring outDir;
    std::wstring cefRoot;
    std::wstring exeDir;
    std::wstring logPath;
    bool compareCapture = false;  // 6.2 的 CEF 静态帧：只抓一帧 D3D11 读回
    // 2.1：引擎适配器 ID；探针把它们传给 CEF 的 --gpu-vendor-id/--gpu-device-id，
    // wrong-gpu-id 门控会把 device id 故意改错以验证启动期检查。
    bool gpuIdsSet = false;
    uint32_t gpuVendorId = 0;
    uint32_t gpuDeviceId = 0;
};

struct TextureDescInfo {
    uint32_t width = 0;
    uint32_t height = 0;
    int dxgiFormat = 0;
    uint32_t mipLevels = 0;
    uint32_t arraySize = 0;
    uint32_t sampleCount = 0;
    uint32_t miscFlags = 0;
    bool sharedNtHandle = false;
    bool keyedMutex = false;
    HRESULT keyedMutexHr = E_NOINTERFACE;
    int cefFormat = -1;  // CEF_COLOR_TYPE_RGBA_8888=0 / BGRA_8888=1
    uint32_t codedWidth = 0;
    uint32_t codedHeight = 0;
    int adapterIndex = -1;
};

struct FramePixels {
    uint32_t width = 0;
    uint32_t height = 0;
    bool bgra = true;  // true = 字节序 B,G,R,A；false = R,G,B,A
    std::vector<uint8_t> data;

    bool Empty() const { return data.empty(); }
};

struct Rgb {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
};

bool ParseConfig(int argc, wchar_t** argv, Config& config, std::string& error);
void PrintUsage();

bool InitLogging(const std::wstring& path, std::string& error);
void Log(const char* format, ...);
void LogRaw(const std::string& text);
std::string HResultString(HRESULT value);
std::string WideToUtf8(const std::wstring& text);
std::wstring Utf8ToWide(const std::string& text);

std::wstring GetExePath();
std::wstring GetExeDir();
std::wstring GetParentDir(const std::wstring& path);
std::wstring JoinPath(const std::wstring& left, const std::wstring& right);
bool FileExists(const std::wstring& path);
bool EnsureDirectory(const std::wstring& path);
bool IsAbsolutePath(const std::wstring& path);
std::wstring ResolvePath(const std::wstring& path, const std::wstring& baseDir);

// CEF 的 delay-load 前置：exe 在 out/cef-spike/bin，libcef.dll 在父目录。必须先 AddDllDirectory
// 再让 delay-load 解析；同时 exe 静态导入的 vulkan-1.dll 会在进程启动时先解析到 system32，
// 因此探针的 Vulkan 路径不会误用 CEF 分发包里的 vulkan-1.dll（design D1/D4）。
bool PrepareCefDllSearch(const Config& config, std::string& error);
void LogLoadedModule(const wchar_t* moduleName);

std::wstring PagePath(const Config& config);
std::wstring PageUrl(const Config& config);
std::wstring PathToFileUrl(const std::wstring& path);
std::wstring DefaultOutDir(const Config& config);

double NowMilliseconds();
double Percentile(std::vector<double> values, double percentile);
std::string FormatMilliseconds(double value);

Rgb SamplePixel(const FramePixels& pixels, int x, int y);
// 从读回像素里解码 16 位帧计数器条纹（低比特在左）。像素格式按 FramePixels.bgra 换算。
uint16_t DecodeFrameBarcode(const FramePixels& pixels);

}  // namespace cef_spike
