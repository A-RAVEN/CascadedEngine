// 2.1：把 NVIDIA Optimus / AMD 可切换显卡的“请选高性能 GPU”导出数据符号放进探针 exe。
//
// 依据（godot-cef 已验证解法，调研纪要 §5）：#117 的真因是 Optimus 抢 GPU 选择；它的 gdcef_helper
// 用 build.rs 的 /EXPORT:...,DATA 导出这两个数据符号，值 1。CEF 分发包里的 chromium 会读这两个符号。
// 这里用 probe_exports.def 保证导出名不带 C++ 修饰；变量本身是 extern "C" 的普通全局数据。
//
// 注意：两个变量必须被链接器保留（.def 里 DATA 导出即引用），不要改成 static/const。

extern "C" {
unsigned long NvOptimusEnablement = 0x00000001;
unsigned long AmdPowerXpressRequestHighPerformance = 0x00000001;
}
