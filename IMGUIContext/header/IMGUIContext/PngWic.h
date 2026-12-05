#pragma once
// editor-agent-control 1.2：WIC PNG 编解码（`Test/CefOsrSpike/png_wic.cpp` 先例的**产品化**，design D6）。
//
// 与 spike 那份的差别（定点记录，evidence/1.2-*.txt 有对照）：
//   * 像素口径固定为 **RGBA8 紧凑排列**（每像素 R,G,B,A；spike 的 `ImageRgba` 同口径）；
//   * 只保留 agent 需要的能力：编码 + 解码 + 往返自校验；不搬比对/采样/帧结构（那些是 spike 的判据用）；
//   * 失败文案点名步骤（中文），调用方原样写进 agent 应答的 `message`。
#include <cstdint>
#include <string>
#include <vector>

namespace imgui_display
{
	/// 把 RGBA8 像素编码成 PNG，并**解码回来自校验**（往返逐字节比对；design D6 的「WIC 产品化」风险缓解）。
	/// 成功返回 true；失败返回 false，`*error` 点名失败步骤。
	bool EncodePngWithVerification(std::wstring const& path, uint32_t width, uint32_t height,
		uint8_t const* rgba, std::string* error);

	/// 把 PNG 解码成 RGBA8（测试侧核对尺寸与特征色用；spike 同款转换：BGRA → RGBA）。
	bool DecodePngRgba(std::wstring const& path, uint32_t* width, uint32_t* height,
		std::vector<uint8_t>* rgba, std::string* error);
}
