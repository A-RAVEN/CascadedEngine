#include "lifecycle.h"

#include <include/cef_frame.h>

#include <tlhelp32.h>
#include <winternl.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <iterator>
#include <vector>

namespace cef_spike {

namespace {

struct ProcessInfo {
    DWORD pid = 0;
    std::wstring name;
    std::wstring commandLine;
    bool renderer = false;
};

struct ProcessCommandLineInformation {
    UNICODE_STRING CommandLine;
};

using NtQueryInformationProcessFn = NTSTATUS(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

std::wstring ReadProcessCommandLine(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return {};
    }
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto query = reinterpret_cast<NtQueryInformationProcessFn>(
        ntdll != nullptr ? GetProcAddress(ntdll, "NtQueryInformationProcess") : nullptr);
    if (query == nullptr) {
        CloseHandle(process);
        return {};
    }
    const ULONG commandLineClass = 60;  // ProcessCommandLineInformation
    ULONG size = 0;
    query(process, commandLineClass, nullptr, 0, &size);
    std::wstring result;
    if (size > 0) {
        std::vector<uint8_t> buffer(size + sizeof(wchar_t));
        const NTSTATUS status = query(process, commandLineClass, buffer.data(), static_cast<ULONG>(buffer.size()),
                                      &size);
        if (status >= 0) {
            const auto* info = reinterpret_cast<const ProcessCommandLineInformation*>(buffer.data());
            if (info->CommandLine.Buffer != nullptr && info->CommandLine.Length > 0) {
                result.assign(info->CommandLine.Buffer, info->CommandLine.Length / sizeof(wchar_t));
            }
        }
    }
    CloseHandle(process);
    return result;
}

std::vector<ProcessInfo> ListChildProcesses() {
    std::vector<ProcessInfo> processes;
    wchar_t exePath[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(std::size(exePath)));
    const std::wstring exeName = [&]() {
        std::wstring text = exePath;
        const size_t slash = text.find_last_of(L"\\/");
        return slash == std::wstring::npos ? text : text.substr(slash + 1);
    }();
    const DWORD self = GetCurrentProcessId();

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return processes;
    }
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID == self) {
                continue;
            }
            if (_wcsicmp(entry.szExeFile, exeName.c_str()) != 0) {
                continue;
            }
            ProcessInfo info;
            info.pid = entry.th32ProcessID;
            info.name = entry.szExeFile;
            info.commandLine = ReadProcessCommandLine(info.pid);
            info.renderer = info.commandLine.find(L"--type=renderer") != std::wstring::npos;
            processes.push_back(std::move(info));
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    std::sort(processes.begin(), processes.end(), [](const ProcessInfo& left, const ProcessInfo& right) {
        return left.pid < right.pid;
    });
    return processes;
}

void PrintProcesses(const char* label, const std::vector<ProcessInfo>& processes) {
    Log("[6.1] %s：同类子进程 %zu 个（渲染进程 %zu 个）", label, processes.size(),
        static_cast<size_t>(std::count_if(processes.begin(), processes.end(),
                                          [](const ProcessInfo& info) { return info.renderer; })));
    for (const ProcessInfo& info : processes) {
        Log("[6.1]   PID=%lu 类型=%s 命令行=%s", static_cast<unsigned long>(info.pid),
            info.renderer ? "renderer" : "其它", WideToUtf8(info.commandLine).c_str());
    }
}

DWORD CurrentHandleCount() {
    DWORD count = 0;
    GetProcessHandleCount(GetCurrentProcess(), &count);
    return count;
}

bool KillFirstRenderer(std::string& error) {
    const std::vector<ProcessInfo> processes = ListChildProcesses();
    const auto renderer = std::find_if(processes.begin(), processes.end(),
                                       [](const ProcessInfo& info) { return info.renderer; });
    if (renderer == processes.end()) {
        error = "找不到 --type=renderer 子进程，无法执行杀渲染进程";
        return false;
    }
    HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                 renderer->pid);
    if (process == nullptr) {
        error = "OpenProcess 渲染进程失败，PID=" + std::to_string(renderer->pid);
        return false;
    }
    const BOOL terminated = TerminateProcess(process, 1);
    const DWORD wait = WaitForSingleObject(process, 5000);
    CloseHandle(process);
    if (!terminated) {
        error = "TerminateProcess 失败，PID=" + std::to_string(renderer->pid);
        return false;
    }
    if (wait != WAIT_OBJECT_0) {
        error = "渲染进程 5 秒内没有退出，PID=" + std::to_string(renderer->pid);
        return false;
    }
    Log("[6.1] 已杀渲染进程 PID=%lu（--type=renderer）", static_cast<unsigned long>(renderer->pid));
    return true;
}

bool ReloadPage(CefHost& host, const std::wstring& pageUrl, std::string& error) {
    CefRefPtr<CefBrowser> browser = host.browser();
    if (browser == nullptr) {
        error = "重载页面时浏览器已为空";
        return false;
    }
    CefRefPtr<CefFrame> frame = browser->GetMainFrame();
    if (frame == nullptr) {
        error = "重载页面时主框架为空";
        return false;
    }
    host.MarkNavigationStarted();
    frame->LoadURL(CefString(pageUrl));
    if (!host.PumpUntilLoaded(15000)) {
        error = "重载页面 15 秒内没有 OnLoadEnd";
        return false;
    }
    host.Pump(500);
    return true;
}

}  // namespace

int RunLifecycleTest(CefHost& host, const Config& config, const std::wstring& pageUrl,
                     DWORD& baselineHandles, size_t& baselineProcessCount) {
    std::string error;
    bool ok = true;
    Log("[6.1] 生命周期测试开始：创建/销毁=%u，杀渲染进程=%u，页面崩溃=%u", config.lifecycleCreateDestroy,
        config.lifecycleKillRenderer, config.lifecycleCrash);

    // 预热 1 轮（不计入 20 轮）：首浏览器会触发 CEF 的首次懒分配（GPU/网络/OSR 池），
    // 这部分一次性成本不属于「每轮创建/销毁泄漏」。预热后取基线，真正的逐轮泄漏仍会线性现形。
    Log("[6.1] 预热创建/销毁 1 次（不计入正式轮次，用于吸收 CEF 首浏览器懒分配）");
    if (!host.CreateBrowser(pageUrl, error)) {
        Log("[6.1] 预热创建失败：%s", error.c_str());
        return 1;
    }
    if (!host.PumpUntilLoaded(15000)) {
        Log("[6.1] 预热创建后 15 秒内没有 OnLoadEnd");
        return 1;
    }
    host.Pump(200);
    host.CloseBrowser();
    host.Pump(200);

    const std::vector<ProcessInfo> baselineProcesses = ListChildProcesses();
    baselineHandles = CurrentHandleCount();
    baselineProcessCount = baselineProcesses.size();
    PrintProcesses("预热创建/销毁 1 次后的基线", baselineProcesses);
    Log("[6.1] 基线主进程句柄数=%lu；基线子进程数=%zu", static_cast<unsigned long>(baselineHandles),
        baselineProcessCount);

    for (uint32_t i = 0; i < config.lifecycleCreateDestroy && ok; ++i) {
        if (!host.CreateBrowser(pageUrl, error)) {
            Log("[6.1] 第 %u 次创建失败：%s", i + 1, error.c_str());
            ok = false;
            break;
        }
        if (!host.PumpUntilLoaded(15000)) {
            Log("[6.1] 第 %u 次创建后 15 秒内没有 OnLoadEnd", i + 1);
            ok = false;
            break;
        }
        host.Pump(200);
        host.CloseBrowser();
        host.Pump(100);
        if (i == 0 || (i + 1) % 5 == 0 || i + 1 == config.lifecycleCreateDestroy) {
            Log("[6.1] 创建/销毁进度 %u/%u；主进程句柄数=%lu，同类子进程数=%zu", i + 1,
                config.lifecycleCreateDestroy, static_cast<unsigned long>(CurrentHandleCount()),
                ListChildProcesses().size());
        }
    }

    for (uint32_t i = 0; i < config.lifecycleKillRenderer && ok; ++i) {
        if (!host.CreateBrowser(pageUrl, error)) {
            Log("[6.1] 杀渲染轮次 %u 创建浏览器失败：%s", i + 1, error.c_str());
            ok = false;
            break;
        }
        if (!host.PumpUntilLoaded(15000)) {
            Log("[6.1] 杀渲染轮次 %u 加载失败", i + 1);
            ok = false;
            break;
        }
        host.Pump(1000);
        if (!KillFirstRenderer(error)) {
            Log("[6.1] 杀渲染轮次 %u 失败：%s", i + 1, error.c_str());
            ok = false;
            break;
        }
        host.Pump(1500);
        const uint32_t before = host.render_termination_count();
        Log("[6.1] 杀渲染轮次 %u 后 OnRenderProcessTerminated 计数=%u", i + 1, before);
        if (host.browser() != nullptr) {
            if (!ReloadPage(host, pageUrl, error)) {
                Log("[6.1] 杀渲染轮次 %u 后重载失败：%s", i + 1, error.c_str());
                ok = false;
                break;
            }
        }
        host.CloseBrowser();
        host.Pump(200);
    }

    for (uint32_t i = 0; i < config.lifecycleCrash && ok; ++i) {
        if (!host.CreateBrowser(pageUrl, error)) {
            Log("[6.1] 崩溃轮次 %u 创建浏览器失败：%s", i + 1, error.c_str());
            ok = false;
            break;
        }
        if (!host.PumpUntilLoaded(15000)) {
            Log("[6.1] 崩溃轮次 %u 加载失败", i + 1);
            ok = false;
            break;
        }
        host.Pump(500);
        CefRefPtr<CefBrowser> browser = host.browser();
        if (browser == nullptr || browser->GetMainFrame() == nullptr) {
            Log("[6.1] 崩溃轮次 %u：浏览器或主框架为空", i + 1);
            ok = false;
            break;
        }
        const uint32_t terminationsBefore = host.render_termination_count();
        browser->GetMainFrame()->LoadURL(CefString("chrome://crash"));
        const double deadline = NowMilliseconds() + 5000.0;
        while (host.render_termination_count() == terminationsBefore && NowMilliseconds() < deadline) {
            host.Pump(100);
        }
        host.Pump(1000);
        const std::vector<ProcessInfo> afterCrash = ListChildProcesses();
        const size_t rendererCount =
            static_cast<size_t>(std::count_if(afterCrash.begin(), afterCrash.end(),
                                              [](const ProcessInfo& info) { return info.renderer; }));
        if (host.render_termination_count() == terminationsBefore) {
            Log("[6.1] 崩溃轮次 %u：chrome://crash 后 5 秒内没有 OnRenderProcessTerminated（渲染进程数=%zu）",
                i + 1, rendererCount);
            ok = false;
            break;
        }
        Log("[6.1] 崩溃轮次 %u：已检出渲染进程终止（termination 计数 %u→%u）", i + 1, terminationsBefore,
            host.render_termination_count());
        host.CloseBrowser();
        host.Pump(500);
    }

    host.CloseBrowser();
    host.Pump(2000);
    // 给 CEF 子进程 10 秒收尾窗口：渲染进程退出与进程表刷新可能晚于 OnBeforeClose。
    const double settleDeadline = NowMilliseconds() + 10000.0;
    while (NowMilliseconds() < settleDeadline) {
        if (ListChildProcesses().size() <= baselineProcesses.size()) {
            break;
        }
        host.Pump(200);
    }

    // 操作阶段的运行期读数保留；最终句柄/进程判据由调用方在 CefShutdown 并释放
    // CefHost 引用之后取（见 RunLifecycle），这样不会把 CEF 运行期缓存误判成实例泄漏。
    const std::vector<ProcessInfo> runtimeProcesses = ListChildProcesses();
    const DWORD runtimeHandles = CurrentHandleCount();
    PrintProcesses("CefShutdown 前的运行期进程表", runtimeProcesses);
    Log("[6.1] CefShutdown 前运行期主进程句柄数=%lu（CEF 运行期资源/备用渲染进程尚未释放，仅记录）",
        static_cast<unsigned long>(runtimeHandles));
    Log("[6.1] CefShutdown 前运行期同类子进程数=%zu（仅记录）", runtimeProcesses.size());
    return ok ? 0 : 1;
}

int FinishLifecycleMeasurement(DWORD baselineHandles, size_t baselineProcessCount, bool operationsOk) {
    const std::vector<ProcessInfo> finalProcesses = ListChildProcesses();
    const DWORD finalHandles = CurrentHandleCount();
    PrintProcesses("CefShutdown 并释放 CefHost 引用后的进程表", finalProcesses);
    Log("[6.1] 结束后主进程句柄数=%lu（基线 %lu，%s）", static_cast<unsigned long>(finalHandles),
        static_cast<unsigned long>(baselineHandles),
        finalHandles <= baselineHandles ? "无净增长" : "有净增长判红");
    Log("[6.1] 结束后同类子进程数=%zu（基线 %zu）", finalProcesses.size(), baselineProcessCount);

    bool ok = operationsOk;
    if (finalHandles > baselineHandles) {
        Log("[6.1] 判红：主进程句柄数净增长 %lu", static_cast<unsigned long>(finalHandles - baselineHandles));
        ok = false;
    }
    if (finalProcesses.size() > baselineProcessCount) {
        Log("[6.1] 判红：进程残留（结束 %zu > 基线 %zu）", finalProcesses.size(), baselineProcessCount);
        for (const ProcessInfo& info : finalProcesses) {
            Log("[6.1] 残留进程：PID=%lu 名称=%s 命令行=%s", static_cast<unsigned long>(info.pid),
                WideToUtf8(info.name).c_str(), WideToUtf8(info.commandLine).c_str());
        }
        ok = false;
    }
    Log("[6.1] 生命周期判据：%s", ok ? "通过（无进程残留、主进程句柄数无净增长）" : "失败（见上面判红项）");
    return ok ? 0 : 1;
}

}  // namespace cef_spike
