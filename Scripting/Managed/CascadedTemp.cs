using System;
using System.IO;
using System.Reflection;

namespace Scripting.Managed
{
    /// <summary>
    /// 统一临时根（temp-dirs-to-workspace design D1）。解析顺序：
    /// ① 环境变量 `CASCADED_TMP_DIR`（已设且非空）→ 直接用它；
    /// ② 从本程序集所在目录逐级向上，找同时含 `CMakeLists.txt` 与 `.git` 的仓库根 → `<仓库根>\tmp`。
    /// 起点用 `Assembly.GetExecutingAssembly().Location`，空则 `Environment.ProcessPath`（既有先例
    /// `EditorService.ResolveEditorWebRoot`）；**禁用 `AppContext.BaseDirectory`**（hostfxr 宿主下实测为空串）。
    /// 惰性解析：首次调用才解析并缓存。找不到仓库根抛 `InvalidOperationException`，文案含
    /// 「找不到仓库根，请设 CASCADED_TMP_DIR」；**不退回系统临时目录**（静默降级会重新写 C 盘）。
    /// </summary>
    internal static class CascadedTemp
    {
        private static string s_root;

        /// <summary>解析并缓存临时根；目录不存在时创建。解析失败抛 InvalidOperationException。</summary>
        internal static string Root
        {
            get
            {
                string root = s_root;
                if (root == null)
                {
                    root = ResolveRoot();
                    s_root = root;
                }
                return root;
            }
        }

        private static string ResolveRoot()
        {
            // ① 环境变量优先（绝对路径口径，不再推导仓库根）。
            string overrideRoot = Environment.GetEnvironmentVariable("CASCADED_TMP_DIR");
            if (!string.IsNullOrEmpty(overrideRoot))
            {
                string fullPath = Path.GetFullPath(overrideRoot);
                Directory.CreateDirectory(fullPath);
                return fullPath;
            }
            // ② 从程序集位置向上找仓库根（bin → x64-debug → build → out → 仓库根）。
            string repositoryRoot = FindRepositoryRoot(AssemblyDirectory());
            if (repositoryRoot == null)
            {
                throw new InvalidOperationException(
                    "找不到仓库根，请设 CASCADED_TMP_DIR（从程序集位置向上未找到同时含 CMakeLists.txt 与 .git 的目录）");
            }
            // ③ 仓库根下的 tmp/。
            string tmpRoot = Path.Combine(repositoryRoot, "tmp");
            Directory.CreateDirectory(tmpRoot);
            return tmpRoot;
        }

        /// <summary>程序集所在目录；`Location` 为空（单文件/特殊宿主）时退回进程可执行文件路径。</summary>
        private static string AssemblyDirectory()
        {
            string location = Assembly.GetExecutingAssembly().Location;
            if (!string.IsNullOrEmpty(location))
            {
                return Path.GetDirectoryName(location);
            }
            string processPath = Environment.ProcessPath;
            if (!string.IsNullOrEmpty(processPath))
            {
                return Path.GetDirectoryName(processPath);
            }
            return null;
        }

        private static string FindRepositoryRoot(string startDirectory)
        {
            if (string.IsNullOrEmpty(startDirectory))
            {
                return null;
            }
            DirectoryInfo current = new DirectoryInfo(startDirectory);
            while (current != null)
            {
                string candidate = current.FullName;
                if (File.Exists(Path.Combine(candidate, "CMakeLists.txt")) &&
                    (Directory.Exists(Path.Combine(candidate, ".git")) || File.Exists(Path.Combine(candidate, ".git"))))
                {
                    return candidate;
                }
                current = current.Parent;
            }
            return null;
        }
    }
}
