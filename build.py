#!/usr/bin/env python3
"""CascadedEngine build script with automatic MSVC environment setup.

Usage:
    python build.py                 # configure + build (all targets, RelWithDebInfo)
    python build.py --no-configure  # build only (skip cmake configure)
    python build.py --config Debug  # use the Debug configuration (validation layers enabled)
    python build.py TargetName      # build a specific target
    python build.py --offline-fetch # configure 时不去碰依赖的远端（本机连不上 github 时用）
    python build.py --without-managed # 显式跳过托管侧（C#）：产物目录里不会有 Scripting.Managed.dll

`--offline-fetch` 做两件事：给 configure 传 `FETCHCONTENT_UPDATES_DISCONNECTED=ON`（跳过每个依赖的
update 步 —— 那一步是 `git fetch`，本机连不上 github 时会以
`fatal: unable to access 'https://github.com/…': Could not connect to server` 失败），并把
`FETCHCONTENT_SOURCE_DIR_STB` 指向已经拉好的 `<构建目录>/_deps/stb-src`（`stb` 用的是 `GIT_TAG master`，
只有它每次 configure 都要联网）。不带这个开关时行为与从前完全一样。

生成物只落构建目录（`out/build/<预设>/codegen/<模块>/`），源码树里没有生成代码：既没有"写回仓库"的开关，
也没有"与入库副本逐字节对拍"这一步。
"""

import os
import sys
import subprocess
import json
import re
import shlex
import shutil
import tempfile
import hashlib
import time
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

PROJECT_DIR = Path(__file__).parent.resolve()

# The build log is read back and printed verbatim (run_msvc). Compiler diagnostics and static_assert
# messages can contain non-ASCII text, and the default console encoding on Windows (cp1252 / cp936)
# cannot represent it: `print()` then raised UnicodeEncodeError INSIDE the error-reporting path, so the
# real compile error was replaced by a Python traceback and the log file stayed behind on disk.
# Measured 2026-10-03: a failing CoreTests compile printed
#   UnicodeEncodeError: 'charmap' codec can't encode characters in position 2150-2169
# instead of the C2248 diagnostic. Force UTF-8 on both streams; characters the console still cannot
# represent are replaced rather than raising.
for _stream in (sys.stdout, sys.stderr):
    _stream.reconfigure(encoding="utf-8", errors="replace")

# config name -> CMake preset name (preset sets binaryDir to out/build/<preset>)
CONFIGS = {
    "RelWithDebInfo": "x64-relWithDebugInfo",
    "Debug": "x64-debug",
}
DEFAULT_CONFIG = "RelWithDebInfo"

BUILD_DIR: Path | None = None
NINJA_FILE: Path | None = None

# Codegen manifest: header (relative to PROJECT_DIR, the file the sidecar parses), the type name, and
# the CMake module root that owns it (used to pick that module's compile env from compile_commands.json).
# The manifest points at the self-contained fixture under Tools/CodeGen/ so the build-time path still has a
# subject without coupling to engine headers. 产物落构建目录、并且真的被编译单元消费（CoreTests 里断言它），
# 所以这一行查的是真东西 —— 不是生成一份没人读的文件。
CODEGEN_ANNOTATED = [
    # (header, type, owner directory): 归属目录是**真正编译（消费）这个类型**的模块，它同时决定两件事：
    # 用谁的编译环境解析（见 _env_for_root），以及产物落在构建目录的 `codegen/<归属目录，/ 换成 _>/`。
    # 两个自包含夹具的头文件放在 Tools/CodeGen/ 下，但产物是被 Test/CoreTests 的编译单元 include 的，
    # 所以归属写 Test/CoreTests。写"头文件所在的目录"会推不出环境 —— 生成器已经是独立工程，引擎的
    # compile_commands.json 里没有它的编译单元，那样只能靠一张手写的借用表，而基线规格禁止手写清单。
    ("Tools/CodeGen/TestEmit.h", "EmitSample", "Test/CoreTests"),
    # The classification fixture (typedef vs keyword spellings).
    ("Tools/CodeGen/TestKinds.h", "Kinds", "Test/CoreTests"),
    # 私有成员 + 类内友元入口（`CA_CODEGEN_FRIEND`）：出码要成功，而且消费单元里要能编译 ——
    # 后者才证明那四条 friend 声明真的把访问权开了。
    ("Tools/CodeGen/TestPrivate.h", "FriendLike", "Test/CoreTests"),
    # 8.7 的 TResource 对拍夹具：这个头 include `CAResource/IResource.h`，所以它依赖 CoreTests 那条
    # `CAGeneralReourceSystem_Interface`（给 Test/CoreTests 的环境带来 `GeneralResources/header`）。
    ("Tools/CodeGen/TestResource.h", "NewRes", "Test/CoreTests"),
    ("Tools/CodeGen/TestResource.h", "SequenceRes", "Test/CoreTests"),
    # csharp-render-binding-foundations 任务 1.1：`HashObj<T>` 的正向夹具。`RenderHashable`
    # 带 `CA_REFLECT(serializable)`，消费头 `BindableShapes.RenderFoundation.h` include 生成的
    # `RenderHashable.codegen.h`（显式哈希来源必须在消费翻译单元里可见）。
    ("Tools/CodeGen/BindableShapes.RenderTypes.h", "RenderHashable", "Test/CoreTests"),
    # The container fixture, consumed by a real engine target
    # (Interface/RenderInterface/private/TestContainerAssertions.cpp).
    ("Interface/RenderInterface/private/TestContainer.h", "Containers", "Interface/RenderInterface"),
    ("Interface/RenderInterface/private/TestContainer.h", "HasFloat", "Interface/RenderInterface"),
    # 容器里装结构体（结构体内部还有无序容器）——撤除退出码 12 那条拒绝的指称对象。
    ("Interface/RenderInterface/private/TestContainer.h", "Inner", "Interface/RenderInterface"),
    ("Interface/RenderInterface/private/TestContainer.h", "Outer", "Interface/RenderInterface"),
    # 定长数组（castl::array / C 数组）：读取路径按位置覆写，不调用 clear()。
    ("Interface/RenderInterface/private/TestContainer.h", "FixedArrays", "Interface/RenderInterface"),
    # CPipelineStateObject 一族（含嵌套类型 StencilStates 与 castl::array 成员）。
    ("Interface/RenderInterface/header/CPipelineStateObject.h", "RasterizerStates", "Interface/RenderInterface"),
    ("Interface/RenderInterface/header/CPipelineStateObject.h", "DepthStencilStates", "Interface/RenderInterface"),
    ("Interface/RenderInterface/header/CPipelineStateObject.h", "StencilStates", "Interface/RenderInterface"),
    ("Interface/RenderInterface/header/CPipelineStateObject.h", "SingleColorAttachmentBlendStates", "Interface/RenderInterface"),
    ("Interface/RenderInterface/header/CPipelineStateObject.h", "ColorAttachmentsBlendStates", "Interface/RenderInterface"),
    ("Interface/RenderInterface/header/CPipelineStateObject.h", "CPipelineStateObject", "Interface/RenderInterface"),
    # 顶点输入描述：它们当哈希键用（`HashObj<VertexInputsDescriptor>` 是 D3D12 GPUGraph 那几个映射的键），
    # 换哈希驱动时是过不了新驱动的两个宿主之一（另一个是 `ResourceHandleKeyData`），所以要生成特化。
    ("Interface/RenderInterface/header/CVertexInputDescriptor.h", "VertexAttribute", "Interface/RenderInterface"),
    ("Interface/RenderInterface/header/CVertexInputDescriptor.h", "VertexInputsDescriptor", "Interface/RenderInterface"),
    # 句柄的键（值语义；两个句柄类自己有 `shared_ptr` 成员、进不了生成表，在头里手写哈希特化）。
    ("Interface/RenderInterface/header/ShaderResourceHandle.h", "ResourceHandleKeyData", "Interface/RenderInterface"),
    # 换哈希驱动时逐个量出来的"要当键用、却还没标注"的宿主（built 目标里一共就这几个）：
    # `HashObj<InputAssemblyStates>` / `HashObj<RectSate>` / `HashObj<ViewRectData>` /
    # `HashObj<TextureSamplerDescriptor>` / `shared_dic<ShaderInfo, …>`。
    ("Interface/RenderInterface/header/CVertexInputDescriptor.h", "InputAssemblyStates", "Interface/RenderInterface"),
    ("Interface/RenderInterface/header/CPipelineStateObject.h", "RectSate", "Interface/RenderInterface"),
    ("Interface/RenderInterface/header/TextureSampler.h", "TextureSamplerDescriptor", "Interface/RenderInterface"),
    ("Interface/RenderInterface/header/ShaderProvider.h", "ShaderInfo", "Interface/RenderInterface"),
    # 曾经进不了清单的四个键类型 —— 解析它们那两个头时工具会以 exit 6 拒收（头自身或链上有错误级诊断）。
    # 那些诊断已经清掉（`openspec/changes/archive/2026-10-07-clear-codegen-parse-blockers/` 记录了每一处的红态与绿态读数），
    # 所以它们和别的键类型一样进生成表，手写 `custom_hash_trait` 特化随之删除。
    ("Interface/RenderInterface/header/GPUGraph.h", "ViewRectData", "Interface/RenderInterface"),
    ("D3D12RenderBackend/private/GPUGraph/GPUPipelineInstance.h", "GPUPipelineStateKey", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/GPUGraph/GPUPipelineInstance.h", "VertexInputBindingData", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/GPUGraph/GPUPipelineInstance.h", "InputElementDesc", "D3D12RenderBackend",
     "graphics_backend::VertexInputBindingData::InputElementDesc"),
    # SHA-256 摘要（ShaderLibrary 的键类型）：嵌套在 cahash::sha256_hash 里。
    # ShaderCompiler 的数据模型：ShaderLibrary 的映射值类型（ShaderStructData 等）在它里面，
    # 编译环境取自 ShaderCompilerSlang 的编译单元（唯一包含它的编译单元）。
    ("Interface/ShaderCompiler/header/Compiler.h", "UniformElement", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderStructUniforms", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "BufferData", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderTextureData", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "SubStructReference", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderStructData", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderEntryUsage", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderRangeUsage", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderResourceBinding", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderBindingHierarchy", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderSpaceResourceStats", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "BindingDesc", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "BufferBindingDesc", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderSpaceInfo", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderBindingInfo", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "UniformGroup", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "UniformBufferData", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderResourceGroups", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "TextureData", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "SamplerData", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderBufferData", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderBindingSpaceData", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderVertexAttributeData", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderReflectionData", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderProgramData", "ShaderCompilerSlang"),
    ("Interface/ShaderCompiler/header/Compiler.h", "ShaderCompileTargetResult", "ShaderCompilerSlang"),
    ("CACore/header/CACore/CAHash.h", "result_type", "CACore", "cahash::sha256_hash::result_type"),
    # ShaderLibrary（Vulkan 后端）：四个无序映射，以及它们装的那一整条数据链。
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "ShaderLibrary", "VulkanRenderBackendNew"),
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "VulkanShaderCode", "VulkanRenderBackendNew"),
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "VulkanShaderFileInfo", "VulkanRenderBackendNew"),
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "ProgramInfo", "VulkanRenderBackendNew"),
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "VulkanShaderResourceBindingInfo", "VulkanRenderBackendNew"),
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "VulkanDescriptorSetLayoutInfo", "VulkanRenderBackendNew"),
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "VulkanDescriptorBinding", "VulkanRenderBackendNew"),
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "VulkanCBufferBindingInfo", "VulkanRenderBackendNew"),
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "VulkanImageBindingInfo", "VulkanRenderBackendNew"),
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "VulkanBufferBindingInfo", "VulkanRenderBackendNew"),
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "VulkanSamplerBindingInfo", "VulkanRenderBackendNew"),
    ("VulkanRenderBackendNew/private/ShaderLibrary/ShaderLibrary.h", "VulkanStructBindingInfo", "VulkanRenderBackendNew"),
    # ShaderLibrary（D3D12 后端）：同一族的另一份实现，含 ComPtr<ID3DBlob> 成员。
    ("D3D12RenderBackend/private/ShaderLibrary/ShaderLibrary.h", "ShaderLibrary", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/ShaderLibrary/ShaderLibrary.h", "ShaderSourceKey", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/ShaderLibrary/ShaderLibrary.h", "CBufferBindingInfo", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/ShaderLibrary/ShaderLibrary.h", "ImageBindingInfo", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/ShaderLibrary/ShaderLibrary.h", "BufferBindingInfo", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/ShaderLibrary/ShaderLibrary.h", "SamplerBindingInfo", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/ShaderLibrary/ShaderLibrary.h", "StructBindingInfos", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/ShaderLibrary/ShaderLibrary.h", "ShaderResourceBindingInfo", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/ShaderLibrary/ShaderLibrary.h", "ShaderFileInfo", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/ShaderLibrary/ShaderLibrary.h", "ProgramInfo", "D3D12RenderBackend"),
    ("D3D12RenderBackend/private/ShaderLibrary/ShaderLibrary.h", "ShaderCode", "D3D12RenderBackend"),
    # ShaderSetData 故意不在清单里：它有一个非拥有的指针成员（`reflectionData`），指针成员在发序列化 /
    # 哈希时会被工具拒绝（退出码 15，点名该成员），而这个类型只是 `GetShaderCodes()` 的临时返回值、
    # 不参与落盘。原因与红态读数记在 change 的 design「已知边界」一节。
    # The wrapper fixture needs `Hasher.h` -> `<sha256.h>`, which only CACore's compile units carry.
    ("CACore/private/TestWrapper.h", "Holder", "CACore"),
    # The first real engine type.
    ("Interface/RenderInterface/header/GPUBuffer.h", "GPUBufferDescriptor", "Interface/RenderInterface"),
]


def codegen_generated_dir(owner_root: str) -> Path:
    """这个归属目录的产物落点：**构建目录**里的 `codegen/<模块>/`（模块名 = 归属目录把 `/` 换成 `_`）。"""
    return BUILD_DIR / "codegen" / owner_root.replace("\\", "/").strip("/").replace("/", "_")


# 每个产物都在构建期生成，并**逐份确认工具真的写出了它**（`CodeGen wrote:` 名单）。从前只有反射发射器
# 由 build.py 驱动，序列化与哈希两个发射器在构建期完全没跑过：改写它们却不重新生成入库副本，
# GeneratedSerializerTest 与 GeneratedHashTest 照样过、构建照样绿 —— 三分之二的生成链当时没有任何构建期证据。
# 这一列是产物的**文件名中段**，现在只有一项 —— 一个类型一份 `<类型名>.codegen.h`（反射 / 序列化 / 哈希
# 三节都在同一个文件里，工具那边一次 `--emit-all --out-dir` 调用写出它）。保留"名单"这个形状，是因为下面
# 几处都是按名单逐份核对存在性、逐份算哈希；从前它是三个后缀（`.Reflection.h` / `.Serialization.h` /
# `.Hash.h`），合并之后"这一行该写几份"这件事只剩一个答案。
CODEGEN_PRODUCTS = ["codegen"]

# 生成段的并发上限：每个 CodeGen.exe 实测常驻约 80 MB，8 个约 640 MB；再多就是跟编译抢内存与磁盘。
# 实际取 min(条目数, 本值, 逻辑核数 / 4)，见 codegen() 第二遍。
CODEGEN_MAX_WORKERS = 8

# 生成器把它这一次**真正读过的文件**打成这样的行（见 CodeGenMain.cpp 的 InclusionCollector）。
# build.py 把这些文件逐个算哈希进账本 —— 只哈希清单里那一个头是不够的。
CODEGEN_DEPS_PREFIX = "CodeGen deps: "
CODEGEN_WROTE_PREFIX = "CodeGen wrote: "

# 冷启动占位。清单里有不少行的头会**直接 include 别的行的生成物**（`Interface/ShaderCompiler/header/
# Compiler.h` 一个头就 include 了 24 份），而生成它自己又必须先解析那个头 —— 构建目录是空的时候这是个
# 死循环。实测（那是在"一个类型一份产物"之前测的，当时 ShaderCompilerSlang 名下有 72 份）：把它的产物
# 挪走再构建，**47 行**以退出码 6 失败（不是那一个模块的 24 行），因为失败会顺着 include 链扩散。
# 处置：登记一行要跑的时候，先给它那一份产物放一个占位文件（只在"文件不存在或还是占位内容"时放），
# 让别的行的 `#include` 解析得到；真正的产物随后由工具用改名覆盖它。失败的行的占位文件会被删掉，
# 免得空头留在包含路径上让编译阶段看到莫名其妙的东西。
CODEGEN_PLACEHOLDER = "// CodeGen 占位文件：冷启动时先让 #include 找得到，成功的产物会覆盖它。\n"

# Extra include roots the sidecar needs on top of the module env:
#   CACore/header          — the fixtures include CodeGenMeta.h, which lives in CACore/header and is NOT on
#                            the CodeGen tool's own include path.
#   Tools/CodeGen/clang_shim — a parse-time shim for the headers vendored libclang is missing. Its
#                            `cpuid.h` covers the `#include <cpuid.h>` that the Windows SDK's DirectXMath.h
#                            takes under clang's identity (`cpuid.h` is a clang RESOURCE header, and the
#                            vendored LLVM here ships no resource dir). Without it, parsing the D3D12
#                            module's own headers fails with exit 6.
CODEGEN_EXTRA_INCLUDES = ["CACore/header", "Tools/CodeGen/clang_shim"]

# Extra DEFINES for the sidecar's parse (never for the engine build):
#   _CRT_USE_BUILTIN_OFFSETOF — the UCRT `stddef.h` expands `offsetof` to the
#   null-pointer-dereference form whenever `_MSC_VER` is defined (`#if defined _MSC_VER &&
#   !defined _CRT_USE_BUILTIN_OFFSETOF`), and clang defines `_MSC_VER` on MSVC targets. MSVC folds
#   that pattern itself, clang cannot: every generated `static constexpr CodeGenFieldInfo arr[…]`
#   that uses `offsetof` then fails with "constexpr variable … must be initialized by a constant
#   expression" (measured: two errors without the define, exit 0 with it). Defining the macro makes
#   `offsetof` expand to `__builtin_offsetof`, which is what clang's own `stddef.h` uses.
#   Measured on the parse path only — the generated products keep saying `offsetof`, so MSVC's
#   compilation of them is unchanged.
CODEGEN_EXTRA_DEFINES = ["-D_CRT_USE_BUILTIN_OFFSETOF"]

COMSPEC = os.environ.get("COMSPEC", r"C:\Windows\System32\cmd.exe")


def find_vs_path() -> Path:
    # 工具集钉在 VS2022（17.x）/ MSVC 14.44：2026-11-24 的 VS 更新把默认工具集换成 14.52，而 14.52 对
    # `castl::string_literal` 这种 constexpr NTTP 写法有回归（Main.cpp 多处 CANAME 报 C2975
    # "'n' invalid template argument"，不是本 change 引入的代码）。这里按版本范围选 17.x，避免动现有 C++；
    # 构建期 CodeGen 的 libclang 已升到 LLVM 21，能解析 14.44 的 STL。
    vswhere = (
        Path("C:/Program Files (x86)")
        / "Microsoft Visual Studio"
        / "Installer"
        / "vswhere.exe"
    )
    if vswhere.exists():
        r = subprocess.run(
            [str(vswhere), "-latest", "-version", "[17.0,18.0)", "-property", "installationPath"],
            capture_output=True, text=True,
        )
        if r.returncode == 0 and r.stdout.strip():
            return Path(r.stdout.strip())
    for p in (
        # VS2022 在前：与上面 vswhere 的版本范围同一意图（14.52 的 NTTP 回归）。
        r"C:\Program Files\Microsoft Visual Studio\2022\Community",
        r"C:\Program Files\Microsoft Visual Studio\18\Community",
    ):
        pp = Path(p)
        if (pp / "VC" / "Auxiliary" / "Build" / "vcvars64.bat").exists():
            return pp
    raise FileNotFoundError("Visual Studio not found.")


def _write_bat(cmd: str, log_file: str | None = None) -> Path:
    vs = find_vs_path()
    v = vs / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
    ninja = (
        vs / "Common7" / "IDE" / "CommonExtensions"
        / "Microsoft" / "CMake" / "Ninja"
    )
    # Find MSVC toolchain binary directory
    msvc_base = vs / "VC" / "Tools" / "MSVC"
    msvc_ver = sorted(msvc_base.glob("*"), reverse=True)
    msvc_bin = msvc_ver[0] / "bin" / "Hostx64" / "x64" if msvc_ver else None

    lines = [
        "@echo off",
        # Sanitize PATH: MSYS2 injects entries that confuse cmd.exe parser.
        # Keep only Windows system paths before loading vcvars.
        'set "PATH=%SystemRoot%\\system32;%SystemRoot%;%SystemRoot%\\System32\\Wbem;%SystemRoot%\\System32\\WindowsPowerShell\\v1.0"',
        # Add vswhere path so vcvars can find VS installation
        'set "PATH=%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer;%PATH%"',
        f'call "{v}" >nul 2>&1',
        "if %ERRORLEVEL% NEQ 0 (echo VCVARS FAILED & exit /b 1)",
    ]
    if ninja.exists():
        lines.append(f'set "PATH={ninja};%PATH%"')
    # Ensure cmake is in PATH (removed by sanitization, not added by vcvars)
    cmake_bin = Path(r"C:\Program Files\CMake\bin")
    if cmake_bin.exists():
        lines.append(f'set "PATH={cmake_bin};%PATH%"')
    # Ensure git is in PATH — CMake FetchContent/CPM runs git during configure
    # (e.g. stb populate update step); sanitization removed it.
    # Only Git\cmd is added: Git\mingw64\bin\git.exe fails to exec subcommands
    # (submodule etc.) from a plain cmd environment (exit 123), while the
    # cmd\git.exe shim resolves its real binary internally and works.
    git_cmd = Path(r"C:\Program Files\Git\cmd")
    if git_cmd.exists():
        lines.append(f'set "PATH={git_cmd};%PATH%"')
    # Ensure MSVC compiler is in PATH (vcvars may fail silently in some environments)
    if msvc_bin and msvc_bin.exists():
        lines.append(f'set "PATH={msvc_bin};%PATH%"')
        # Also set CC/CXX as fallback
        lines.append(f'set "CC={msvc_bin}\\cl.exe"')
        lines.append(f'set "CXX={msvc_bin}\\cl.exe"')
    lines.append(f'{PROJECT_DIR.drive}')
    lines.append(f'cd /d "{PROJECT_DIR}"')
    if log_file:
        lines.append(f'{cmd} > "{PROJECT_DIR / "tmp" / log_file}" 2>&1')
    else:
        lines.append(cmd)
    lines.append("exit /b %ERRORLEVEL%")

    # 一切临时产物落 `<仓库根>\tmp`（工作区临时目录规矩）：仓库根不留构建脚本/日志。
    tmp_dir = PROJECT_DIR / "tmp"
    tmp_dir.mkdir(parents=True, exist_ok=True)
    bat = tmp_dir / "_build_run.bat"
    bat.write_text("\r\n".join(lines) + "\r\n", encoding="ascii")
    return bat


def run_msvc(cmd: str, log_file: str | None = None) -> None:
    print(f"\n  {cmd}")
    bat = _write_bat(cmd, log_file)

    # cmd /c: MSYS2 may convert /c paths, but we pass Windows-style paths so it's safe.
    result = subprocess.run(
        ["cmd", "/c", str(bat)],
        cwd=str(PROJECT_DIR),
    )

    if log_file:
        log_path = PROJECT_DIR / "tmp" / log_file
        # The log is deleted whether or not printing it worked. It used to be
        # `print(...)` followed by `unlink()`: one failed print (a console encoding error) skipped the
        # deletion, the bat APPENDED to the leftover file on every later run, and every subsequent build
        # printed its own diagnostics on top of the previous run's — which is how a stale error message
        # from an already-fixed file kept looking like the current failure.
        try:
            if log_path.exists():
                print(log_path.read_text(encoding="utf-8", errors="replace"))
            else:
                print(f"  [WARNING] Log file not found: {log_file}")
        finally:
            log_path.unlink(missing_ok=True)

    if result.returncode != 0:
        print(f"\nERROR: command failed (exit {result.returncode})")
        print(f"  Bat file kept at: {bat}")
        sys.exit(result.returncode)
    bat.unlink(missing_ok=True)


def _sha256_file(path: Path) -> str:
    """文件内容指纹，给 codegen 段"输入没变就跳过"用。文件不存在返回空串 —— 空串不等于任何真实指纹，
    所以「入库的生成物被删掉」这种情况不会被当成"没变"。"""
    if not path.is_file():
        return ""
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _sha256_file_cached(path: Path, cache: dict) -> str:
    """`_sha256_file` 的带缓存版本：同一次构建里同一个文件只算一次。

    依赖名单在几十行之间大量重叠（实测 Vulkan 那一行就拉进 125 个仓库内的头），不缓存的话每一行都要
    把整套标准库重算一遍。
    """
    key = str(path)
    if key not in cache:
        cache[key] = _sha256_file(path)
    return cache[key]


def _dir_listing_hash(path: Path, cache: dict) -> str:
    """目录的**名字清单**哈希：只看这个目录下有哪些文件，不看内容。

    它防的是"新加一个同名头，把原来被读到的那个挡住" —— 依赖名单里存的是上一轮读过的路径，新文件出现
    不会改变那些路径的内容，只看名单发现不了。按名字清单判、不按修改时间判：`git checkout`、复制文件、
    切分支都会刷新时间，按时间判会把用不上这个头的行也一起重跑。
    """
    key = str(path)
    if key in cache:
        return cache[key]
    try:
        names = sorted(entry.name for entry in path.iterdir())
    except OSError:
        names = ["<unreadable>"]
    cache[key] = hashlib.sha256("\x00".join(names).encode("utf-8")).hexdigest()
    return cache[key]


def _include_dirs(env: list) -> list:
    """编译环境里的包含目录（`-I<dir>` / `/I<dir>`），相对路径按仓库根解开。"""
    dirs: list = []
    for arg in env:
        for prefix in ("-I", "/I"):
            if arg.startswith(prefix) and len(arg) > len(prefix):
                path = Path(arg[len(prefix):])
                dirs.append(path if path.is_absolute() else PROJECT_DIR / path)
                break
    return dirs


def _codegen_row_fingerprint(tool_fp: str, header_path: Path, env_fp: str, dep_paths: list,
                             include_dirs: list, outputs: dict, cache: dict) -> dict:
    """一条清单的全部输入：工具二进制、被解析的头、**生成器真正读过的每个文件**、编译环境、包含目录的
    名字清单、上一轮的产物。

    是一个**普通函数、不是循环里的闭包**：登记要跑的条目时先把参数存下来，记账发生在并发跑完之后，
    闭包那时看到的会是循环最后一次赋的值（即最后一行的路径），指纹就会张冠李戴。

    `deps` 是本条的要害：产物字节由整条包含链决定。只哈希清单里那一个文件的话，改它 include 的依赖头
    会被判"没变"而跳过 —— 编译继续吃上一轮的产物，构建却报成功（实测 63 行里有 62 行会这样被跳过）。
    """
    return {
        "tool": tool_fp,
        "header": _sha256_file_cached(header_path, cache),
        "env": env_fp,
        "deps": {p: _sha256_file_cached(Path(p), cache) for p in dep_paths},
        "dirs": {str(d): _dir_listing_hash(d, cache) for d in include_dirs},
        "out": {s: _sha256_file_cached(p, cache) for s, p in outputs.items()},
    }


def configure_inputs_changed() -> str:
    """CMake 的配置输入里，有没有比 build.ninja 更新的。返回文件名 = 该重配；返回空串 = 可以跳过。

    判据是文件的修改时间，不是"我记得上次配过"：新增或改过任何 `CMakeLists.txt` / `*.cmake` /
    `CMakePresets.json` 都会让这里返回文件名，于是照旧重配。
    """
    if not NINJA_FILE.exists():
        return "build.ninja 不存在"
    ninja_mtime = NINJA_FILE.stat().st_mtime
    candidates = [PROJECT_DIR / "CMakePresets.json"]
    for pattern in ("CMakeLists.txt", "*.cmake"):
        for p in PROJECT_DIR.rglob(pattern):
            parts = p.parts
            if "out" in parts or "_deps" in parts or ".git" in parts:
                continue
            candidates.append(p)
    for p in candidates:
        if p.is_file() and p.stat().st_mtime > ninja_mtime:
            return str(p.relative_to(PROJECT_DIR))
    return ""


def configure(offline_fetch: bool = False, with_tracy: bool = False) -> None:
    print("=" * 60)
    print("[1/2] Configuring CMake...")
    print("=" * 60)
    # GIT_EXECUTABLE pinned to Git\cmd\git.exe: a stale cache entry pointing at
    # Git\mingw64\bin\git.exe makes FetchContent's `git submodule update`
    # fail with "submodule appears to be a git command" (that binary cannot
    # exec subcommands from a plain cmd environment).
    # Quoted: the path contains a space — without quotes cmd splits it and
    # CMake misreads the tail ("Files/Git/...") as a source directory.
    git = '"C:/Program Files/Git/cmd/git.exe"'
    # `--offline-fetch`：本机连不上 github 时用。`FETCHCONTENT_UPDATES_DISCONNECTED=ON` 跳过每个依赖的
    # update 步（就是那次 `git fetch`），`FETCHCONTENT_SOURCE_DIR_STB` 让 stb 直接用已经拉好的源码 ——
    # 只有它用 `GIT_TAG master`，每次 configure 都会联网。两句都写在这里，别再手改 CMakeCache.txt。
    offline = ""
    if offline_fetch:
        stb_src = BUILD_DIR / "_deps" / "stb-src"
        offline = (" -DFETCHCONTENT_UPDATES_DISCONNECTED=ON"
                   f" -DFETCHCONTENT_SOURCE_DIR_STB={stb_src}")
        print(f"  离线模式：不跑依赖的 update 步；stb 用本地源码 {stb_src}")
    offline += " -DCA_WITH_TRACY:BOOL=" + ("ON" if with_tracy else "OFF")
    # Check for init cache file
    init_cache = PROJECT_DIR / "_init_cache.cmake"
    if init_cache.exists():
        run_msvc(f"cmake -S {PROJECT_DIR} -B {BUILD_DIR} -G Ninja -DCMAKE_BUILD_TYPE={config} -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -C {init_cache} -DGIT_EXECUTABLE={git}{offline}",
                 "_build_configure.log")
    else:
        run_msvc(f"cmake --preset {CONFIGS[config]} -DGIT_EXECUTABLE={git}{offline}", "_build_configure.log")


def patch_ninja() -> None:
    if not NINJA_FILE.exists():
        return
    print("  Patching build.ninja for CMake 4.x compatibility...")
    text = NINJA_FILE.read_text(encoding="utf-8")
    cmake_long = r"C:\Program Files\CMake\bin\cmake.exe"
    inner = f'@echo off\r\nfor %A in ("{cmake_long}") do @echo %~sA'
    bat = PROJECT_DIR / "_short_path.bat"
    bat.write_text(inner + "\r\n", encoding="ascii")
    r = subprocess.run(
        ["cmd", "/c", str(bat)],
        capture_output=True, text=True,
    )
    bat.unlink(missing_ok=True)
    cmake_short = r.stdout.strip()
    if cmake_short:
        text = text.replace(cmake_long, cmake_short)

    fwd = lambda p: str(p).replace("\\", "/")
    for rel in (
        "_deps/directxtex-src/DirectXTex/Shaders/CompileShaders.cmd",
        "_deps/directxtex-src/DDSView/hlsl.cmd",
    ):
        abs_cmd = fwd(BUILD_DIR / rel)
        cmd_name = rel.rsplit("/", 1)[-1]
        text = text.replace(f" {cmd_name} >", f" {abs_cmd} >")
    NINJA_FILE.write_text(text, encoding="utf-8")


def ensure_codegen_tool() -> str | None:
    """保证 `CodeGen.exe` 比它的源码新（幂等）。返回错误串，或 None。

    抽出来给 `--update-ids` 复用：发号只需要工具 + compile_commands，不必先跑一次全量构建；
    而 `--update-ids` 是工具**后加**的能力 —— 工具旧了会使出"每个头都 libclang: parse failed
    (error=4)"这种误导性红态（旧 exe 不认识该参数，把 --lock/--scope/-I 当 clang 参数解析）。
    """
    sid_path = BUILD_DIR / "bin" / "CodeGen.exe"
    tool_build_dir = PROJECT_DIR / "out" / "build" / "codegen-tool"
    tool_inputs = [p for p in (PROJECT_DIR / "Tools" / "CodeGen").rglob("*")
                   if p.is_file() and p.suffix in (".cpp", ".h", ".hpp", ".txt", ".cmake")]
    if sid_path.exists() and all(p.stat().st_mtime <= sid_path.stat().st_mtime
                                 for p in tool_inputs if p.exists()):
        print("  (工具的源文件都没动 -> 跳过 `cmake --build --target CodeGen`，省一次 vcvars + ninja)",
              flush=True)
        return None
    try:
        run_msvc(f"cmake -S {PROJECT_DIR / 'Tools' / 'CodeGen'} -B {tool_build_dir} -G Ninja "
                 f"-DCMAKE_BUILD_TYPE={config} -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl "
                 f"-DCMAKE_RUNTIME_OUTPUT_DIRECTORY={BUILD_DIR / 'bin'}",
                 "_build_codegen_configure.log")
        run_msvc(f"cmake --build {tool_build_dir}", "_build_codegen_tool.log")
    except Exception as exc:  # noqa: BLE001 — 工具编不出来必须报成一句话，不是裸 traceback
        return f"编 CodeGen 工具失败：{type(exc).__name__}: {exc}"
    return None


def codegen(force: bool = False) -> list[str]:
    """Build-time CodeGen step: run the libclang sidecar
    over the annotated headers, feeding each owning module's exact compile env (include dirs + defines)
    so libclang lays the types out correctly. Runs in the MSVC environment (via run_msvc so it inherits
    vcvars + sanitized PATH).

    Returns a list of human-readable failures; the caller turns a non-empty list into a non-zero build
    exit (a real tool failure and a success must NOT be indistinguishable). **An empty
    manifest is a legitimate configuration, not a failure** (empty whitelist => EXIT 0, no
    output, must not block the build). Everything abnormal - sidecar missing, sidecar non-zero exit,
    no compile env for a module, missing compile_commands.json, tool reporting it wrote fewer products
    than the row expects - is a failure.

    产物只落构建目录（`out/build/<预设>/codegen/<模块>/`），**源码树里没有生成代码**，所以这里没有"写回
    仓库"的动作，也没有"与入库副本逐字节对拍"：入库副本正是"改了类型忘了重新生成"的温床。
    """
    print()
    print("=" * 60)
    print("[1.5] CodeGen: generating reflection headers for annotated types...")
    print("=" * 60)

    # The sidecar is a CMake build target; ensure it is built first (idempotent). It is a standalone
    # tool, not an engine DLL the tester loads — building it here is safe and does NOT cause the
    # "stale product" inconsistency the build.py single-target warning cares about.
    if const := ensure_codegen_tool():
        return [const]

    cc_file = BUILD_DIR / "compile_commands.json"
    if not cc_file.exists():
        return [f"compile_commands.json not found at {cc_file} (configure must export it)"]
    entries = json.loads(cc_file.read_text(encoding="utf-8"))

    if not CODEGEN_ANNOTATED:
        print("  manifest is empty: nothing to generate (legitimate configuration, not a failure)")
        return []

    gen_dir = BUILD_DIR / "codegen"
    gen_dir.mkdir(parents=True, exist_ok=True)
    sid = BUILD_DIR / "bin" / "CodeGen.exe"
    try:
        env_by_root = _compile_env_by_root(entries)
    except EnvError as exc:
        # A module whose compile units disagree about the macros is refused, not guessed at.
        return [str(exc)]
    extra = [f"-I{p}" for p in CODEGEN_EXTRA_INCLUDES] + list(CODEGEN_EXTRA_DEFINES)
    failures: list[str] = []

    # 「输入没变就跳过」的账本。键是清单那一行（含限定名列），值是把这一行的**全部输入**与**现有产物**
    # 一起算成的指纹：工具二进制、被解析的头、**生成器真正读过的每个文件**、编译环境、包含目录的名字
    # 清单、入库副本、上一轮的产物。少算哪一样，都会让"改了东西却继续用旧产物"变成静默的假绿 ——
    # 依赖名单那一项就是为此加的（实测：清单里 10 份头全都 include 了别的头，Vulkan 那份拉进 125 个）。
    # 全量重跑（`--codegen-all`）不读账本，行为与从前一致。
    stamp_path = BUILD_DIR / "codegen.stamp.json"
    stamp: dict = {}
    if not force and stamp_path.exists():
        try:
            stamp = json.loads(stamp_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            stamp = {}
    fresh_stamp: dict = {}
    tool_fp = _sha256_file(sid)
    # 工具二进制进了指纹：改一行 CodeGenMain.cpp 就等于"所有条目的输入都变了"，下一轮全量重生成。
    # 这是**故意保留**的安全规则 —— 试跑一条来推断"发射行为没变"曾实现过，实测被否决（见
    # docs/failed-approaches.md），因为它把"生成器改坏了"的唯一信号从"全量重跑"降成"一条样本"。
    skipped = 0
    ran = 0
    file_hashes: dict = {}   # 同一次构建里同一个文件只哈希一次（依赖名单在行与行之间高度重叠）

    # 第一遍：按清单顺序判定要跑哪些条目，并把每一行的输入固化下来。判定必须串行（账本读取与"老布局
    # 搬迁"都动文件系统），而且它很便宜；昂贵的是第二遍的解析。
    plan: list[dict] = []
    for index, row in enumerate(CODEGEN_ANNOTATED):
        # 清单的第 4 列是可选的「限定名」：工具按**最后一个非限定名**查找类型，而同一个 TU 里同名的
        # 类型很常见（实测：`result_type` 在 sha256 / komihash / STL 里都有）。带上这一列时，工具用
        # 它作为生成物里的类型名（`--qualified-name=`），避免生成的代码写上裸名字。
        rel_header, type_name, owner_root = row[0], row[1], row[2]
        qualified = row[3] if len(row) > 3 else None
        env = env_by_root.get(owner_root)
        if not env:
            failures.append(f"no compile env for module '{owner_root}' (type {type_name})")
            continue
        if not sid.exists():
            failures.append(f"codegen sidecar not found: {sid}")
            break

        env_fp = hashlib.sha256("\x00".join([*env, *extra, qualified or ""]).encode("utf-8")).hexdigest()
        header_path = PROJECT_DIR / rel_header
        # 产物按模块分目录：`out/build/<预设>/codegen/` 是所有条目共用的，而文件名只用类型名 ——
        # 清单里 `ShaderLibrary` 在 Vulkan 与 D3D12 各有一个、`ProgramInfo` 也是，两条会写同一个文件、
        # 互相覆盖（实测后果：账本里有一方的产物哈希永远对不上，每次构建都白重跑 4 条、51 秒）。
        out_dir = gen_dir / owner_root.replace("/", "_").replace("\\", "_")
        out_dir.mkdir(parents=True, exist_ok=True)
        row_key = json.dumps([rel_header, type_name, owner_root, qualified], ensure_ascii=False)
        outputs = {sfx: out_dir / f"{type_name}.{sfx}.h" for sfx in CODEGEN_PRODUCTS}
        # 老布局（产物直接躺在 codegen/ 根下、同名类型互相覆盖）里属于这一条的文件挪进新目录：
        # 换个路径不该让账本全部作废。挪进来的若不是这一条的产物（撞名的那种情况），下面照旧会重跑它。
        for sfx, new_path in outputs.items():
            legacy = gen_dir / f"{type_name}.{sfx}.h"
            if not new_path.exists() and legacy.exists():
                try:
                    legacy.replace(new_path)
                except OSError:
                    pass

        # 这一行的包含目录：编译环境里的那些 + 两个固定的额外根。目录的**名字清单**进指纹，用来发现
        # "新加一个同名头把旧头挡住"——依赖名单里存的是上一轮读过的路径，看不出新文件。
        include_dirs = _include_dirs(env) + _include_dirs(extra)

        cached = stamp.get(row_key)
        if not force and cached is not None:
            # 这一轮没跑工具，拿不到新的依赖名单，所以用**账本里记的那一份**重算：逐个文件比对内容哈希，
            # 少一个、改一个、目录里多出或少了文件，都算"输入变了"，这一行重跑。
            cached_deps = sorted((cached.get("deps") or {}))
            fp_args = (tool_fp, header_path, env_fp, cached_deps, include_dirs, outputs, file_hashes)
            if cached == _codegen_row_fingerprint(*fp_args) and all(cached["out"].values()):
                fresh_stamp[row_key] = cached
                skipped += 1
                continue
        # 要跑的条目在这里只**登记**，不启动 —— 跑是第二遍的事（并发），账本与失败汇总留在第三遍
        # （按清单顺序）。登记时先放占位文件：别的行要解析的头可能 include 这一行的产物，
        # 而第二遍是并发跑的，谁先谁后没有保证（见 CODEGEN_PLACEHOLDER 的注释）。
        for out_path in outputs.values():
            try:
                if not out_path.exists() or out_path.read_text(encoding="utf-8", errors="replace") == CODEGEN_PLACEHOLDER:
                    out_path.write_text(CODEGEN_PLACEHOLDER, encoding="utf-8")
            except OSError:
                pass   # 放不下占位不影响正确性：那一行的解析会以退出码 6 报出来
        plan.append({
            "index": index,
            "rel_header": rel_header,
            "type_name": type_name,
            "qualified": qualified,
            "env": env,
            "out_dir": out_dir,
            "outputs": outputs,
            "row_key": row_key,
            "header_path": header_path,
            "env_fp": env_fp,
            "include_dirs": include_dirs,
            "dep_paths": [],      # 由 run_row 从工具的输出里填
            "fp_cache": file_hashes,
        })

    # 第二遍：并发跑。上限 = min(条目数, CODEGEN_MAX_WORKERS, 逻辑核数 / 4)，每个进程实测常驻约 80 MB，
    # 32 逻辑核上取到 8。开工先打印用了几个，读数与日志对得上。
    ran = len(plan)
    run_failures: list[list[str]] = [[] for _ in plan]
    if plan:
        cores = os.cpu_count() or 4
        workers = max(1, min(len(plan), CODEGEN_MAX_WORKERS, max(1, cores // 4)))
        print(f"  codegen: 并发 {workers} 条（逻辑核 {cores}，上限 {CODEGEN_MAX_WORKERS}）", flush=True)

        def run_row_inner(entry: dict) -> list[str]:
            """跑一条清单：起**一次** CodeGen.exe（`--emit-all`，一次解析出一份含三节的产物），再核对它。"""
            row_failures: list[str] = []
            type_name = entry["type_name"]
            # 进度行打在**开始**时并立刻刷盘：重定向到日志时要能看出是"在推进"还是"卡住了"（实测为此
            # 误判过一次）。序号取清单序号 —— 并发下开始顺序仍是清单顺序，所以日志里是递增的。
            print(f"  [{entry['index'] + 1}/{len(CODEGEN_ANNOTATED)}] {type_name}", flush=True)
            # **不先删上一轮的产物**：产物所在的那个目录本身就在解析的包含路径上（`Compiler.h` 直接
            # `#include "UniformElement.codegen.h"`），先删就会让这一行的解析当场找不到文件
            # （实测：`--emit-all exit 6 … 'UniformElement.Serialization.h' file not found` —— 那条读数
            # 是在"一个类型一份产物"之前取的，当时那个头 include 的是旧的三个文件名）。
            # "工具退出码 0 却没写出产物"改用工具自己报的 `CodeGen wrote:` 名单来判断 —— 那比"先删掉
            # 再看有没有"更准，也不用动消费者读的那个目录。
            cmd = [str(sid), entry["rel_header"], type_name, *entry["env"], *extra,
                   "--emit-all", "--out-dir", str(entry["out_dir"])]
            if entry["qualified"]:
                cmd.append(f"--qualified-name={entry['qualified']}")
            # 诊断开关：把真正传给工具的命令行打出来（排查"清单里写了、生成物却没变"这类问题用）。
            if os.environ.get("CODEGEN_TRACE_CMD"):
                print("  cmd: " + " ".join(cmd), flush=True)
            try:
                proc = subprocess.run(cmd, cwd=str(PROJECT_DIR), capture_output=True,
                                      text=True, encoding="utf-8", errors="replace")
            except FileNotFoundError:
                return [f"codegen sidecar not found: {sid}"]
            if proc.returncode != 0:
                # 一次调用只写一份产物，所以失败也只报一条：工具非零退出时那一份还没提交
                # （它先写 `.tmp`，全部写完才改名），磁盘上不会留下半成品。
                if proc.returncode >= 0xC0000000:
                    # 这不是工具自己的退出码，是 Windows 的异常码（0xC0000135 = 找不到 DLL）。实测：
                    # 把 `out/build/<预设>/bin/libclang.dll` 挪走再强制全量生成，63 行全是这个码、
                    # stderr 是空的 —— 光印一个数字等于什么都没说，所以这里把最可能的原因点出来。
                    return [f"CodeGen 起不来（{type_name}）：退出码 {proc.returncode} "
                            f"(0x{proc.returncode:08X}) 是 Windows 的异常码，不是工具自己的退出码。"
                            f"多半是 `CodeGen.exe` 旁边缺 `libclang.dll` —— 检查 "
                            f"{sid.parent / 'libclang.dll'} 在不在，以及 CALIB_CLANG_DIR 指向的目录"]
                return [f"CodeGen '{type_name}' --emit-all exit {proc.returncode}: "
                        f"{(proc.stderr or '').strip()}"]
            # 工具报出它这一次真正读过的文件；这些文件进账本（下一轮按它们逐个比对内容哈希）。
            entry["dep_paths"] = [line[len(CODEGEN_DEPS_PREFIX):].strip()
                                  for line in (proc.stdout or "").splitlines()
                                  if line.startswith(CODEGEN_DEPS_PREFIX)]
            if not entry["dep_paths"]:
                # 拿不到名单就**不许记账**：记了就等于把"改了依赖头也不重跑"这个洞固化下来。
                return [f"CodeGen '{type_name}' --emit-all: 工具没有报出它读过的文件"
                        f"（没有 `{CODEGEN_DEPS_PREFIX}` 行）—— 拒绝为这一行记账，下次仍会重跑"]
            # 工具报出它这一次真正写出的产物（路径按 `/` 拼，这里统一成平台写法再比）。
            wrote = {str(Path(line[len(CODEGEN_WROTE_PREFIX):].strip()))
                     for line in (proc.stdout or "").splitlines()
                     if line.startswith(CODEGEN_WROTE_PREFIX)}
            absent = [str(entry["outputs"][s]) for s in CODEGEN_PRODUCTS
                      if str(entry["outputs"][s]) not in wrote]
            if absent:
                return [f"CodeGen '{type_name}' --emit-all: 工具退出码 0，却没有写出这些产物："
                        f"{', '.join(absent)} —— 多半是这个类型的标注被删了"]
            for suffix in CODEGEN_PRODUCTS:
                out_file = entry["outputs"][suffix]
                if not out_file.exists():
                    row_failures.append(f"CodeGen '{type_name}' {suffix}: 工具说它写出了 {out_file}，"
                                        f"但那个文件不在磁盘上")
                    continue
                print(f"  generated {out_file} ({out_file.stat().st_size} B)", flush=True)
            return row_failures

        def run_row(entry: dict) -> list[str]:
            """一行里出的任何岔子都要收敛成"这一行失败"，绝不能让异常穿出去。

            异常穿过 `ThreadPoolExecutor.map` 的后果实测过：**还没开始的行被整体取消**（64 行只跑了 11 行），
            构建以裸 Python traceback 结束，连 `CODEGEN FAILED` 汇总都不打印 —— 用户看到的是别人的栈，
            不是"哪一行、为什么"。所以这里兜住一切，交给第三遍按清单顺序汇总。
            """
            try:
                return run_row_inner(entry)
            except Exception as exc:  # noqa: BLE001 — 兜住的正是"意料之外"
                return [f"CodeGen '{entry['type_name']}' 这一行出错：{type(exc).__name__}: {exc}"
                        f"（工具退出码 0 却没写出产物时多半是这个类型的标注被删了）"]

        with ThreadPoolExecutor(max_workers=workers) as pool:
            # map 保序：结果按清单顺序回来，写在下面第三遍。
            run_failures = list(pool.map(run_row, plan))

    # 第三遍：按清单顺序汇总失败并记账 —— 日志与账本的顺序都不随并发调度变。
    for entry, entry_failures in zip(plan, run_failures):
        failures.extend(entry_failures)
        if entry_failures:
            # 失败的行走之前放过占位文件；工具没能覆盖它，就把它删掉 —— 空的生成头留在包含路径上，
            # 只会让后面的编译阶段报出跟真正原因无关的错。
            for out_path in entry["outputs"].values():
                try:
                    if out_path.exists() and out_path.read_text(encoding="utf-8", errors="replace") == CODEGEN_PLACEHOLDER:
                        out_path.unlink()
                except OSError:
                    pass
            continue
        # 只在这一行**没有任何失败**时记账：否则失败报过一次之后，下一轮就会因为"输入没变"被跳过，
        # 缺陷从此静默。
        fresh_stamp[entry["row_key"]] = _codegen_row_fingerprint(
            tool_fp, entry["header_path"], entry["env_fp"], entry["dep_paths"],
            entry["include_dirs"], entry["outputs"], entry["fp_cache"])

    try:
        stamp_path.write_text(json.dumps(fresh_stamp, ensure_ascii=False, sort_keys=True),
                              encoding="utf-8")
    except OSError as exc:
        print(f"  (账本写不进去：{exc} —— 下次仍会全量重跑，不影响正确性)")
    print(f"  codegen: 重跑 {ran} 条、跳过 {skipped} 条（输入没变的那些）")

    return failures


class EnvError(Exception):
    """A module's compile units disagree about their macros — refuse instead of guessing."""


def _msvc_env_parts(command: str) -> dict:
    """Split an MSVC cl.exe command into the parts a parse-only libclang run needs.

    Keeps include dirs (`/I`, `-I`), defines (`/D`, `-D`), the language standard, and — new in task
    2.3 — the FORCED INCLUDE / precompiled header (`/FI<file>`, `/Yu<file>`, `/Yc<file>`). Dropping
    `/FI`+`/Yu` silently dropped the macros a module's PCH header defines (measured: `Interface` and
    `ThreadManager` both point them at CMake's `cmake_pch.hxx`); they now become `-include <file>`.

    `/MDd` (and `/MTd`) must NOT simply be dropped. cl.exe defines `_DEBUG` and
    `_ITERATOR_DEBUG_LEVEL=2` implicitly for those runtimes, and dropping the flag dropped those macros
    too, so libclang laid the types out with the RELEASE STL rules. Measured with Tools/CodeGen/
    TestStdLayout.h: `tail` sits at byte 40 under /MD rules and at byte 48 under /MDd rules (debug STL
    gives std::string a _Container_proxy*, +8 bytes) — i.e. every offset after a std::string was wrong.
    """
    tokens = shlex.split(command, posix=False)
    # `/external:I <path>` (the separated form) → `/external:I<path>`, so the loop below has one shape
    # to handle. cl.exe accepts both spellings.
    joined: list[str] = []
    i = 0
    while i < len(tokens):
        t = tokens[i].strip('"')
        if t in ("/external:I", "-external:I") and i + 1 < len(tokens):
            joined.append(t + tokens[i + 1].strip('"'))
            i += 2
            continue
        joined.append(tokens[i])
        i += 1
    tokens = joined
    includes: list[str] = []
    defines: list[str] = []
    forced: list[str] = []
    std: str | None = None
    debug_runtime = False
    for raw in tokens:
        t = raw.strip('"')  # shlex(posix=False) keeps quote chars; strip so the arg is a bare path/def
        if t.lower() in ("/mdd", "/mtd"):
            debug_runtime = True
            continue
        # /I and /D (MSVC slash-form) get the SAME len>2 guard as -I/-D (dash-form): a bare '/I' or '/D'
        # (len 2) would otherwise emit a malformed empty '-I'/'-D' arg to libclang (AUDIT-2).
        if (t.startswith('/I') and len(t) > 2) or (t.startswith('-I') and len(t) > 2):
            includes.append('-I' + t[2:])
        # `/external:I<path>` counts as an include dir: CMake adds SYSTEM include dirs that way, and the
        # D3D12 module gets DirectX-Headers (`directx/d3dx12.h`) only through it. Dropping it made the
        # derived env unable to parse that module's own headers (measured: exit 6, `'directx/d3dx12.h'
        # file not found`). `/external:W0` / `/external:anglebrackets` are modes, not paths — the prefix
        # check below keeps them out.
        elif (t.startswith('/external:I') and len(t) > len('/external:I')) or \
             (t.startswith('-external:I') and len(t) > len('-external:I')):
            includes.append('-I' + t[len('/external:I'):])
        elif (t.startswith('/D') and len(t) > 2) or (t.startswith('-D') and len(t) > 2):
            defines.append('-D' + t[2:])
        elif t.startswith('/std:') or t.startswith('-std:'):
            std = '-std=' + t[5:]
        elif (t.startswith('/FI') and len(t) > 3) or (t.startswith('/Yu') and len(t) > 3) \
                or (t.startswith('/Yc') and len(t) > 3):
            forced.append(t[3:])
        # everything else is MSVC-only (output, warns, opt, /Fp /Fo /Fd, -c <file>) -> drop

    if debug_runtime:
        for d in ("_DEBUG", "_ITERATOR_DEBUG_LEVEL=2"):
            if not any(a.upper() == ('-D' + d).upper() for a in defines):
                defines.append('-D' + d)
    return {"includes": includes, "defines": defines, "std": std, "forced": forced}


def _msvc_to_clang_env(command: str) -> list[str]:
    """Flat clang argv for one compile command (thin wrapper over _msvc_env_parts)."""
    p = _msvc_env_parts(command)
    args = list(p["includes"]) + list(p["defines"])
    if p["std"]:
        args.append(p["std"])
    for f in p["forced"]:
        args += ["-include", f]
    return args


def _rel_to_repo(file_str: str) -> str | None:
    """Repo-relative posix path for a compile_commands entry's source file, or None if it is outside.

    Why this exists: the previous lookup was `if root in f` — a SUBSTRING test on the
    absolute path. Measured consequence: the module root `Interface` matched
    `out/build/x64-debug/_deps/assimp-src/code/CApi/CInterfaceIOWrapper.cpp` (assimp's own file), so the
    environment fed to libclang for `Interface` was assimp's (`-std=c++17`, assimp defines, no
    `-ICACore/header`). Matching is now by PATH SEGMENT against the repo root, and the build tree
    (`out/`) is excluded.
    """
    if not file_str:
        return None
    try:
        return Path(file_str.replace("\\", "/")).resolve().relative_to(PROJECT_DIR).as_posix()
    except ValueError:
        return None


def _tus_for_root(entries: list[dict], root: str) -> list[str]:
    """Compile units owned by `root` (a repo-relative DIRECTORY prefix, path-segment safe).

    The manifest's owner root is a directory such as `Tools/CodeGen`, so the match is
    `rel == root` or `rel.startswith(root + "/")` — never a substring test. Build-tree sources
    (`out/...`) are excluded: that tree holds every FetchContent dependency, and their file names
    contain module-like substrings (`CInterfaceIOWrapper.cpp` matched the root `Interface` before).
    """
    want = root.replace("\\", "/").strip("/")
    out: list[str] = []
    for e in entries:
        rel = _rel_to_repo(e.get("file", ""))
        if rel is None or rel.startswith("out/"):
            continue
        if rel == want or rel.startswith(want + "/"):
            out.append(rel)
    return out


def _env_for_root(entries: list[dict], root: str) -> list[str]:
    """Clang argv for parsing a header owned by `root`, and a one-line summary on stdout.

    Include dirs are the UNION across the root's compile units. Measured reason: the single
    "representative TU" that was used before missed include dirs other units of the same module carry
    (5 of them for `Interface` under the old, wrong root match).
    Macros must be IDENTICAL across the root's units; a second set means the answer would
    depend on which unit was picked, so the module is refused instead of guessed at.
    The forced include / precompiled header the unit used (`/FI`, `/Yu`, `/Yc`) is kept.
    """
    want = root.replace("\\", "/").strip("/")
    includes: list[str] = []
    forced: list[str] = []
    std: str | None = None
    define_sets: dict[frozenset, list[str]] = {}
    tus = 0
    for e in entries:
        rel = _rel_to_repo(e.get("file", ""))
        if rel is None or rel.startswith("out/"):
            continue
        if not (rel == want or rel.startswith(want + "/")):
            continue
        tus += 1
        parts = _msvc_env_parts(e.get("command", "") or "")
        for inc in parts["includes"]:
            if inc not in includes:
                includes.append(inc)
        for fi in parts["forced"]:
            if fi not in forced:
                forced.append(fi)
        if std is None:
            std = parts["std"]
        define_sets.setdefault(frozenset(parts["defines"]), parts["defines"])

    if not tus:
        return []
    if len(define_sets) > 1:
        detail = " | ".join("{" + ", ".join(sorted(d)) + "}" for d in define_sets)
        raise EnvError(
            f"module '{root}' has {len(define_sets)} different macro sets across its {tus} compile "
            f"unit(s): {detail} — pick one compile unit for this entry instead of letting the tool guess")
    defines = next(iter(define_sets.values()))

    args = list(includes) + list(defines)
    if std:
        args.append(std)
    for f in forced:
        args += ["-include", f]
    print(f"  env '{root}': {tus} compile unit(s), {len(includes)} include dir(s), "
          f"{len(defines)} macro(s), {len(forced)} forced include(s)"
          + (f" [{', '.join(Path(f).name for f in forced)}]" if forced else ""))
    return args


def _compile_env_by_root(entries: list[dict]) -> dict[str, list[str]]:
    """Clang argv per manifest owner root (see _env_for_root for the three tasks this implements).

    Never merges ACROSS roots: the archived change measured a `CA_STATIC_BUILD` 0/1 conflict between
    modules, which is why each root is derived on its own.
    """
    by_root: dict[str, list[str]] = {}
    for entry in CODEGEN_ANNOTATED:
        root = entry[2]
        if root in by_root:
            continue
        # ShaderSpirv is a separate static target under the same directory.
        # Keep the generated include path stable and use only the plugin's TUs.
        source_root = "ShaderCompilerSlang/private" if root == "ShaderCompilerSlang" else root
        env = _env_for_root(entries, source_root)
        if env:
            by_root[root] = env
    return by_root


def build(target: str | None = None) -> None:
    print()
    print("=" * 60)
    label = target or "all targets"
    print(f"[2/2] Building {label}...")
    print("=" * 60)
    t = f" --target {target}" if target else ""
    run_msvc(f"cmake --build {BUILD_DIR}{t}", "_build_build.log")


def _dotnet_build(dotnet: str, csproj: Path, out_dir: Path, configuration: str, binding_dir: Path) -> None:
    """编一个托管工程到 out_dir（引擎与游戏两个工程共用；绑定目录按当前构建目录传进去）。"""
    print(f"[托管侧] {csproj.name}：dotnet build -c {configuration} → {out_dir}", flush=True)
    completed = subprocess.run(
        [dotnet, "build", str(csproj), "-c", configuration, "-o", str(out_dir),
         f"-p:CascadedBindingDir={binding_dir}"],
        cwd=str(PROJECT_DIR),
    )
    if completed.returncode != 0:
        raise RuntimeError(f"dotnet build 失败（{csproj.name}），退出码 {completed.returncode}")


def check_profiler_await(dotnet: str, assembly: Path) -> None:
    """Compile the same consumer with and without a live scope across await."""
    directory = BUILD_DIR / "profiler-await"
    directory.mkdir(exist_ok=True)
    project = directory / "AwaitProbe.csproj"
    project.write_text("""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup><TargetFramework>net8.0</TargetFramework><LangVersion>13.0</LangVersion></PropertyGroup>
  <ItemGroup><Reference Include="Scripting.Managed"><HintPath>Scripting.Managed.dll</HintPath></Reference></ItemGroup>
</Project>""", encoding="utf-8")
    shutil.copy2(assembly, directory / assembly.name)
    source = directory / "AwaitProbe.cs"
    for valid in (True, False):
        body = "scope.Dispose(); await Task.Yield();" if valid else "await Task.Yield(); scope.Dispose();"
        source.write_text("""using System.Threading.Tasks;
using Scripting.Managed;
class Probe {
    public static async Task Work() {
        var scope = Profiler.Scope("Test");
        """ + body + """
    }
}
""", encoding="utf-8")
        result = subprocess.run([dotnet, "build", str(project), "--no-incremental", "-p:NuGetAudit=false"],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if (valid and result.returncode) or (not valid and (not result.returncode or b"CS4007" not in result.stdout)):
            raise RuntimeError(result.stdout.decode("utf-8", errors="replace"))
    print("[Profiler] Dispose before await passed, live scope across await rejected (CS4007)")


def build_managed(with_render_fixtures: bool = False) -> None:
    """编托管侧（C# 手写壳）+ 游戏程序集，并把产物拷到 bin 目录 —— 与 CSharpHost.dll 同目录，
    hostfxr 按路径找程序集、游戏程序集也按同一个 exe 目录被 Assembly.LoadFrom 找到。

    unified-content-resource-model 1.1（design D7）：这里是**两个**工程 ——
      ① 引擎：`Scripting/Managed/Scripting.Managed.csproj`（原样保留，含 UserScript 探针）；
      ② 游戏：`Scripting/Game/Cascaded.Game.csproj`（AssemblyName=GameScripts，编 CAResources 用户 .cs）。
    bin 拷贝清单多了 `GameScripts.dll` 与它的 runtimeconfig：缺了它们，引擎 Boot 会按错误码 6 显式失败。

    缺 .NET SDK 时**必须失败**：静默跳过会让构建看起来成功、其实引擎里没有 C# 可用。
    要走"明知没有托管侧"的路，用显式开关 --without-managed（跳过提示在 main 里打印）。
    """
    dotnet = shutil.which("dotnet")
    if dotnet is None:
        raise RuntimeError(
            "缺少 .NET SDK：PATH 里找不到 dotnet 命令。装 .NET 8/9/10 SDK 后重试，"
            "或用 --without-managed 显式跳过托管侧。"
        )
    csproj = PROJECT_DIR / "Scripting" / "Managed" / "Scripting.Managed.csproj"
    if not csproj.is_file():
        raise RuntimeError(f"缺少托管工程：{csproj} 不存在")
    game_csproj = PROJECT_DIR / "Scripting" / "Game" / "Cascaded.Game.csproj"
    if not game_csproj.is_file():
        raise RuntimeError(f"缺少游戏工程：{game_csproj} 不存在")

    out_dir = BUILD_DIR / "managed"
    game_out_dir = BUILD_DIR / "managed_game"
    configuration = "Debug" if config == "Debug" else "Release"
    print()
    print("=" * 60)
    print(f"[托管侧] dotnet build -c {configuration}（引擎工程 + 游戏工程）")
    print("=" * 60)
    # 生成的绑定目录按**当前构建目录**传进去（工程文件里的默认值只给手工 dotnet build 用）：
    # 不传的话 RelWithDebInfo 也会去读 x64-debug 那一份，构建出来的托管壳带错版本的函数表。
    # 游戏工程通过 ProjectReference 编引擎，`-p:` 是全局属性、会传下去。
    binding_dir = BUILD_DIR / "codegen" / "bindings"
    print(f"[托管侧] CascadedBindingDir = {binding_dir}", flush=True)
    _dotnet_build(dotnet, csproj, out_dir, configuration, binding_dir)
    _dotnet_build(dotnet, game_csproj, game_out_dir, configuration, binding_dir)

    if with_render_fixtures:
        for sample, manifests in (("Mesh3D", ["ShaderParameters.json", "ShaderParametersV2.json"]),
                                  ("RenderGallery", ["ShaderParameters.json"])):
            command = [sys.executable, "-B", PROJECT_DIR / "Tools/build_project_shaders.py",
                       PROJECT_DIR / "Samples" / sample, "--bin", BUILD_DIR / "bin",
                       "--backend", "vulkan", "--backend", "d3d12", "--check-generated",
                       "--cache", BUILD_DIR / "shader-cache"]
            for manifest in manifests:
                command.extend(["--manifest", manifest])
            subprocess.run(command, cwd=PROJECT_DIR, check=True)
        # Test hosts select one isolated project DLL before boot. These do not enter bin/.
        for fixture, project in (
            ("ClearLegacy", PROJECT_DIR / "Test/Fixtures/ClearLegacy/ClearLegacy.csproj"),
            ("Clear", PROJECT_DIR / "Samples/Clear/Scripting/Game/Cascaded.Game.csproj"),
            ("ViewportGraphLifecycle", PROJECT_DIR / "Test/Fixtures/ViewportGraphLifecycle/ViewportGraphLifecycle.csproj"),
            ("GraphBuilders", PROJECT_DIR / "Test/Fixtures/GraphBuilders/GraphBuilders.csproj"),
            ("ProfilerGame", PROJECT_DIR / "Test/Fixtures/ProfilerGame/ProfilerGame.csproj"),
            ("Mesh3D", PROJECT_DIR / "Test/Fixtures/MeshRenderGame/MeshRenderGame.csproj"),
            ("ViewportLifecycle", PROJECT_DIR / "Test/Fixtures/ViewportLifecycle/ViewportLifecycle.csproj"),
            ("WebViewTriangle", PROJECT_DIR / "Test/Fixtures/WebViewTriangle/WebViewTriangle.csproj"),
            ("TwoPass2D", PROJECT_DIR / "Samples/TwoPass2D/Scripting/Game/Cascaded.Game.csproj"),
            ("RenderGallery", PROJECT_DIR / "Samples/RenderGallery/Scripting/Game/Cascaded.Game.csproj"),
            ("EcsMaterialGallery", PROJECT_DIR / "Test/Fixtures/EcsMaterialGallery/EcsMaterialGallery.csproj"),
            ("Empty", PROJECT_DIR / "Samples/Empty/Scripting/Game/Cascaded.Game.csproj"),
        ):
            _dotnet_build(dotnet, project, BUILD_DIR / "render-fixtures" / fixture, configuration, binding_dir)

    bin_dir = BUILD_DIR / "bin"
    bin_dir.mkdir(parents=True, exist_ok=True)
    copied = []
    # editor-window-panel 1.1：`Microsoft.Web.WebView2.Core.dll` 是面板的运行期托管程序集。
    # 宿主只把 bin/ 当程序集目录（bin/ 同时是 exe 目录 = hostfxr 组件目录），它必须跟
    # Scripting.Managed.dll 一起拷；缺了就是运行期 FileNotFoundException，不是编译错误。
    # unified-content-resource-model 1.1：`GameScripts.dll`（+ runtimeconfig）从游戏工程产物拷过来。
    engine_files = ("Scripting.Managed.dll", "Scripting.Managed.runtimeconfig.json",
                    "Scripting.Managed.deps.json", "Microsoft.Web.WebView2.Core.dll")
    # A game can bring its own managed modules and native sidecars via ProjectReference.
    # Mirror the game's runtime files, keeping the host's SDK and build-time analyzer separate.
    game_files = ["GameScripts.dll", "GameScripts.runtimeconfig.json", "GameScripts.deps.json"]
    for library in sorted(game_out_dir.glob("*.dll")):
        if library.name in ("GameScripts.dll", "Cascaded.AssetGenerator.dll"):
            continue
        if not (out_dir / library.name).is_file():
            game_files.append(library.name)
    for name in engine_files:
        source = out_dir / name
        if not source.is_file():
            raise RuntimeError(f"托管构建没有产出 {name}（在 {out_dir} 下找不到）")
        shutil.copy2(source, bin_dir / name)
        copied.append(name)
    for name in game_files:
        source = game_out_dir / name
        if not source.is_file():
            raise RuntimeError(f"游戏工程构建没有产出 {name}（在 {game_out_dir} 下找不到）")
        shutil.copy2(source, bin_dir / name)
        copied.append(name)

    # 原生 loader 不随 dotnet build 拷进输出（EnableDynamicLoading 的库形态）：从 NuGet 全局缓存的
    # `runtimes/win-x64/native/` 显式取。版本从 csproj 的 PackageReference 读，脚本里不再写第二份版本号
    # （两处数字漂移会让 loader 与托管程序集版本对不上）。
    csproj_text = csproj.read_text(encoding="utf-8")
    webview2_match = re.search(
        r'PackageReference\s+Include="Microsoft\.Web\.WebView2"\s+Version="([^"]+)"', csproj_text)
    if webview2_match is None:
        raise RuntimeError(f"csproj 里没有 Microsoft.Web.WebView2 的 PackageReference：{csproj}")
    webview2_version = webview2_match.group(1)
    packages_root = Path(os.environ.get("NUGET_PACKAGES", str(Path.home() / ".nuget" / "packages")))
    loader = (packages_root / "microsoft.web.webview2" / webview2_version / "runtimes" / "win-x64" /
              "native" / "WebView2Loader.dll")
    if not loader.is_file():
        raise RuntimeError(
            f"找不到 WebView2Loader.dll：{loader} —— nuget restore 可能没完成，或包版本 {webview2_version} "
            f"与全局缓存不符（包目录 {packages_root / 'microsoft.web.webview2'}）")
    shutil.copy2(loader, bin_dir / "WebView2Loader.dll")
    copied.append("WebView2Loader.dll")
    print(f"  [托管侧] 已拷到 {bin_dir}：{', '.join(copied)}（WebView2 {webview2_version}）")


def build_editor_web() -> None:
    """编面板前端（EditorWeb/，editor-window-panel 2.2）并拷到 bin/editor-web/。

    node/npm 缺失只**警告跳过**、不让整个构建失败：前端不是引擎运行必需，服务在资源缺失时会返回
    错误页（1.2 判据）。node 存在时 `npm ci`（依赖 package-lock.json）→ `npm run build` → 整目录
    拷贝 dist/；任一步失败按构建失败处理，不静默留旧产物。
    """
    web_dir = PROJECT_DIR / "EditorWeb"
    if not web_dir.is_dir():
        print("  [前端] 跳过：EditorWeb/ 不存在")
        return
    npm = shutil.which("npm")
    node = shutil.which("node")
    if npm is None or node is None:
        print()
        print("=" * 60)
        print("  [前端] 警告：PATH 里找不到 node/npm，跳过 EditorWeb 构建"
              "（bin/editor-web/ 不会生成；编辑器服务会返回资源缺失错误页）")
        print("=" * 60)
        return
    lock_file = web_dir / "package-lock.json"
    if not lock_file.is_file():
        raise RuntimeError(f"缺少 {lock_file}（npm ci 必需；先在 EditorWeb/ 跑 npm install 并入库）")
    print()
    print("=" * 60)
    print(f"[前端] npm ci + npm run build → {web_dir / 'dist'}")
    print("=" * 60)
    completed = subprocess.run([npm, "ci", "--no-audit", "--no-fund"], cwd=str(web_dir))
    if completed.returncode != 0:
        raise RuntimeError(f"npm ci 失败，退出码 {completed.returncode}")
    completed = subprocess.run([npm, "run", "build"], cwd=str(web_dir))
    if completed.returncode != 0:
        raise RuntimeError(f"npm run build 失败，退出码 {completed.returncode}")
    dist = web_dir / "dist"
    # editor-asset-browser 3.1：两个页面都要在（index.html = 右面板对象检查器，assets.html = 底部资产
    # 浏览器 dock，各由一个 WebView2 控制器加载）。少一个就在构建期报出来，不留"运行时才发现缺页面"。
    # editor-web-render-spike 1.2：spike.html = 渲染原型页（全客户区单控制器加载），同样必须在产物里。
    for page in ("index.html", "assets.html", "spike.html"):
        if not (dist / page).is_file():
            raise RuntimeError(f"前端构建没有产出 {page}：{dist}")
    target = BUILD_DIR / "bin" / "editor-web"
    if target.exists():
        shutil.rmtree(target)
    shutil.copytree(dist, target)
    print(f"  [前端] 已拷 {dist} → {target}")


# ---------------------------------------------------------------------------------------------
# 绑定生成（csharp-bindings-generator 任务 2.10）：一次 `--emit-binding` 处理一个头，产物落
# `out/build/<preset>/codegen/bindings/`。与托管侧**无关**（产物是 C++ 与 C# 源码，不需要 .NET），
# 所以 `--without-managed` 时照样跑，只打一行说明。
# ---------------------------------------------------------------------------------------------
CODEGEN_BINDINGS = [
    # (头文件, 日志标签, 必须出现的产物前缀)。夹具那份也要生成 —— CoreTests 的三个绑定用例直接
    # `#include` 它们，构建时不生成就会 C1083（实测过一次：只生成 IWindow，夹具产物被我删掉后构建红）。
    # 产物前缀 = 限定名线形（本批 D6：`<ns>__<短名>`），与磁盘文件名一致。
    ("WindowSystem/header/CAWindow/WindowSystem.h", "IWindow",
     ["cawindow__IWindow", "cawindow__IWindowSystem"]),
    ("Tools/CodeGen/BindableShapes.h", "夹具 BindableShapes",
     ["ca_bind_fixture__IBindRow01", "ca_bind_fixture__IBindRow02", "ca_bind_fixture__IBindRow09"]),
    # render-interface-merge 任务 1.1：登记表夹具（编号 8/9，夹具专用号段）。它同时是
    # `CODEGEN_REGISTRIES` 的登记输入 —— 见下面的常量。
    ("Tools/CodeGen/BindableShapes.RenderRegistry.h", "夹具 RenderRegistry",
     ["ca_bind_fixture__IBindRegistry8", "ca_bind_fixture__IBindRegistry9"]),
    # csharp-render-binding-foundations 任务 1.1：渲染基础形状夹具（记录 / 枚举 / 标志位 /
    # 包装值 / 字节 / 混合参数）。共享值类型 `RenderDesc` 等由同一次生成按类型另发
    # `<线形>.Bindings.cs`，它们没有接口产物，所以不列在这里（期望前缀只查接口产物）。
    ("Tools/CodeGen/BindableShapes.RenderFoundation.h", "夹具 RenderFoundation",
     ["ca_bind_fixture__IBindFoundation"]),
    # csharp-render-binding-foundations 任务 1.2：资源接口与发行接口分两个头生成。
    # 发行头 include 资源头，所以资源接口在发行运行里只是"被包含头里的 CA_BIND"——
    # 完整限定名清单（任务 3.1）必须把两边聚合起来，不能只看主头。
    ("Tools/CodeGen/BindableShapes.RenderResource.h", "夹具 RenderResource",
     ["ca_bind_fixture__IBindRenderResource", "ca_bind_fixture__IBindRenderResourceAlt"]),
    ("Tools/CodeGen/BindableShapes.RenderOwner.h", "夹具 RenderOwner",
     ["ca_bind_fixture__IBindRenderOwner"]),
    # codegen-native-binding-prereqs 任务 2.1：原生形态夹具（非纯虚 / 非虚 / 自返回链式 / 静态工厂 /
    # 默认构造 / 重载 / 模板拒绝）。它同时是 2.2–2.4 与 3.x 的红绿载体。
    ("Tools/CodeGen/BindableShapes.NativeShapes.h", "夹具 NativeShapes",
     ["ca_bind_fixture__IBindNativeShape", "ca_bind_fixture__BindNativeObject"]),
    # csharp-native-direct-binding 任务 2.2：原生四类直接进绑定面（design D1）。四个头各自一次
    # `--emit-binding`；`ImageHandle`/`BufferHandle` 的 `CA_BIND_VALUE` 在它们的定义头里，靠包含闭包扫描认。
    ("Interface/RenderInterface/header/CRenderBackend.h", "原生 CRenderBackend",
     ["graphics_backend__CRenderBackend"]),
    ("Interface/RenderInterface/header/GPUGraph.h", "原生 GPUGraph",
     ["graphics_backend__GPUGraph"]),
    ("Interface/RenderInterface/header/ShaderStruct.h", "原生 ShaderStruct",
     ["graphics_backend__ShaderStruct"]),
    ("Interface/RenderInterface/header/GPUTexture.h", "原生 GPUTexture",
     ["graphics_backend__GPUTexture"]),
    # csharp-native-direct-binding 2.4（design D12）：窗口句柄进表（第五个原生接口）。
    ("Interface/RenderInterface/header/WindowHandle.h", "原生 WindowHandle",
     ["graphics_backend__WindowHandle"]),
    # csharp-bindings-namespace-alignment 7.1（用户 2026-11-10 裁定）：缓冲对象直绑（第六原生接口）。
    ("Interface/RenderInterface/header/GPUBuffer.h", "原生 GPUBuffer",
     ["graphics_backend__GPUBuffer"]),
    # csharp-bindings-namespace-alignment 1.1/1.3（design D1/D6）：跨命名空间同短名共存夹具。
    # A/B 两个头分开放同短名接口，旧判据在清单聚合处非零拒绝；改造后必须各自成面。
    ("Tools/CodeGen/BindableShapes.NamespaceCoexistA.h", "夹具 NamespaceCoexistA",
     ["ns1__Device", "a_b__Widget"]),
    ("Tools/CodeGen/BindableShapes.NamespaceCoexistB.h", "夹具 NamespaceCoexistB",
     ["ns2__Device", "a__b__Widget"]),
    # csharp-reverse-interface-binding 1.1/3.1：反向投影夹具（C# 实现 C++）。产物是抽象基类 .cs +
    # 代理 .cpp 两件套（类别标记 CODEGEN-REVERSE-BINDING）；CoreTests 的 BindingsReverseTest 直接
    # include 它的 .Bindings.cpp。
    ("Tools/CodeGen/BindableShapes.Reverse.h", "夹具 Reverse",
     ["ca_bind_fixture__IBindReverseShape"]),
    # csharp-reverse-interface-binding 7.1：两个真实反向接口。它们**必须**在这里 —— 登记分片只在
    # CODEGEN_BINDINGS 的循环里写；缺了它，`--emit-registry` 会报"登记输入没有产出分片"，反向基类
    # 也不生成。两个头各跑一次（IResourceFactory.h include IResource.h，但 CA_BIND_REVERSE 只认主头）。
    ("GeneralResources/header/CAResource/IResourceFactory.h", "原生 IResourceFactory",
     ["resource_management__IResourceFactory"]),
    ("GeneralResources/header/CAResource/IResource.h", "原生 IResource",
     ["resource_management__IResource"]),
    # resource-importer-refactor 3.1（design D6）：导入器**双反向**接口（C# 实现 C++），一个头里两个
    # 接口，一次 `--emit-binding` 出两套产物。形状全落在现有四种里（标量返 / string 返无参 /
    # 返回另一个反向接口的裸指针），所以生成器一行没改。
    ("GeneralResources/header/CAResource/ResourceImporter.h", "原生 ResourceImporter",
     ["resource_management__ResourceImporter", "resource_management__ResourceImporterProductions"]),
    # csharp-resource-asset-foundation 1.2（design D7）：宿主层门面接口（C# 调 C++ 的注册表窄面）。
    # 正向两件套 + 宿主登记分片；编号由 `--update-ids` 发（host 段 13，既有序号不动）。
    ("Interface/ScriptHost/header/ScriptHost/IResourceRegistry.h", "C# 资源注册表门面",
     ["cs_script__IResourceRegistry"]),
    # imgui-editor-framework 1.1（design D2）：首批最小绑定切片 —— IImGui 5 方法（Begin/End/Button/
    # Text/Checkbox）正向绑定。头在 IMGUIContext 模块；产物按限定名线形 `imgui_display__IImGui` 落主产物
    # 目录。形状全部落在生成器现有投影矩阵（string 入参 / bool 返回 / int32）里，本批不改生成器。
    # 编号由 `python build.py --config Debug --update-ids` 发（host 段 14，既有行不动）。
    ("IMGUIContext/header/IMGUIContext/IImGui.h", "IImGui 绑定门面",
     ["imgui_display__IImGui"]),
    # imgui-docking-sceneview 2.1（design D1）：反向帧回调接口 —— C# 实现、C++ 每帧在 dockspace
    # 之后 Render 之前调一次（单一 `OnFrame`）。反向产物是「公开抽象基类 .cs + C++ 代理 .cpp」两件套；
    # 编号由 `python build.py --config Debug --update-ids` 发（host 段 15，既有行不动）。
    ("IMGUIContext/header/IMGUIContext/IImGuiUI.h", "IImGuiUI 反向帧回调",
     ["imgui_display__IImGuiUI"]),
    # cef-realtime-web-panel 3.1（design D3）：CEF 面板门面（正向：引擎实现、C# 调）+ 事件回调
    # （CA_BIND_REVERSE：C# 实现、引擎调）。一个头里两个接口，一次 `--emit-binding` 出两套产物；
    # 编号由 `python build.py --config Debug --update-ids` 发（host 段 16/17，既有行不动）。
    ("CefWebView/header/CefWebView/ICefPanel.h", "CEF 面板门面",
     ["cef_webview__ICefPanel", "cef_webview__ICefPanelCallback"]),
    ("Interface/ScriptHost/header/ScriptHost/IProfilerApi.h", "C# 性能采集门面",
     ["cs_script__IProfilerApi"]),
]


# 逐接口绑定的期望产物形状（failure-visibility-hygiene 0.1② 清点：23 个 stem 全部两件套）。
# 存在性检查按这些**精确文件名**逐个 `is_file()`；不再用前缀通配 —— `<stem>.Bindings.*` 会放行
# `<stem>.Bindings.cs.redbak` 这类改名件，闸门会恒绿（2026-11-21 红态实测）。
CODEGEN_BINDING_PRODUCT_SUFFIXES = (".Bindings.cs", ".Bindings.cpp")


# 登记表发射输入（render-interface-merge 任务 1.1 / 1.3）：每个输入头在 `--emit-binding` 时额外
# 写一份 `<标签>.registry.part` 分片，全部输入跑完后由 `--emit-registry` 汇总成三份跨接口产物：
#   BindingRegistry.Bindings.h / .cpp、EngineApi.Bindings.cs
# 每项 = (产物子目录（相对 codegen/bindings，空串 = 主目录）, 编号锁段名, [(头文件, 分片标签), ...])。
# 主目录的产物被 CSharpHost 与 Scripting.Managed 编译；`fixture` 子目录只做编号 / 拒绝 / 确定性
# 与编号对账的夹具（design D2：夹具头不进真实宿主登记表的执行口径 —— 它的头不在宿主 include
# 路径上，编译进宿主会找不到头文件）。
# 编号锁（codegen-native-binding-prereqs 任务 1.2）：段的号空间独立，宿主段从 1、夹具段从 8。
CODEGEN_REGISTRIES = [
    # 主登记表（真实宿主与托管侧编译它）：窗口两个接口 + 原生五类，5.1 起编号 1–7。
    ("", "host", [
        ("WindowSystem/header/CAWindow/WindowSystem.h", "window"),
        # csharp-native-direct-binding 5.1 段 B（design D10）：桥 3–7 行已删，五个原生接口\r
        # 重编号 3–7（本批唯一一次受控手工锁编辑）；追加顺序=这里的顺序（`--update-ids` 按登记输入顺序发号）。
        # 分片标签必须**一头一个**：同名标签共用一个分片文件，后写的会覆盖先写的（实测五个都写
        # `native.registry.part`，聚合时只剩 WindowHandle，报"锁里有 CRenderBackend 但没写出"）。
        ("Interface/RenderInterface/header/CRenderBackend.h", "native-render-backend"),
        ("Interface/RenderInterface/header/GPUGraph.h", "native-graph"),
        ("Interface/RenderInterface/header/ShaderStruct.h", "native-shader-struct"),
        ("Interface/RenderInterface/header/GPUTexture.h", "native-texture"),
        ("Interface/RenderInterface/header/WindowHandle.h", "native-window-handle"),
        # 7.1：第六原生接口（后端直建缓冲）。
        ("Interface/RenderInterface/header/GPUBuffer.h", "native-gpu-buffer"),
        # csharp-reverse-interface-binding 7.1（design D8）：反向接口进宿主登记表，C# 才经
        # get_interface_api 取得到反向函数表（编号 9/10，由 --update-ids 发；既有序号不动）。
        # 顺序 = 发号顺序：IResourceFactory 先发 9，IResource 后发 10。
        ("GeneralResources/header/CAResource/IResourceFactory.h", "reverse-resource-factory"),
        ("GeneralResources/header/CAResource/IResource.h", "reverse-resource"),
        # resource-importer-refactor 3.2（design D6）：导入器双反向接口进宿主登记表 —— C# 侧经
        # get_interface_api 取得到它们的反向函数表（编号由 --update-ids 发；既有序号不动）。
        # 两个接口在同一个头里，一份分片写两行。
        ("GeneralResources/header/CAResource/ResourceImporter.h", "reverse-resource-importer"),
        # csharp-resource-asset-foundation 1.2（design D7）：宿主层门面进主登记表 —— C# 侧经
        # get_interface_api 取得到它的正向函数表（编号由 --update-ids 发；既有序号不动）。
        ("Interface/ScriptHost/header/ScriptHost/IResourceRegistry.h", "cs-script-resource-registry"),
        # imgui-editor-framework 1.1（design D1/D3）：ImGui 绑定门面进主登记表 —— C# 侧经
        # get_interface_api 取得到 `imgui_display__IImGui` 函数表（编号由 --update-ids 发；既有序号不动）。
        ("IMGUIContext/header/IMGUIContext/IImGui.h", "imgui-display"),
        # imgui-docking-sceneview 2.1（design D1）：反向帧回调进主登记表 —— C# 侧经 get_interface_api
        # 取得到它的反向函数表（CreateImpl / ResolveImpl），C++ 侧用 ResolveImpl(句柄) 取代理指针。
        # 编号由 --update-ids 发（host 段 15，既有行不动）。
        ("IMGUIContext/header/IMGUIContext/IImGuiUI.h", "imgui-display-ui"),
        # cef-realtime-web-panel 3.1（design D3）：CEF 面板（正向，默认实例由 CefWebView 模块登记）与
        # 事件回调（反向，C# 实现）都进主登记表。编号由 --update-ids 发（host 段 16/17，既有行不动）。
        ("CefWebView/header/CefWebView/ICefPanel.h", "cef-webview"),
        ("Interface/ScriptHost/header/ScriptHost/IProfilerApi.h", "cs-script-profiler-api"),
    ]),
    # 夹具登记表（只做编号 / 拒绝 / 确定性与编号对账）：夹具专用号段 8/9。
    ("fixture", "fixture", [
        ("Tools/CodeGen/BindableShapes.RenderRegistry.h", "fixture"),
        # csharp-bindings-namespace-alignment 1.3：两个同短名接口各自发号、登记表两行各自在案。
        ("Tools/CodeGen/BindableShapes.NamespaceCoexistA.h", "fixture-namespace-a"),
        ("Tools/CodeGen/BindableShapes.NamespaceCoexistB.h", "fixture-namespace-b"),
        # csharp-reverse-interface-binding 3.1：反向夹具进夹具号段（**不进宿主路由**）。
        ("Tools/CodeGen/BindableShapes.Reverse.h", "fixture-reverse"),
    ]),
]

# 接口编号的唯一来源（本 change 任务 1.2）：入库锁文件。构建只核对、不改写；
# 发号只走 `python build.py --update-ids`（转成逐头的 `CodeGen --update-ids`）。
METHOD_LOCK = PROJECT_DIR / "Tools" / "CodeGen" / "binding-methods.lock"
INTERFACE_ID_LOCK = PROJECT_DIR / "Tools" / "CodeGen" / "interface-ids.lock"

# 原生四头（csharp-native-direct-binding 2.2）：它们是被别的模块 include 的接口头，
# `Interface/RenderInterface` 的编译单元不 include 它们 → 那份 -I 缺跨模块路径。
# 只对这四个头并上 CoreTests 那一个 TU 的 -I，并补 `-DNOMINMAX`（理由见 `_binding_includes`）。
CODEGEN_BINDING_MERGE_CORETESTS = {
    "Interface/RenderInterface/header/CRenderBackend.h",
    "Interface/RenderInterface/header/GPUGraph.h",
    "Interface/RenderInterface/header/ShaderStruct.h",
    "Interface/RenderInterface/header/GPUTexture.h",
    "Interface/RenderInterface/header/WindowHandle.h",
}

# csharp-reverse-interface-binding 7.1：反向资源头在 `GeneralResources/header/CAResource/` 下，而产物
# 按**基名** include 接口头（`#include "IResource.h"`，与所有正向产物同一规则）。所以那个目录既要进
# libclang 的 -I，也要进三个编译产物的目标的 include 路径（CSharpHost / CoreTests / GPUBackendTester
# 的 CMakeLists 里各加一行 `${CMAKE_SOURCE_DIR}/GeneralResources/header/CAResource`）。
CODEGEN_BINDING_EXTRA_INCLUDE_DIRS = {
    "GeneralResources/header/CAResource/IResource.h": ["GeneralResources/header/CAResource"],
    "GeneralResources/header/CAResource/IResourceFactory.h": ["GeneralResources/header/CAResource"],
}


def _record_path_parts(file_path: str) -> list[str]:
    """compile_commands.json 里的文件名是**绝对路径**；先归一成"相对仓库根的 POSIX 路径"再按目录匹配。

    不归一时 `Path(e["file"]).parts[:2]` 永远是 `('E:\\', 'Projects')`，模块前缀比对恒不成立，
    会一路退到第一个"路径里含 Interface 段"的编译单元（实测是 TimerSystem 那个）——
    借来的 `-I` 里没有本模块的生成物目录，头文件里的 `<类型>.codegen.h` 就找不到（实测红态：
    `TextureSampler.h:91: fatal error: 'TextureSamplerDescriptor.codegen.h' file not found`）。
    """
    path = Path(file_path)
    if path.is_absolute():
        try:
            return path.resolve().relative_to(PROJECT_DIR.resolve()).parts
        except ValueError:
            pass
    return path.parts


def _binding_includes(entries: list[dict], header: str) -> list[str]:
    """该头所属模块的一个编译单元里的 `-I`（与 codegen 的取法一致）。

    夹具这种没有自己 TU 的头退到 CoreTests 的编译单元（它带了 CASTL 与 sha256 那些第三方
    include）。**不要**把所有 TU 的 -I 并起来 —— 命令行会超长，libclang 静默少收 include。
    """
    header_path = Path(header)
    module = header_path.parts[0]
    # 先按"前两段目录"找（`Interface/RenderInterface` 这种真实模块头必须拿它自己那个模块的
    # 编译单元，否则会借到另一个 Interface 子模块的 -I，头文件里的 `GPUBuffer.h` 都找不到）。
    # 找不到再退回只按第一段找，最后才退到 CoreTests 的编译单元。
    prefix = "/".join(header_path.parts[:2])
    env = next((e for e in entries
                if "/".join(_record_path_parts(e["file"])[:2]) == prefix), None)
    if env is None:
        env = next((e for e in entries if module in _record_path_parts(e["file"])), None)
    if env is None:
        env = next((e for e in entries if Path(e["file"]).as_posix().startswith("Test/CoreTests/")),
                   None)
    if env is None:
        env = next((e for e in entries
                    if Path(e["file"]).name == "BindingsGetApiTest.cpp"), None)
    dirs = _include_dirs(env["command"].split()) if env else []
    # 原生四头是"被别的模块 include"的接口头：`Interface/RenderInterface` 的编译单元并不 include
    # 它们，所以那一条的 -I 缺 `WindowSystem/header` 这类跨模块路径（实测 CRenderBackend.h 报
    # `'CAWindow/WindowSystem.h' file not found`）。只对这一组头**再并上 CoreTests 那一个 TU** 的
    # -I（不是并全部，避免命令行超长）。
    if header in CODEGEN_BINDING_MERGE_CORETESTS:
        coretests = next((e for e in entries
                          if "Test/CoreTests" in "/".join(_record_path_parts(e["file"]))), None)
        if coretests is not None:
            dirs = list(dirs) + [d for d in _include_dirs(coretests["command"].split()) if d not in dirs]
    seen_dirs: set[str] = set()
    includes = []
    for d in dirs:
        if d in seen_dirs:
            continue
        seen_dirs.add(d)
        includes.append(f"-I{str(Path(d)).replace(chr(92), '/')}")
    # 与 codegen 那条解析路径共用同一组补充：clang_shim 的 `cpuid.h`，以及让 `offsetof` 走
    # `__builtin_offsetof` 的定义（理由见 CODEGEN_EXTRA_DEFINES）。不补定义时，被绑定头一旦
    # include 带生成物 `<类型>.codegen.h` 的真实引擎头（实测：`CRenderBackend.h` →
    # `TextureSampler.h` → `TextureSamplerDescriptor.codegen.h`），解析就报
    # "constexpr variable 'arr' must be initialized by a constant expression"，退出码 3。
    includes += ["-ICACore/header", "-ITools/CodeGen/clang_shim"] + list(CODEGEN_EXTRA_DEFINES)
    # 反向资源头：产物按基名 include 接口头，所以把 `CAResource` 目录也放进 -I（见常量注释）。
    for extra in CODEGEN_BINDING_EXTRA_INCLUDE_DIRS.get(header, []):
        includes.append(f"-I{extra}")
    if header in CODEGEN_BINDING_MERGE_CORETESTS:
        # `ShaderResourceHandle.h` 用 `std::numeric_limits<...>::max()`，Windows 的 max 宏会把它
        # 撕成函数式宏调用（实测解析报 "too few arguments provided to function-like macro invocation"）。
        includes.append("-DNOMINMAX")
    return includes


def check_binding_product_shapes(product_dir: Path, stems: list[str]) -> list[str]:
    """逐接口产物的形状闸门（csharp-reverse-interface-binding 2.4）。

    正向产物：`public sealed class … : IDisposable` 表面类；
    反向产物（第一行带 `CODEGEN-REVERSE-BINDING:` 类别标记）：公开抽象基类 + C++ 代理，
    且不许混进 `IDisposable` 正向表面。两边形状互装都点名。

    抽成独立函数是为了判据自身能单独跑红绿（它平时只在 `build_bindings()` 里触发，
    而构建闸门没法在"产品齐全"的目录上构造缺失红态 —— 见 evidence 2.4 的跑法）。
    """
    problems: list[str] = []
    for stem in stems:
        cs_path = product_dir / f"{stem}.Bindings.cs"
        cpp_path = product_dir / f"{stem}.Bindings.cpp"
        try:
            cs_text = cs_path.read_text(encoding="utf-8", errors="replace")
            cpp_text = cpp_path.read_text(encoding="utf-8", errors="replace")
        except OSError as exc:
            problems.append(f"绑定 {stem}：产物读不出来（{exc}）")
            continue
        if "CODEGEN-REVERSE-BINDING:" in cs_text:
            if "public abstract class" not in cs_text:
                problems.append(f"反向产物 {stem}：.cs 里没有公开抽象基类（反向形状不对）")
            if "Proxy final : public" not in cpp_text:
                problems.append(f"反向产物 {stem}：.cpp 里没有代理类（反向形状不对）")
            if ": IDisposable" in cs_text:
                problems.append(f"反向产物 {stem}：.cs 里出现了 IDisposable 表面类"
                                f"（反向产物不该有正向表面）")
        else:
            if ": IDisposable" not in cs_text:
                problems.append(f"绑定 {stem}：.cs 里没有 IDisposable 表面类"
                                f"（正向形状不对；若是反向接口请写 CA_BIND_REVERSE）")
    return problems


def _check_bindings(product_dir: Path) -> list[str]:
    # 绑定判据（binding-stub-and-shapes 任务 2.8）：签名对拍 + 两侧对齐 + 结构桩 + 覆盖率。
    # 产物目录由这里传进去，脚本里不再留第二份硬编码路径；stdout 原样转发，
    # 否则判据打印的夹具桩数会被吞掉（调用方就再也看不见那 7 个未覆盖的桩）。
    failures: list[str] = []
    print(f"  [绑定判据] check_bindings.py --product-dir {product_dir}", flush=True)
    try:
        verdict = subprocess.run(
            [sys.executable, str(PROJECT_DIR / "Tools" / "CodeGen" / "check_bindings.py"),
             "--product-dir", str(product_dir)],
            cwd=str(PROJECT_DIR), capture_output=True, text=True,
            encoding="utf-8", errors="replace")
        for line in (verdict.stdout or "").splitlines():
            print(f"    {line}", flush=True)
        for line in (verdict.stderr or "").splitlines():
            print(f"    {line}", flush=True)
        if verdict.returncode != 0:
            failures.append(
                f"绑定判据失败（退出码 {verdict.returncode}）：见上面 check_bindings.py 的输出")
    except Exception as exc:  # noqa: BLE001
        failures.append(f"绑定判据跑不起来：{type(exc).__name__}: {exc}")
    model = PROJECT_DIR / "Tools" / "CodeGen" / "check_binding_model.py"
    result = subprocess.run([sys.executable, str(model), "--product-dir", str(product_dir)])
    if result.returncode:
        failures.append("绑定调用清单与实际函数表不一致")
    return failures


# Binding headers share value types and registry fragments. Cache the validated
# set as a unit, with the same lifetime as the directory consumed by both sides.
_BINDING_STAMP = '.bindings.stamp.json'


def _binding_products(directory: Path) -> dict[str, str]:
    return {p.relative_to(directory).as_posix(): _sha256_file(p)
            for p in directory.rglob('*') if p.is_file() and p.name != _BINDING_STAMP}


def _binding_inputs(tool: Path, includes: dict, dependencies: set[str]) -> dict:
    # Include policy and audit sources, so a successful cache hit cannot bypass
    # a new rejection rule or changes to binding IDs.
    codegen_dir = PROJECT_DIR / "Tools" / "CodeGen"
    changes = PROJECT_DIR / "openspec" / "changes"
    files = {tool, tool.with_name("libclang.dll"), Path(__file__).resolve(),
             codegen_dir / "check_bindable_audit.py", codegen_dir / "check_bindings.py", INTERFACE_ID_LOCK,
             codegen_dir / "graph_records.py", codegen_dir / "GraphRecord.cs.in", codegen_dir / "GraphReplay.h.in",
             codegen_dir / "binding_fingerprint.py", codegen_dir / "binding_slots.py",
             *codegen_dir.glob("*.lock"),
             *changes.glob("*/evidence/bindable-audit.md"),
             *changes.glob("archive/*/evidence/bindable-audit.md"),
             *(PROJECT_DIR / h for h in includes)}
    dirs = {d for args in includes.values() for d in _include_dirs(args)}
    dirs.update(Path(p).parent for p in dependencies)
    return {
        "files": {str(p): _sha256_file(p) for p in files},
        "deps": {p: _sha256_file(Path(p)) for p in dependencies},
        "dirs": {str(d): _dir_listing_hash(d, {}) for d in dirs},
        "includes": includes,
        "clang_env": {k: os.environ.get(k) for k in ("INCLUDE", "CPATH", "CPLUS_INCLUDE_PATH")},
    }


def _publish_bindings(stage: Path, live: Path, previous: Path) -> None:
    # Both renames stay on the same volume. On Windows an open handle can
    # prevent a rename; never delete the good copy until the switch succeeds.
    if live.exists():
        live.rename(previous)
    try:
        stage.rename(live)
    except BaseException:
        if previous.exists():
            previous.rename(live)
        raise
    if previous.exists():
        shutil.rmtree(previous)


def build_bindings(force: bool = False) -> list[str]:
    if not CODEGEN_BINDINGS:
        return []
    return _publish_package(BUILD_DIR, BUILD_DIR / "codegen" / "bindings",
                            CODEGEN_BINDINGS, CODEGEN_REGISTRIES, _check_bindings, force)


def publish_binding_package(root: Path, headers, registries, validate: Callable[[Path], list[str]],
                            *, force: bool = False) -> list[str]:
    """Publish an independent binding package outside the engine output tree.

    The package owns its validation policy and bin/compile_commands inputs.
    The engine's codegen/bindings always goes through build_bindings.
    """
    root = root.resolve()
    live = root / "packages" / "bindings"
    if live.resolve() != live or live.is_relative_to((PROJECT_DIR / "out" / "build").resolve()):
        raise ValueError("Independent bindings require a separate output root")
    # The package supplies output names, never paths into another publisher's tree.
    def relative_output(value: str, *, directory=False):
        path = Path(value)
        if path.anchor or ".." in path.parts or ":" in value or (
                not directory and (len(path.parts) != 1 or path.name != value)):
            raise ValueError(f"Invalid binding package output: {value!r}")

    for _, _, stems in headers:
        for stem in stems:
            relative_output(stem)
    for subdir, _, members in registries:
        relative_output(subdir, directory=True)
        for _, tag in members:
            relative_output(tag)
    return _publish_package(root, live, headers, registries, validate, force)


def _publish_package(root: Path, live: Path, headers, registries,
                     validate: Callable[[Path], list[str]], force: bool) -> list[str]:
    if not headers:
        return ["Empty binding package"]
    tool = root / "bin" / "CodeGen.exe"
    cc_file = root / "compile_commands.json"
    for required in (tool, cc_file):
        if not required.is_file():
            return [f"绑定：找不到 {required}"]
    entries = json.loads(cc_file.read_text(encoding="utf-8"))
    includes = {h: _binding_includes(entries, h) for h, _, _ in headers}
    previous = live.with_name(".bindings-previous")
    live.parent.mkdir(parents=True, exist_ok=True)
    if previous.exists():
        if not live.exists():
            previous.rename(live)
        else:
            shutil.rmtree(previous)

    def inputs_for(dependencies):
        inputs = _binding_inputs(tool, includes, dependencies)
        # Include order, expected products and registry membership in the cache key.
        inputs["package"] = json.dumps([headers, registries], ensure_ascii=False)
        return inputs

    if not force:
        try:
            saved = json.loads((live / _BINDING_STAMP).read_text(encoding="utf-8"))
            dependencies = set(saved["inputs"]["deps"])
            hit = (dependencies and saved["inputs"] == inputs_for(dependencies)
                   and saved["products"] == _binding_products(live))
        except (OSError, ValueError, KeyError, TypeError):
            hit = False
        if hit:
            print("  [绑定] 内容指纹一致，复用已发布产物并重新核对。", flush=True)
            return validate(live)

    with tempfile.TemporaryDirectory(prefix="bindings-", dir=root) as scratch:
        stage = Path(scratch) / "bindings"
        stage.mkdir()
        dependencies: set[str] = set()
        failures = _emit_bindings(tool, stage, includes, dependencies, headers, registries)
        if failures:
            return failures
        failures = validate(stage)
        if failures:
            return failures
        products = _binding_products(stage)
        inputs = inputs_for(dependencies)
        missing = [p for p, digest in inputs["deps"].items() if not digest]
        if missing:
            return [f"绑定依赖在生成期间消失：{missing[0]}"]
        stamp = {"inputs": inputs, "products": products}
        (stage / _BINDING_STAMP).write_text(
            json.dumps(stamp, ensure_ascii=False, sort_keys=True, indent=2) + "\n", encoding="utf-8")
        # Avoid recompiling an unchanged native consumer after a forced run.
        for name, digest in products.items():
            if digest == _sha256_file(live / name):
                shutil.copystat(live / name, stage / name)
        _publish_bindings(stage, live, previous)
    return []


def _emit_bindings(tool: Path, out_dir: Path, includes_by_header: dict,
                   dependencies: set[str], headers, registries, *, discovery: bool = False) -> list[str]:
    repo_root = PROJECT_DIR
    script = repo_root / "Tools" / "CodeGen" / "check_bindable_audit.py"
    failures: list[str] = []

    # 已知接口清单按**完整限定名**去重（本批 1.1）：同一个短名可以出现在多个命名空间，
    # 不再以短名为主键、也不再按短名冲突拒绝；映射后 C# 全名冲突由生成器非零点名。
    known: list[tuple[str, str]] = []
    known_qualified: set[str] = set()
    # 每个头自己声明的接口（按**完整限定名**）：`--known-interface` 传给别人，但**不能**传给它自己 ——
    # 登记表分片那一轮里，生成器会把"主头里的 CA_BIND"和"known-interface 清单"两边都登记，
    # 自己传自己就是同一个编号登记两次（实测报 `编号 12 重复：WindowHandle … 与 WindowHandle …`）。
    own_interfaces: dict[str, set[str]] = {}
    for header, name, _expected in headers:
        cmd = [str(tool), header, "--list-bind-interfaces"] + includes_by_header[header] + ["-xc++"]
        proc = subprocess.run(cmd, cwd=str(repo_root), capture_output=True, text=True,
                              encoding="utf-8", errors="replace")
        if proc.returncode != 0:
            detail = (proc.stderr or proc.stdout or "").strip()
            failures.append(f"绑定清单 {name} 失败（exit {proc.returncode}）：{detail[:800]}")
            continue
        listed = 0
        for line in (proc.stdout or "").splitlines():
            text = line.strip()
            if "=" not in text:
                continue
            short_name, qualified = text.split("=", 1)
            listed += 1
            own_interfaces.setdefault(header, set()).add(qualified)
            if qualified in known_qualified:
                continue
            known_qualified.add(qualified)
            known.append((short_name, qualified))
        print(f"  [绑定清单] {name} ← {header}：{listed} 个接口", flush=True)
    known_args = [f"--known-interface={short}={qualified}"
                  for short, qualified in sorted(known)]
    # （`known_args` 供登记表汇总那一步用；逐头的 `--emit-binding` 传的是**去掉自己**的清单，
    #  见下面的 per-header 过滤 —— 自己传自己会让同一个编号登记两次。）

    # 登记表发射输入（本 change 任务 1.1）：头文件 → [(产物目录, 段名, 分片标签), ...]。
    # 分片在 `--emit-binding` 那一轮写出，全部绑定输入跑完后由 `--emit-registry` 汇总。
    # 段名（host / fixture）同时传给生成器：编号从锁文件的同名段里取。
    registry_membership: dict[str, list[tuple[Path, str, str]]] = {}
    for subdir, scope, inputs in registries:
        product_dir = out_dir / subdir
        product_dir.mkdir(parents=True, exist_ok=True)
        for header, tag in inputs:
            registry_membership.setdefault(header, []).append((product_dir, scope, tag))

    shared_types: dict[str, tuple[str, str]] = {}  # 短名 -> (完整限定名, 文件内容哈希)
    for header, name, expected in headers:
        includes = includes_by_header[header]
        cmd = [str(tool), header, "--emit-binding", "--out-dir", str(out_dir),
               "--audit-script", str(script)] + [
                   f"--known-interface={short}={qualified}"
                   for short, qualified in known if qualified not in own_interfaces.get(header, set())]
        from Tools.CodeGen import graph_records
        for guarded_type in ("GPUGraph", "ImageHandle", "CRenderBackend"):
            cmd.extend(["--guard-type", "graphics_backend::" + guarded_type])
        if header == graph_records.HEADER:
            cmd.extend(graph_records.options())
        if registries and not discovery:
            cmd += ["--method-lock", str(METHOD_LOCK)]
        for part_dir, scope, tag in registry_membership.get(header, []):
            cmd += ["--registry-part", tag, "--registry-part-dir", str(part_dir),
                    "--id-lock", str(INTERFACE_ID_LOCK), "--id-scope", scope]
        cmd += includes + ["-xc++"]
        print(f"  [绑定] {name} ← {header}", flush=True)
        proc = subprocess.run(cmd, cwd=str(repo_root), capture_output=True, text=True,
                              encoding="utf-8", errors="replace")
        if proc.returncode != 0:
            detail = (proc.stderr or proc.stdout or "").strip()
            failures.append(f"绑定 {name} 失败（exit {proc.returncode}）：{detail[:800]}")
            continue
        deps = [line.removeprefix("CodeGen deps: ") for line in proc.stdout.splitlines()
                if line.startswith("CodeGen deps: ")]
        if not deps:
            failures.append(f"绑定 {name} 没有报告依赖，无法安全复用。")
        dependencies.update(str((repo_root / p).resolve()) for p in deps)
        # 共享公开值类型（任务 2.3 / 本批 D6）：生成器逐行报告 `[共享类型] <限定名线形>=<完整限定名>`；
        # 同一份限定名只发一份、内容必须逐字节相同；同一个线形文件名不许对应两个限定名。
        for line in (proc.stderr or "").splitlines():
            marker = "[共享类型] "
            if marker not in line:
                continue
            entry = line.split(marker, 1)[1].strip()
            if "=" not in entry:
                continue
            linear_name, qualified = entry.split("=", 1)
            path = out_dir / f"{linear_name}.Bindings.cs"
            if not path.is_file():
                failures.append(f"共享值类型 {linear_name}={qualified} 声明了，但没有产出 "
                                f"{path.name}")
                continue
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            previous = shared_types.get(qualified)
            if previous is not None and previous[0] != linear_name:
                failures.append(
                    f"共享值类型冲突：限定名 {qualified} 同时产出 {previous[0]} 与 {linear_name}")
                continue
            if previous is not None and previous[1] != digest:
                failures.append(
                    f"共享值类型内容不一致：{qualified}（{linear_name}）两次生成的内容哈希不同"
                    f"（{previous[1][:12]} / {digest[:12]}）")
                continue
            shared_types[qualified] = (linear_name, digest)
        # 逐条核：期望清单里**每一个**接口都必须有产物。
        # 旧写法先过滤掉不存在的、再判断"过滤后是否为空"，只要有一个存在就放行 ——
        # `IWindowSystem` 没产出时构建照样绿（实测过一次）。
        # 本批 D5：按精确文件名逐文件 `is_file()`；前缀通配 `<stem>.Bindings.*` 会连改名件
        # `<stem>.Bindings.cs.redbak` 一起放行（2026-11-21 红态实测：.cs 改名后闸门仍然绿）。
        missing = [stem for stem in expected
                   if not all((out_dir / f"{stem}{suffix}").is_file()
                              for suffix in CODEGEN_BINDING_PRODUCT_SUFFIXES)]
        present = [stem for stem in expected if stem not in missing]
        print(f"    [绑定] 产物：{', '.join(present) if present else '（无）'}", flush=True)
        if missing:
            failures.append(
                f"绑定 {name} 退出码 0，但缺少这些接口的产物：{', '.join(missing)}"
                f"（生成器自报的接口数见上面 [接口] 行）")
        # csharp-reverse-interface-binding 2.4：闸门认**反向两件套**（基类 .cs + 代理 .cpp）。
        # 正向产物仍是 `public sealed class … : IDisposable` 表面类；反向产物是公开抽象基类 + C++ 代理，
        # 用产物里的类别标记区分。两边形状互装（正向缺 IDisposable / 反向没有抽象基类或代理）都点名。
        failures.extend(check_binding_product_shapes(out_dir, present))

    # ---- 登记表汇合与期望产物（render-interface-merge 任务 1.3 / 1.4）----
    # 每个登记输入在 `--emit-binding` 那一轮写一份分片；这里按登记表逐个汇合。
    # 分片缺失 = 对应输入在写分片之前就失败了（上面已有失败条目），这里再点名一次避免静默。
    for subdir, scope, inputs in registries:
        product_dir = out_dir / subdir
        label = "主登记表" if not subdir else f"登记表（{subdir}）"
        part_paths = [product_dir / f"{tag}.registry.part" for _header, tag in inputs]
        missing_parts = [path for path in part_paths if not path.is_file()]
        if missing_parts:
            failures.append(
                f"{label}：登记输入没有产出分片：{', '.join(path.name for path in missing_parts)}"
                f"（生成器在写分片之前就失败了，见上面的绑定失败）")
        else:
            cmd = [str(tool), "--emit-registry", "--out-dir", str(product_dir),
                   "--id-lock", str(INTERFACE_ID_LOCK), "--id-scope", scope]
            for path in part_paths:
                cmd += ["--registry-part-file", str(path)]
            print(f"  [登记表] {label} ← {len(inputs)} 个输入", flush=True)
            proc = subprocess.run(cmd, cwd=str(repo_root), capture_output=True, text=True,
                                  encoding="utf-8", errors="replace")
            if proc.returncode != 0:
                detail = (proc.stderr or proc.stdout or "").strip()
                failures.append(f"{label}汇总失败（exit {proc.returncode}）：{detail[:800]}")
            else:
                for line in (proc.stdout or "").splitlines():
                    if line.startswith("CodeGen wrote: "):
                        print(f"    [登记表] {line[len('CodeGen wrote: '):]}", flush=True)
        # 期望产物（任务 1.4 的闸门）：三份登记产物缺一即构建失败并点名。
        # 用**精确文件名**而不是前缀通配：`BindingRegistry.Bindings.*` 会连
        # `BindingRegistry.Bindings.h.redbak` 这种旧产物改名件一起放行（实测过一次：
        # 把产物改成 .redbak 后前缀检查仍然通过，只有 check_bindings 抓到了缺失）。
        # 红态构造只能走源码侧（假前缀 / 注释掉上面的汇合调用）—— 删生成物会被下一次构建重新生成。
        for filename in ("BindingRegistry.Bindings.h", "BindingRegistry.Bindings.cpp",
                         "EngineApi.Bindings.cs"):
            if not (product_dir / filename).is_file():
                failures.append(f"{label}：缺少登记产物 {filename}（目录 {product_dir}）")
    if not failures and graph_records.HEADER in includes_by_header:
        graph_records.generate(out_dir)
    if not failures and registries and not discovery:
        from Tools.CodeGen.binding_fingerprint import write_fingerprints
        write_fingerprints(out_dir)
    return failures


def update_methods(initial: bool) -> int:
    """Import the last complete tables, or discover changes without publishing a build."""
    from Tools.CodeGen.binding_slots import update
    if initial:
        # Import from the actual prior release, never reassign by today's declaration order.
        products = BUILD_DIR / "codegen" / "bindings"
        stamp = json.loads((products / _BINDING_STAMP).read_text(encoding="utf8"))
        if stamp["products"] != _binding_products(products):
            raise ValueError("previous binding products changed since publication")
        check = METHOD_LOCK.with_name("check_binding_model.py")
        if subprocess.call([sys.executable, str(check), "--product-dir", str(products)]):
            return 1
        update(METHOD_LOCK, products, initial=True)
        return 0
    if error := ensure_codegen_tool():
        print(error)
        return 1
    entries = json.loads((BUILD_DIR / "compile_commands.json").read_text(encoding="utf8"))
    includes = {h: _binding_includes(entries, h) for h, _, _ in CODEGEN_BINDINGS}
    with tempfile.TemporaryDirectory(prefix="discover-", dir=BUILD_DIR) as scratch:
        products = Path(scratch)
        errors = _emit_bindings(BUILD_DIR / "bin" / "CodeGen.exe", products,
                                includes, set(), CODEGEN_BINDINGS, CODEGEN_REGISTRIES, discovery=True)
        if errors:
            print("\n".join(errors))
            return 1
        update(METHOD_LOCK, products, initial=False)
    return 0


def update_interface_ids() -> int:
    """发号入口（本 change 任务 1.2）：逐登记输入跑 `CodeGen --update-ids`，只改锁文件。

    编号不许人填：新接口进表时跑一次这个命令，工具在锁里追加一行（该段水位 + 1）、删掉
    标注已经消失的行，既有行一字不动；它不产任何绑定产物，构建随后照常跑。
    """
    # 发号只需要工具 + compile_commands：不先跑全量构建也得把工具编到最新（否则旧 exe 不认识
    # `--update-ids`，会退化成"每个头都 parse failed (error=4)"这种误导性红态）。
    if tool_error := ensure_codegen_tool():
        print(f"发号失败：{tool_error}")
        return 1
    tool = BUILD_DIR / "bin" / "CodeGen.exe"
    if not tool.is_file():
        print(f"发号失败：找不到 {tool}（先跑一次 python build.py --config Debug 把工具编出来）")
        return 1
    cc_file = BUILD_DIR / "compile_commands.json"
    if not cc_file.is_file():
        print(f"发号失败：找不到 {cc_file}（需要上一次 configure 导出的编译数据库来定位 include）")
        return 1
    entries = json.loads(cc_file.read_text(encoding="utf-8"))
    print(f"  [发号] 锁文件：{INTERFACE_ID_LOCK}")
    # 工具路径与构建时刻必须打出来：`--update-ids` 是工具**后加**的能力，用错预设（例如漏了
    # `--config Debug`，落到另一个预设目录）会拿到一个月前的旧 exe —— 它不认识这个参数，会把
    # `--lock/--scope/-I` 当 clang 参数去解析，于是每个头都报 `libclang: parse failed (error=4)`，
    # 看起来像"所有头都坏了"，实际是命令选错了工具。
    print(f"  [发号] 工具：{tool}（config={config}，"
          f"mtime={time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(tool.stat().st_mtime))}）")
    failures = 0
    for _subdir, scope, inputs in CODEGEN_REGISTRIES:
        for header, _tag in inputs:
            includes = _binding_includes(entries, header)
            cmd = [str(tool), header, "--update-ids", "--lock", str(INTERFACE_ID_LOCK),
                   "--scope", scope] + includes + ["-xc++"]
            print(f"  [发号] {scope} ← {header}", flush=True)
            proc = subprocess.run(cmd, cwd=str(Path(__file__).resolve().parent),
                                  capture_output=True, text=True, encoding="utf-8", errors="replace")
            for line in (proc.stderr or "").splitlines():
                print(f"    {line}", flush=True)
            if proc.returncode != 0:
                failures += 1
    if failures > 0:
        print("  [发号] 有失败。先确认两件事：① 用同一个 --config 跑一次 python build.py 把工具编出来"
              "（工具比源码旧时，--update-ids 的能力可能压根不在那个 exe 里）；"
              "② 打印出来的 [发号] 工具路径是你以为的那个预设。")
    return 1 if failures else 0


def main() -> None:
    global config, BUILD_DIR, NINJA_FILE

    # Consume --config <name> here so its value never reaches the
    # target-argument scan below.
    config = DEFAULT_CONFIG
    args = []
    i = 0
    while i < len(sys.argv[1:]):
        a = sys.argv[1:][i]
        if a == "--config":
            if i + 1 >= len(sys.argv[1:]) or sys.argv[1:][i + 1].startswith("--"):
                print(f"ERROR: --config requires a value, one of: {list(CONFIGS)}")
                sys.exit(1)
            config = sys.argv[1:][i + 1]
            i += 2
            continue
        args.append(a)
        i += 1
    if config not in CONFIGS:
        print(f"ERROR: unknown config '{config}', expected one of: {list(CONFIGS)}")
        sys.exit(1)

    BUILD_DIR = PROJECT_DIR / "out" / "build" / CONFIGS[config]
    NINJA_FILE = BUILD_DIR / "build.ninja"

    # 发号入口（本 change 任务 1.2）：只改锁文件，不 configure、不编译、不产绑定。
    if "--import-methods" in args or "--update-methods" in args:
        sys.exit(update_methods("--import-methods" in args))
    if "--update-ids" in args:
        sys.exit(update_interface_ids())

    # 两个开关随「生成物入库」一起删除，**传了就明确拒绝**。不这么写的话它们是**静默通过**的：下面逐个吃
    # 参数、只认自己认识的那几个，其余一律忽略（`git grep -n -F "unknown" -- build.py` 零命中），于是
    # 习惯了 `--no-codegen` 的人会以为「只编译不生成」，实际构建照常生成，什么提示都没有。
    removed = [a for a in args if a in ("--no-codegen", "--commit-generated")]
    if removed:
        print(f"ERROR: {removed[0]} 已随「生成物入库」一起删除 —— 生成物只落构建目录、每次构建现场生成，")
        print("       既没有「只编译、不生成」这条快路，也没有「把产物写回仓库」这个动作。")
        print("       要强制全量生成用 --codegen-all。")
        sys.exit(1)

    configure_step = "--no-configure" not in args
    force_configure = "--configure" in args
    with_tracy = "--with-tracy" in args
    cache = BUILD_DIR / "CMakeCache.txt"
    if cache.exists():
        previous = "CA_WITH_TRACY:BOOL=ON" in cache.read_text(encoding="utf-8", errors="replace").splitlines()
        if previous != with_tracy:
            if not configure_step:
                sys.exit("Tracy selection changed; remove --no-configure to update this build.")
            force_configure = True
    codegen_all = "--codegen-all" in args
    offline_fetch = "--offline-fetch" in args
    without_managed = "--without-managed" in args
    target = next((a for a in args if not a.startswith("--")), None)

    print("=== CascadedEngine Build Script (Python) ===")
    print(f"  Visual Studio : {find_vs_path()}")
    print(f"  Config        : {config} (preset {CONFIGS[config]})")
    print(f"  Build dir     : {BUILD_DIR}")

    if configure_step and not force_configure:
        changed = configure_inputs_changed()
        if changed:
            print(f"  (CMake 配置输入变了：{changed} —— 重新 configure)")
        else:
            print("  (CMake 配置输入都没动 —— 跳过 configure，要强制重配就加 --configure)")
            configure_step = False

    total_start = time.perf_counter()
    configure_seconds = codegen_seconds = build_seconds = 0.0

    if configure_step:
        started = time.perf_counter()
        configure(offline_fetch=offline_fetch, with_tracy=with_tracy)
        patch_ninja()
        configure_seconds = time.perf_counter() - started
    # codegen 每次构建都跑（在没有"入库副本"之后，这是唯一的产物来源）。它需要 compile_commands.json，
    # 上一次 configure 会把它留在盘上；文件不在时 codegen() 会报出来，构建以"生成段"专属的信息失败，
    # 不会掉成一句光秃秃的 C1083。
    started = time.perf_counter()
    try:
        codegen_failures = codegen(force=codegen_all)
    except Exception as exc:  # noqa: BLE001 — 生成段的任何意外都要报成"生成失败"，不是裸 traceback
        codegen_failures = [f"生成段意外出错：{type(exc).__name__}: {exc}"]
    codegen_seconds = time.perf_counter() - started
    try:
        binding_failures = [] if codegen_failures else build_bindings(force=codegen_all)
    except Exception as exc:  # noqa: BLE001 — 绑定段的意外同样按"生成失败"报
        binding_failures = [f"绑定段意外出错：{type(exc).__name__}: {exc}"]
    codegen_failures.extend(binding_failures)
    if codegen_failures:
        # Printed BEFORE the build: `build()` exits on the first compile error, and the report used to sit
        # after it — so when codegen and the compile both failed, the codegen list (the actionable one: a
        # tool refusal names the member and the reason) was never shown at all.
        print()
        print("=" * 60)
        print(f"CODEGEN FAILED ({len(codegen_failures)}) — the generated headers are not in the state this "
              f"build expects")
        for msg in codegen_failures:
            print(f"  - {msg}")
        print("=" * 60)
        # Failed publication leaves the previous ABI on disk. Never compile a
        # new host against it, or copy a partially upgraded binary set.
        if binding_failures:
            sys.exit(1)
    started = time.perf_counter()
    build(target)
    build_seconds = time.perf_counter() - started

    started = time.perf_counter()
    if without_managed:
        print()
        print("  已跳过托管侧，C# 不可用（--without-managed）：产物目录里不会有 Scripting.Managed.dll")
    else:
        try:
            build_managed("--render-fixtures" in args)
            if "--check-profiler-await" in args:
                check_profiler_await(shutil.which("dotnet"), BUILD_DIR / "managed" / "Scripting.Managed.dll")
        except Exception as exc:  # noqa: BLE001 — 托管侧任何失败都要报成"构建失败"，不是裸 traceback
            print()
            print("=" * 60)
            print(f"托管侧构建失败：{exc}")
            print("=" * 60)
            sys.exit(1)
    managed_seconds = time.perf_counter() - started

    started = time.perf_counter()
    try:
        build_editor_web()
    except Exception as exc:  # noqa: BLE001 — 前端构建失败同样算构建失败（不静默留旧 dist）
        print()
        print("=" * 60)
        print(f"前端构建失败：{exc}")
        print("=" * 60)
        sys.exit(1)
    web_seconds = time.perf_counter() - started

    print()
    print(f"  [耗时] configure {configure_seconds:.1f}s / codegen {codegen_seconds:.1f}s / "
          f"编译 {build_seconds:.1f}s / 托管侧 {managed_seconds:.1f}s / 前端 {web_seconds:.1f}s / "
          f"合计 {time.perf_counter() - total_start:.1f}s")

    if codegen_failures:
        print()
        print("=" * 60)
        print(f"CODEGEN FAILED ({len(codegen_failures)}) — build not reported as successful")
        print("=" * 60)
        sys.exit(1)

    print()
    print("=" * 60)
    print("BUILD SUCCESSFUL")
    print("=" * 60)


if __name__ == "__main__":
    main()
