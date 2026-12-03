#include <CascadedTemp.h>
#include <Windows.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace cacore
{
	namespace
	{
		// 读环境变量；未设或空串返回空。用宽字符接口，路径里有中文也不丢字。
		std::wstring ReadEnvironment(wchar_t const* name)
		{
			DWORD const required = ::GetEnvironmentVariableW(name, nullptr, 0);
			if (required == 0)
			{
				return {};
			}
			std::wstring value(required, L'\0');
			DWORD const written = ::GetEnvironmentVariableW(name, value.data(), required);
			if (written == 0 || written >= required)
			{
				return {};
			}
			value.resize(written);
			return value;
		}

		// 可执行文件所在目录（bin）。GetModuleFileNameW 在路径超长时返回缓冲区大小并要求扩容。
		std::filesystem::path ModuleDirectory()
		{
			std::vector<wchar_t> buffer(MAX_PATH);
			while (true)
			{
				DWORD const length =
					::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
				if (length == 0)
				{
					return {};
				}
				if (length < buffer.size())
				{
					return std::filesystem::path(std::wstring(buffer.data(), length)).parent_path();
				}
				buffer.resize(buffer.size() * 2);
			}
		}

		// 从 start 逐级向上找仓库根（标记：CMakeLists.txt + .git）；找不到返回空路径。
		std::filesystem::path FindRepositoryRoot(std::filesystem::path start)
		{
			std::error_code ignored;
			while (!start.empty())
			{
				if (std::filesystem::exists(start / "CMakeLists.txt", ignored) &&
				    std::filesystem::exists(start / ".git", ignored))
				{
					return start;
				}
				std::filesystem::path const parent = start.parent_path();
				if (parent == start)
				{
					break;
				}
				start = parent;
			}
			return {};
		}

		std::filesystem::path ResolveRoot()
		{
			// ① 环境变量优先（绝对路径口径，不再推导仓库根）。
			std::wstring const overrideRoot = ReadEnvironment(L"CASCADED_TMP_DIR");
			if (!overrideRoot.empty())
			{
				std::filesystem::path root(overrideRoot);
				std::error_code ignored;
				std::filesystem::create_directories(root, ignored);
				return root;
			}
			// ② 从模块位置向上找仓库根（bin → x64-debug → build → out → 仓库根）。
			std::filesystem::path const repositoryRoot = FindRepositoryRoot(ModuleDirectory());
			if (repositoryRoot.empty())
			{
				throw std::runtime_error("找不到仓库根，请设 CASCADED_TMP_DIR");
			}
			// ③ 仓库根下的 tmp/。
			std::filesystem::path const tmpRoot = repositoryRoot / "tmp";
			std::error_code ignored;
			std::filesystem::create_directories(tmpRoot, ignored);
			return tmpRoot;
		}
	}

	std::filesystem::path const& CascadedTemp::Root()
	{
		// 函数内静态：首次调用才解析，之后缓存；解析抛异常时静态保持未初始化，下次调用会重试。
		static std::filesystem::path const root = ResolveRoot();
		return root;
	}
}
