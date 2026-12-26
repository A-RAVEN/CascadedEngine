#include "probe_common.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <iterator>
#include <mutex>

#include <shlwapi.h>

namespace cef_spike {

const SamplePoint kSamplePoints[5] = {
    {80, 80, 255, 0, 0, "左上角块 #FF0000"},
    {1200, 80, 0, 255, 0, "右上角块 #00FF00"},
    {80, 640, 255, 255, 0, "左下角块 #FFFF00"},
    {1200, 640, 255, 0, 255, "右下角块 #FF00FF"},
    {640, 360, 0, 0, 255, "中心底色 #0000FF"},
};

namespace {

std::ofstream g_logFile;
std::mutex g_logMutex;

void WriteLine(const std::string& line) {
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fwrite("\n", 1, 1, stdout);
        std::fflush(stdout);
        if (g_logFile.is_open()) {
            g_logFile.write(line.data(), static_cast<std::streamsize>(line.size()));
            g_logFile.put('\n');
            g_logFile.flush();
        }
    }
}

std::string GetLastErrorMessage() {
    const DWORD code = GetLastError();
    char buffer[64] = {};
    std::snprintf(buffer, sizeof(buffer), "Win32 错误码 %lu", static_cast<unsigned long>(code));
    return buffer;
}

}  // namespace

bool ParseConfig(int argc, wchar_t** argv, Config& config, std::string& error) {
    config.exeDir = GetExeDir();
    config.cefRoot = GetParentDir(config.exeDir);

    auto requireValue = [&](int& index, const std::wstring& name, std::wstring& out) -> bool {
        if (index + 1 >= argc) {
            error = WideToUtf8(name) + " 缺少参数值";
            return false;
        }
        out = argv[++index];
        return true;
    };

    for (int i = 1; i < argc; ++i) {
        const std::wstring argument = argv[i];
        if (argument == L"--help" || argument == L"-h") {
            PrintUsage();
            return false;
        }
        if (argument == L"--backend") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            if (value == L"d3d12") {
                config.backend = Backend::D3D12;
            } else if (value == L"vulkan") {
                config.backend = Backend::Vulkan;
            } else if (value == L"info") {
                config.backend = Backend::Info;
            } else {
                error = "--backend 只接受 d3d12 / vulkan / info";
                return false;
            }
            continue;
        }
        if (argument == L"--controlled") {
            config.controlled = true;
            continue;
        }
        if (argument == L"--fault") {
            std::wstring input;
            if (!requireValue(i, argument, input)) return false;
            config.fault = WideToUtf8(input);
            if (input != L"corner" && input != L"stale" && input != L"missing" && input != L"band") {
                error = "expected --fault corner|stale|missing|band";
                return false;
            }
            continue;
        }
        if (argument == L"--gate") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            if (value == L"none") {
                config.gate = Gate::None;
            } else if (value == L"cache-handle") {
                config.gate = Gate::CacheHandle;
            } else if (value == L"multi-mip-texture") {
                config.gate = Gate::MultiMipTexture;
            } else if (value == L"wrong-gpu-id") {
                config.gate = Gate::WrongGpuId;
            } else if (value == L"no-shared-texture") {
                config.gate = Gate::NoSharedTexture;
            } else {
                error = "--gate 只接受 none / cache-handle / multi-mip-texture / wrong-gpu-id / no-shared-texture";
                return false;
            }
            continue;
        }
        if (argument == L"--mode") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            if (value == L"run") {
                config.mode = Mode::Run;
            } else if (value == L"lifecycle") {
                config.mode = Mode::Lifecycle;
            } else if (value == L"compare") {
                config.mode = Mode::Compare;
                config.compareCapture = true;
                config.staticPage = true;
            } else {
                error = "--mode 只接受 run / lifecycle / compare";
                return false;
            }
            continue;
        }
        if (argument == L"--vulkan-strategy") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            if (value == L"reopen") {
                config.vulkanStrategy = VulkanStrategy::Reopen;
            } else if (value == L"pooled") {
                config.vulkanStrategy = VulkanStrategy::Pooled;
            } else {
                error = "--vulkan-strategy 只接受 reopen / pooled";
                return false;
            }
            continue;
        }
        if (argument == L"--page") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            const std::string page = WideToUtf8(value);
            if (page != "test" && page != "assets") {
                error = "--page 只接受 test / assets";
                return false;
            }
            config.page = page;
            continue;
        }
        if (argument == L"--static") {
            config.staticPage = true;
            continue;
        }
        if (argument == L"--frames") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            const unsigned long parsed = std::wcstoul(value.c_str(), nullptr, 10);
            if (parsed == 0 || parsed > 100000) {
                error = "--frames 必须是 1..100000 的整数";
                return false;
            }
            config.frames = static_cast<uint32_t>(parsed);
            continue;
        }
        if (argument == L"--timeout-seconds") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            config.timeoutSeconds = static_cast<uint32_t>(std::wcstoul(value.c_str(), nullptr, 10));
            continue;
        }
        if (argument == L"--lifecycle-create-destroy") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            config.lifecycleCreateDestroy = static_cast<uint32_t>(std::wcstoul(value.c_str(), nullptr, 10));
            continue;
        }
        if (argument == L"--lifecycle-kill-renderer") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            config.lifecycleKillRenderer = static_cast<uint32_t>(std::wcstoul(value.c_str(), nullptr, 10));
            continue;
        }
        if (argument == L"--lifecycle-crash") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            config.lifecycleCrash = static_cast<uint32_t>(std::wcstoul(value.c_str(), nullptr, 10));
            continue;
        }
        if (argument == L"--out-dir") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            wchar_t currentDirectory[MAX_PATH] = {};
            GetCurrentDirectoryW(MAX_PATH, currentDirectory);
            config.outDir = ResolvePath(value, currentDirectory);
            continue;
        }
        if (argument == L"--cef-root") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            wchar_t currentDirectory[MAX_PATH] = {};
            GetCurrentDirectoryW(MAX_PATH, currentDirectory);
            config.cefRoot = ResolvePath(value, currentDirectory);
            continue;
        }
        if (argument == L"--log") {
            std::wstring value;
            if (!requireValue(i, argument, value)) {
                return false;
            }
            wchar_t currentDirectory[MAX_PATH] = {};
            GetCurrentDirectoryW(MAX_PATH, currentDirectory);
            config.logPath = ResolvePath(value, currentDirectory);
            continue;
        }
        error = "未知参数：" + WideToUtf8(argument);
        return false;
    }

    if ((config.controlled || !config.fault.empty() || config.gate == Gate::CacheHandle) &&
        (!config.TracePage() || (config.gate != Gate::None && config.gate != Gate::CacheHandle) ||
         (!config.fault.empty() && config.gate != Gate::None))) {
        error = "frame validation controls require the dynamic test page and one accelerated path";
        return false;
    }
    if (config.cefRoot.empty()) {
        error = "CEF 根目录为空（exe 不在 out/cef-spike/bin 下时请用 --cef-root 指定）";
        return false;
    }
    if (config.outDir.empty()) {
        config.outDir = DefaultOutDir(config);
    }
    if (config.mode == Mode::Compare) {
        config.compareCapture = true;
        config.staticPage = true;
        config.frames = 1;
    }
    return true;
}

void PrintUsage() {
    std::printf(
        "CefOsrSpike：CEF 加速离屏（OnAcceleratedPaint）到 D3D12 / Vulkan 的可行性探针。\n"
        "\n"
        "常用参数：\n"
        "  --backend d3d12|vulkan|info       消费帧的后端（默认 d3d12；info 只统计回调与句柄形态）\n"
        "  --gate none|cache-handle|multi-mip-texture|wrong-gpu-id|no-shared-texture\n"
        "  --mode run|lifecycle|compare       run=加速/CPU 帧通路；lifecycle=6.1；compare=6.2\n"
        "  --page test|assets                 测试页（默认 test）\n"
        "  --static                           测试页静态帧（?static=1）\n"
        "  --controlled                       page waits for source acknowledgment (no performance verdict)\n"
        "  --fault corner|stale|missing|band   isolated observation fault (expect failure)\n"
        "  --frames N                         目标回调/OnPaint 帧数（默认 120，spec 下限）\n"
        "  --vulkan-strategy reopen|pooled    Vulkan 导入策略（4.1 对照）\n"
        "  --timeout-seconds N                探针整体超时（默认按帧数推导；工程取值，非判据）\n"
        "  --lifecycle-create-destroy N       6.1 创建/销毁次数（默认 20）\n"
        "  --lifecycle-kill-renderer N        6.1 杀渲染进程次数（默认 3）\n"
        "  --lifecycle-crash N                6.1 页面崩溃次数（默认 1）\n"
        "  --out-dir DIR                      6.2 的 PNG/txt 输出目录（默认 out/cef-spike/out）\n"
        "  --cef-root DIR                     CEF 运行时目录（默认 exe 的父目录）\n"
        "  --log FILE                         同时把读数写入 UTF-8 文件\n"
        "  --help                             显示本说明\n");
}

bool InitLogging(const std::wstring& path, std::string& error) {
    if (path.empty()) {
        return true;
    }
    const std::wstring parent = GetParentDir(path);
    if (!parent.empty() && !EnsureDirectory(parent)) {
        error = "无法创建日志目录：" + WideToUtf8(parent);
        return false;
    }
    g_logFile.open(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!g_logFile.is_open()) {
        error = "无法打开日志文件：" + WideToUtf8(path);
        return false;
    }
    // 写 UTF-8 BOM：日志正文本来就是 UTF-8，但 Windows PowerShell 5.1 的 Get-Content
    // 默认按 ANSI(GBK) 读无 BOM 文件，会把中文显示成乱码；带 BOM 后各工具能正确识别。
    static const unsigned char kUtf8Bom[3] = {0xEF, 0xBB, 0xBF};
    g_logFile.write(reinterpret_cast<const char*>(kUtf8Bom), sizeof(kUtf8Bom));
    g_logFile.flush();
    return true;
}

void Log(const char* format, ...) {
    char buffer[8192] = {};
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    WriteLine(buffer);
}

void LogRaw(const std::string& text) {
    WriteLine(text);
}

std::string HResultString(HRESULT value) {
    char buffer[24] = {};
    std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned int>(value));
    return buffer;
}

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) {
        return {};
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0,
                                           nullptr, nullptr);
    if (length <= 0) {
        return {};
    }
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), length, nullptr,
                        nullptr);
    return result;
}

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

std::wstring GetExePath() {
    wchar_t buffer[MAX_PATH * 4] = {};
    const DWORD length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    if (length == 0) {
        return {};
    }
    return std::wstring(buffer, length);
}

std::wstring GetExeDir() {
    return GetParentDir(GetExePath());
}

std::wstring GetParentDir(const std::wstring& path) {
    if (path.empty()) {
        return {};
    }
    std::wstring trimmed = path;
    while (trimmed.size() > 1 && (trimmed.back() == L'\\' || trimmed.back() == L'/')) {
        trimmed.pop_back();
    }
    const size_t position = trimmed.find_last_of(L"\\/");
    if (position == std::wstring::npos) {
        return {};
    }
    if (position == 0) {
        return trimmed.substr(0, 1);
    }
    if (position == 2 && trimmed[1] == L':') {
        return trimmed.substr(0, 3);
    }
    return trimmed.substr(0, position);
}

std::wstring JoinPath(const std::wstring& left, const std::wstring& right) {
    if (left.empty()) {
        return right;
    }
    if (right.empty()) {
        return left;
    }
    std::wstring result = left;
    if (result.back() != L'\\' && result.back() != L'/') {
        result.push_back(L'\\');
    }
    result += right;
    return result;
}

bool FileExists(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES;
}

bool EnsureDirectory(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    if (FileExists(path)) {
        return true;
    }
    const std::wstring parent = GetParentDir(path);
    if (!parent.empty() && parent != path) {
        if (!EnsureDirectory(parent)) {
            return false;
        }
    }
    if (CreateDirectoryW(path.c_str(), nullptr) != FALSE) {
        return true;
    }
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

bool IsAbsolutePath(const std::wstring& path) {
    if (path.size() >= 2 && path[1] == L':') {
        return true;
    }
    return path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\';
}

std::wstring ResolvePath(const std::wstring& path, const std::wstring& baseDir) {
    if (path.empty() || IsAbsolutePath(path)) {
        return path;
    }
    return JoinPath(baseDir, path);
}

bool PrepareCefDllSearch(const Config& config, std::string& error) {
    const std::wstring libcefPath = JoinPath(config.cefRoot, L"libcef.dll");
    if (!FileExists(libcefPath)) {
        error = "找不到 libcef.dll：" + WideToUtf8(libcefPath);
        return false;
    }

    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)) {
        error = "SetDefaultDllDirectories 失败：" + GetLastErrorMessage();
        return false;
    }
    // 关键：只把 CEF 运行时目录加进 user dirs。exe 目录（bin/）与 system32 在搜索顺序里更靠前，
    // 所以探针静态导入的 vulkan-1.dll 仍是系统那份；libcef.dll 及其兄弟 DLL 由 user dir 找到。
    if (AddDllDirectory(config.cefRoot.c_str()) == nullptr) {
        error = "AddDllDirectory 失败：" + GetLastErrorMessage();
        return false;
    }
    SetDllDirectoryW(L"");

    HMODULE module = LoadLibraryExW(libcefPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (module == nullptr) {
        error = "LoadLibraryExW(libcef.dll) 失败：" + GetLastErrorMessage();
        return false;
    }
    wchar_t actualPath[MAX_PATH * 4] = {};
    GetModuleFileNameW(module, actualPath, static_cast<DWORD>(std::size(actualPath)));
    if (_wcsicmp(actualPath, libcefPath.c_str()) != 0) {
        error = "进程里已加载的 libcef.dll 不是预期路径：实际 " + WideToUtf8(actualPath) + "，预期 " +
                WideToUtf8(libcefPath);
        return false;
    }
    return true;
}

void LogLoadedModule(const wchar_t* moduleName) {
    HMODULE module = GetModuleHandleW(moduleName);
    if (module == nullptr) {
        Log("[模块] %ls：未加载", moduleName);
        return;
    }
    wchar_t path[MAX_PATH * 4] = {};
    GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
    Log("[模块] %ls = %s", moduleName, WideToUtf8(path).c_str());
}

std::wstring PagePath(const Config& config) {
    const std::wstring fileName = config.page == "assets" ? L"assets-static.html" : L"test-page.html";
    return JoinPath(JoinPath(config.cefRoot, L"resources"), fileName);
}

std::wstring PathToFileUrl(const std::wstring& path) {
    std::wstring normalized = path;
    std::replace(normalized.begin(), normalized.end(), L'\\', L'/');
    std::string utf8 = WideToUtf8(normalized);
    std::string encoded;
    encoded.reserve(utf8.size() + 16);
    const char* hex = "0123456789ABCDEF";
    for (unsigned char character : utf8) {
        const bool safe = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
                          (character >= '0' && character <= '9') || character == '/' || character == ':' ||
                          character == '.' || character == '-' || character == '_' || character == '~';
        if (safe) {
            encoded.push_back(static_cast<char>(character));
        } else {
            encoded.push_back('%');
            encoded.push_back(hex[(character >> 4) & 0xF]);
            encoded.push_back(hex[character & 0xF]);
        }
    }
    return Utf8ToWide("file:///" + encoded);
}

std::wstring PageUrl(const Config& config) {
    std::wstring url = PathToFileUrl(PagePath(config));
    if (config.page == "test" && (config.staticPage || config.mode == Mode::Compare)) {
        url += L"?static=1";
    } else if (config.TracePage()) {
        url += config.controlled ? L"?spike=controlled" : L"?spike=continuous";
    }
    return url;
}

std::wstring DefaultOutDir(const Config& config) {
    return JoinPath(config.cefRoot, L"out");
}

double NowMilliseconds() {
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count();
}

double Percentile(std::vector<double> values, double percentile) {
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const double clamped = std::min(100.0, std::max(0.0, percentile));
    size_t index = static_cast<size_t>(std::ceil(clamped / 100.0 * static_cast<double>(values.size()))) - 1;
    if (index >= values.size()) {
        index = values.size() - 1;
    }
    return values[index];
}

std::string FormatMilliseconds(double value) {
    char buffer[64] = {};
    std::snprintf(buffer, sizeof(buffer), "%.3f ms", value);
    return buffer;
}

Rgb SamplePixel(const FramePixels& pixels, int x, int y) {
    Rgb result;
    if (x < 0 || y < 0 || static_cast<uint32_t>(x) >= pixels.width ||
        static_cast<uint32_t>(y) >= pixels.height) {
        return result;
    }
    const size_t offset = (static_cast<size_t>(y) * pixels.width + static_cast<size_t>(x)) * 4ull;
    if (offset + 3 >= pixels.data.size()) {
        return result;
    }
    if (pixels.bgra) {
        result.b = pixels.data[offset + 0];
        result.g = pixels.data[offset + 1];
        result.r = pixels.data[offset + 2];
    } else {
        result.r = pixels.data[offset + 0];
        result.g = pixels.data[offset + 1];
        result.b = pixels.data[offset + 2];
    }
    return result;
}

uint16_t DecodeFrameBarcode(const FramePixels& pixels) {
    uint16_t value = 0;
    for (int bit = 0; bit < 16; ++bit) {
        const int x = kBarcodeX + bit * kBarcodeBitWidth + kBarcodeBitWidth / 2;
        const int y = kBarcodeY + kBarcodeBitHeight / 2;
        const Rgb color = SamplePixel(pixels, x, y);
        const int luminance = (static_cast<int>(color.r) + color.g + color.b) / 3;
        if (luminance > 128) {
            value = static_cast<uint16_t>(value | (1u << bit));
        }
    }
    return value;
}

}  // namespace cef_spike
