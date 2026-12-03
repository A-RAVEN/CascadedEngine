#pragma once
#include <filesystem>

namespace cacore
{
	/// <summary>
	/// 统一临时根（temp-dirs-to-workspace design D1）。解析顺序：
	/// ① 环境变量 `CASCADED_TMP_DIR`（已设且非空）→ 直接用它；
	/// ② 从本可执行文件所在目录逐级向上，找同时含 `CMakeLists.txt` 与 `.git` 的仓库根 → `<仓库根>\tmp`。
	/// 惰性解析：首次调用才解析并缓存（两侧红态可分别观察）。找不到仓库根抛 `std::runtime_error`，
	/// 文案含「找不到仓库根，请设 CASCADED_TMP_DIR」；**不退回 %TEMP%**（静默降级会重新写 C 盘）。
	/// </summary>
	class CascadedTemp
	{
	public:
		/// <summary>解析并缓存临时根；目录不存在时创建。解析失败抛 std::runtime_error。</summary>
		static std::filesystem::path const& Root();
	};
}
