// cef-realtime-web-panel 1.1（影响面 003）：把 NVIDIA Optimus / AMD 可切换显卡的“请选高性能 GPU”
// 导出数据符号放进**宿主 exe**（GPUBackendTester.exe）。
//
// 依据：驱动只读主模块（exe）导出表，无法把这个提示移到 CefWebView.dll；spike 的
// Test/CefOsrSpike/probe_exports.cpp + probe_exports.def 已验证同一做法（CEF 进程读这两个符号，
// 选择独显；否则面板帧会落在核显上，与引擎设备的适配器 id 不一致）。
// 导出名不能带 C++ 修饰，所以用纯 ASCII 的 .def（gpu_exports.def）而不是 __declspec(dllexport)。
// 变量必须被链接器保留（.def 的 DATA 导出即引用），不要改成 static/const。

extern "C" {
unsigned long NvOptimusEnablement = 0x00000001;
unsigned long AmdPowerXpressRequestHighPerformance = 0x00000001;
}
