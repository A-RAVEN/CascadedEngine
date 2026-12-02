#pragma once
// 6.1 生命周期：创建/销毁、杀渲染进程、页面崩溃后的进程残留与主进程句柄计数。

#include "cef_host.h"
#include "probe_common.h"

#include <string>

namespace cef_spike {

// 返回 0 = 操作阶段通过，1 = 失败（读数已写日志）。基线通过输出参数交给调用方，
// 以便调用方在释放 CefHost 引用后再取最终句柄数/进程数。
int RunLifecycleTest(CefHost& host, const Config& config, const std::wstring& pageUrl,
                     DWORD& baselineHandles, size_t& baselineProcessCount);

// 在 CefShutdown 且 CefHost 引用释放之后取最终句柄数/同类子进程数，与基线比较并出判定。
int FinishLifecycleMeasurement(DWORD baselineHandles, size_t baselineProcessCount, bool operationsOk);

}  // namespace cef_spike
