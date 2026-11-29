#pragma once
#include <CASTL/CAString.h>
#include <stdint.h>
#include <CodeGenMeta.h>

// C# 可调的 ImGui 窄面（imgui-editor-framework 首批最小切片 / design D2）。
//
// 定位：这是**正向**绑定接口（引擎实现、C# 调），只收首批 5 个方法：
//   Begin(标题, flags) -> 是否展开 / End() / Button(标签) -> 是否点击 /
//   Text(文本) / Checkbox(标签, 当前值) -> 新值。
//
// 形状约定（全部落在生成器现有投影矩阵里，本批不改生成器）：
//   * `castl::string` 入参走 UTF-8 两段（`char const*` + 长度）；
//   * `int32_t` flags 按 `int32` 过界（ImGui 的 `ImGuiWindowFlags` 是 int 位掩码）；
//   * `bool` 返回按 `int32` 过界；
//   * `Checkbox` 的 `bool*` 出参改成**按值入、按新值返回**（出参 → 返回），
//     所以托管表面是 `bool Checkbox(string label, bool value)`，返回值就是勾选后的值。
//
// 实现见 `ImGuiBinding`（同目录）。Image / InputText / C# EditorWindow 框架 / 反向帧回调 /
// 编辑器接入都不在本批（proposal「后置清单」），不要往这个头里加。
namespace imgui_display
{
	CA_BIND()
	class IImGui
	{
	public:
		virtual ~IImGui() {}

		// 开一个窗口；返回 true = 窗口展开（false 时仍必须配对调用 End）。
		// flags 原样交给 `ImGui::Begin`（0 = 默认窗口标志）。
		virtual bool Begin(castl::string const& name, int32_t flags) = 0;

		// 收一个窗口（与 Begin 必须配对）。
		virtual void End() = 0;

		// 一个按钮；返回 true = 本帧发生了"按下并在按钮内释放"的点击。
		virtual bool Button(castl::string const& label) = 0;

		// 一行文本（按未格式化的原文显示，不把文本当 printf 格式串）。
		virtual void Text(castl::string const& text) = 0;

		// 一个复选框：`value` 是当前值，返回勾选后的新值（真转发 `ImGui::Checkbox`）。
		virtual bool Checkbox(castl::string const& label, bool value) = 0;
	};
}
