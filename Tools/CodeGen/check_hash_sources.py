"""扫出引擎里"当哈希键用"的类型，逐个打印它的**算法来源**；有来源不明的就非零退出。

用法（在仓库根执行）：

    python Tools/CodeGen/check_hash_sources.py              # 只打印汇总与来源不明的那些
    python Tools/CodeGen/check_hash_sources.py --list-all    # 把每个键类型与它的来源都列出来
    python Tools/CodeGen/check_hash_sources.py --self-test   # 运行正反例自测并退出

覆盖范围（两阶段静态扫描）：
1. 直接键写法：`HashObj<X>`、`cacore::hash<X>`、`cacore::hash_256<X>`、`unordered_map<X,`、
   `unordered_set<X,`、`shared_dic<X,`、`HashDictionary<X,`；
2. 手写 `custom_hash_trait<Owner>` 体内的 `hasher.hash(obj.<member>)` 成员类型回溯；
3. 哈希链路（`CODEGEN_ANNOTATED` 类型与已触达结构体成员）中的容器元素类型（`castl::vector<X>`、
   `std::vector<X>`、`castl::array<X, N>`、`std::array<X, N>` 等）；
4. `using` / `typedef` 转发别名与单行宏间接层；
5. 同时剥离 `//` 行注释与 `/* ... */` 块注释，仅认可非注释的 `custom_hash_trait<T>` 与
   `CA_HASH_BY_BYTES(T)` 显式声明。

退出码：`0` = 每个键类型都有来源；`1` = 有来源不明的（逐个点名）；`2` = 判据自身失效（找不到清单或源码）。
"""

import argparse
import os
import re
import sys
from collections import deque
from pathlib import Path

# 控制台默认代码页编不出中文（本机是 cp1252），会以 UnicodeEncodeError 结束 —— 与 `build.py` 同样的处置。
for _stream in (sys.stdout, sys.stderr):
    _stream.reconfigure(encoding="utf-8", errors="replace")

REPO = Path(__file__).resolve().parents[2]
MANIFEST_FILE = REPO / "build.py"

# 扫哪些后缀的源码；`openspec/` 与构建目录整棵排除（那里是历史与产物，不是要被改的代码）。
SOURCE_SUFFIXES = (".h", ".hpp", ".hh", ".cpp", ".cxx", ".cc")
EXCLUDE_DIRS = {
    "openspec", "out", "tmp", "node_modules", ".git", ".claude", ".agent",
    ".review_tmp", ".review_tmp_reverse", "_deps", "Tools",
}

# 「谁被当键用」的直接写法（用平衡 `<...>` 提取首个模板实参，仅在容器的自定义 Hasher/Equal 模板位跳过）。
DIRECT_WRAPPER_RE = re.compile(
    r"\b(HashObj|cacore::hash|cacore::hash_256|VKHashFunc|unordered_map|unordered_set|shared_dic|HashDictionary)\s*<"
)

# 标准库内置可哈希键类型。
STD_BUILTIN_KEYS = {
    "std::thread::id",
    "std::string",
    "std::string_view",
    "std::wstring",
    "std::u8string",
    "std::filesystem::path",
    "std::type_index",
    "castl::string",
    "castl::string_view",
    "string",
    "string_view",
    "wstring",
}

# 标准库类型特征元函数（表达式写法，非独立用户类型）。
STD_TYPE_TRAIT_META = {
    "std::remove_cvref_t",
    "std::remove_cv_t",
    "std::remove_const_t",
    "std::remove_reference_t",
    "std::decay_t",
    "std::underlying_type_t",
}

# 容器包装名：哈希容器时会逐元素递归哈希其模板实参类型。
CONTAINER_WRAPPERS = {
    "vector", "small_vector", "array", "deque", "list", "span", "optional",
    "pair", "tuple", "map", "unordered_map", "set", "unordered_set", "shared_dic",
    "HashDictionary", "bitset",
}

# 值包装模板：内部直接对模板实参 T 求哈希（`TypedVKHashVal<T>` 只含已算好的 `VKHashVal` 幽灵类型包装，
# 其 `custom_hash_trait` 只哈希 `obj.hashVal`，实际对 T 求哈希的入口是上方的 `VKHashFunc<T>`）。
VALUE_HASH_WRAPPERS = {"HashObj"}

# 显式手写特化与按字节声明宏（排除 `friend struct custom_hash_trait<...>`）。
TRAIT_STRUCT_RE = re.compile(
    r"(?<!friend\s)\bstruct\s+custom_hash_trait<\s*(?:::)?\s*((?:[A-Za-z_]\w*::)*[A-Za-z_]\w*)"
)
HASH_BY_BYTES_RE = re.compile(
    r"\bCA_HASH_BY_BYTES\(\s*(?:::)?\s*((?:[A-Za-z_]\w*::)*[A-Za-z_]\w*)\s*\)"
)

# `using X = …;` 与 `typedef … X;` 别名。
ALIAS_USING_RE = re.compile(r"\busing\s+([A-Za-z_]\w*)\s*=\s*([^;]+);")
ALIAS_TYPEDEF_RE = re.compile(r"\btypedef\s+([^;{}]+?)\s+([A-Za-z_]\w*)\s*;")
ALIAS_SOURCE_HINT = re.compile(r"\b(HashObj|TypedVKHashVal|NameHash|PathHash)\b")

# 单行宏间接层：`#define WRAP(T) CA_HASH_BY_BYTES(T)` 与 `#define TYPE_ALIAS RealType`
MACRO_FUNC_HASH_RE = re.compile(
    r"^\s*#\s*define\s+([A-Za-z_]\w*)\s*\(\s*([A-Za-z_]\w*)\s*\)\s+.*\b(?:CA_HASH_BY_BYTES|custom_hash_trait)\b"
)
MACRO_OBJ_ALIAS_RE = re.compile(
    r"^\s*#\s*define\s+([A-Za-z_]\w*)\s+((?:(?:::)?[A-Za-z_]\w*(?:::[A-Za-z_]\w*)*(?:<[^;]+>)?))\s*$"
)

# 枚举声明：`enum [class|struct] Name`
ENUM_DECL_RE = re.compile(r"\benum(?:\s+(?:class|struct))?\s+([A-Za-z_]\w*)\b")

# Vulkan-Hpp / D3D12 / DXGI 枚举类型（标量底层整数，运行时走 enum 档）。
KNOWN_THIRD_PARTY_ENUMS = {
    "vk::DescriptorType", "vk::Format", "vk::ImageLayout", "vk::ImageType",
    "vk::ImageViewType", "vk::SampleCountFlagBits", "vk::AttachmentLoadOp",
    "vk::AttachmentStoreOp", "vk::PipelineBindPoint", "vk::PrimitiveTopology",
    "vk::PolygonMode", "vk::CullModeFlagBits", "vk::FrontFace", "vk::CompareOp",
    "vk::StencilOp", "vk::LogicOp", "vk::BlendFactor", "vk::BlendOp",
    "vk::Filter", "vk::SamplerMipmapMode", "vk::SamplerAddressMode",
    "vk::BorderColor", "vk::VertexInputRate", "vk::IndexType", "vk::SharingMode",
    "vk::ImageTiling", "vk::ComponentSwizzle", "vk::DynamicState",
    "DXGI_FORMAT", "D3D12_PRIMITIVE_TOPOLOGY_TYPE", "D3D12_INPUT_CLASSIFICATION",
    "D3D12_FILL_MODE", "D3D12_CULL_MODE", "D3D12_COMPARISON_FUNC",
    "D3D12_BLEND", "D3D12_BLEND_OP", "D3D12_LOGIC_OP", "D3D12_STENCIL_OP",
    "D3D12_RESOURCE_STATES", "D3D12_RESOURCE_DIMENSION", "D3D12_TEXTURE_LAYOUT",
    "D3D12_RESOURCE_FLAGS", "D3D12_FILTER", "D3D12_TEXTURE_ADDRESS_MODE",
}

TEMPLATE_PARAMS = {
    "T", "TKey", "TValue", "TObj", "ObjType", "Key", "Value", "DescType",
    "V", "E", "K", "H", "C", "BitType", "Type", "Elem", "Element", "TElement",
    "CompareMode", "hashAlg", "HashAlg", "Allocator",
}

SCALARS = {
    "bool", "char", "signed", "unsigned", "short", "int", "long", "float", "double",
    "wchar_t", "char8_t", "char16_t", "char32_t",
    "size_t", "ptrdiff_t", "intptr_t", "uintptr_t",
    "int8_t", "int16_t", "int32_t", "int64_t",
    "uint8_t", "uint16_t", "uint32_t", "uint64_t",
    "BYTE", "WORD", "DWORD", "UINT", "INT", "UINT8", "UINT16", "UINT32", "UINT64",
    "INT8", "INT16", "INT32", "INT64", "BOOL", "FLOAT",
    "VkFlags", "VkBool32", "VkDeviceSize",
}

SMART_POINTERS = {"shared_ptr", "unique_ptr", "weak_ptr", "ComPtr"}
THIRD_PARTY_HANDLES = {
    "VmaAllocation",
    "VkImage", "VkBuffer", "VkImageView", "VkBufferView", "VkSampler",
    "VkPipeline", "VkPipelineLayout", "VkDescriptorSet", "VkDescriptorSetLayout",
    "VkRenderPass", "VkFramebuffer", "VkCommandBuffer", "VkCommandPool",
    "VkFence", "VkSemaphore", "VkDeviceMemory", "VkShaderModule",
    "VkSwapchainKHR", "VkSurfaceKHR", "VkQueryPool",
    "ID3DBlob", "ID3D12RootSignature", "ID3D12PipelineState", "ID3D12Resource",
}

EXCEPTIONS_FILE = Path(__file__).resolve().parent / "hash_source_exceptions.txt"


def strip_comments(text: str) -> str:
    """剥离 C/C++ 行注释 (`//`)、块注释 (`/* ... */`) 与字符串/字符字面量内容，保留换行。"""
    out: list[str] = []
    i = 0
    n = len(text)
    in_str = ""
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if in_str:
            if ch == "\\" and i + 1 < n:
                if text[i + 1] == "\n":
                    out.append("\n")
                i += 2
                continue
            if ch == in_str:
                out.append(ch)
                in_str = ""
            elif ch == "\n":
                out.append("\n")
            i += 1
            continue
        if ch in ('"', "'"):
            in_str = ch
            out.append(ch)
            i += 1
            continue
        if ch == "/" and nxt == "/":
            i += 2
            while i < n and text[i] != "\n":
                i += 1
            continue
        if ch == "/" and nxt == "*":
            i += 2
            while i < n:
                if text[i] == "\n":
                    out.append("\n")
                    i += 1
                elif text[i] == "*" and i + 1 < n and text[i + 1] == "/":
                    i += 2
                    break
                else:
                    i += 1
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def load_exceptions(exceptions_file: Path = EXCEPTIONS_FILE) -> dict[str, str]:
    entries: dict[str, str] = {}
    if not exceptions_file.exists():
        return entries
    for line in exceptions_file.read_text(encoding="utf-8", errors="replace").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        name, _, reason = line.partition("#")
        entries[name.strip()] = reason.strip()
    return entries


def source_files(repo_root: Path = REPO) -> list[Path]:
    out = []
    for root, dirnames, filenames in os.walk(repo_root):
        dirnames[:] = [d for d in dirnames if d not in EXCLUDE_DIRS]
        root_path = Path(root)
        for name in filenames:
            p = root_path / name
            if p.suffix in SOURCE_SUFFIXES:
                out.append(p)
    return out


def manifest_type_names(manifest_file: Path = MANIFEST_FILE) -> set[str]:
    """`build.py` 接入清单里的类型名（短名，嵌套类型取最内层）。"""
    text = manifest_file.read_text(encoding="utf-8", errors="replace")
    start = text.find("CODEGEN_ANNOTATED = [")
    if start < 0:
        return set()
    end = text.find("\n]", start)
    block = text[start:end if end > 0 else len(text)]
    names = set()
    for m in re.finditer(r'^\s*\("([^"]+)",\s*"([^"]+)"', block, re.MULTILINE):
        names.add(m.group(2).split("::")[-1])
    return names


def _is_scalar_alias_rhs(rhs: str) -> bool:
    """判断 `using Foo = <rhs>;` 右侧是否为标量类型（如 `uint32_t`、`std::uint64_t`）。"""
    cleaned = re.sub(r"\b(?:const|volatile)\b", "", rhs).strip()
    cleaned = re.sub(r"\b(?:std|cacore)::", "", cleaned)
    cleaned = cleaned.lstrip(":").strip()
    tokens = cleaned.split()
    return bool(tokens) and all(tok in SCALARS for tok in tokens)


def _split_top_level(text: str, sep: str = ",") -> list[str]:
    parts: list[str] = []
    depth_angle = 0
    depth_paren = 0
    start = 0
    for idx, ch in enumerate(text):
        if ch == "<":
            depth_angle += 1
        elif ch == ">" and depth_angle > 0:
            depth_angle -= 1
        elif ch == "(":
            depth_paren += 1
        elif ch == ")" and depth_paren > 0:
            depth_paren -= 1
        elif ch == sep and depth_angle == 0 and depth_paren == 0:
            parts.append(text[start:idx].strip())
            start = idx + 1
    tail = text[start:].strip()
    if tail:
        parts.append(tail)
    return parts


def _extract_balanced(text: str, open_idx: int, open_ch: str, close_ch: str) -> tuple[str, int]:
    depth = 0
    i = open_idx
    n = len(text)
    while i < n:
        if text[i] == open_ch:
            depth += 1
        elif text[i] == close_ch:
            depth -= 1
            if depth == 0:
                return text[open_idx + 1:i], i + 1
        i += 1
    return "", n


def _parse_struct_fields(code: str, out_fields: dict[str, dict[str, str]]) -> None:
    """轻量大括号平衡扫描：收集 `struct/class Name { Type member; };` 成员声明（支持嵌套结构体）。"""
    header_re = re.compile(
        r"\b(?:struct|class)\s+(?:alignas\([^)]*\)\s+)?([A-Za-z_]\w*)(?:\s+final)?(?:\s*:[^{;]+)?\s*\{"
    )
    pos = 0
    n = len(code)
    while pos < n:
        m = header_re.search(code, pos)
        if not m:
            break
        name = m.group(1)
        if name == "custom_hash_trait":
            pos = m.end()
            continue
        brace_idx = m.end() - 1
        body, end_idx = _extract_balanced(code, brace_idx, "{", "}")
        if not body:
            pos = m.end()
            continue
        # 递归扫描嵌套结构体
        _parse_struct_fields(body, out_fields)
        fields = out_fields.setdefault(name, {})
        # 只保留顶层语句（跳过嵌套大括号内部，即成员函数体/嵌套类体）
        top_chars: list[str] = []
        depth = 0
        for ch in body:
            if ch == "{":
                depth += 1
                top_chars.append(";")
            elif ch == "}":
                if depth > 0:
                    depth -= 1
                top_chars.append(";")
            elif depth == 0:
                top_chars.append(ch)
        top_level = "".join(top_chars)
        for stmt in top_level.split(";"):
            stmt = stmt.strip()
            if not stmt:
                continue
            stmt = re.sub(r"^(?:public|private|protected)\s*:\s*", "", stmt).strip()
            if not stmt or stmt.startswith("#") or "(" in stmt:
                continue
            if re.match(r"^(?:using|typedef|friend|static_assert|enum|struct|class|template)\b", stmt):
                continue
            # 去掉初始化器 `= ...`
            lhs = stmt.split("=", 1)[0].strip()
            # 去掉数组下标 `[N]`
            lhs = re.sub(r"\[[^\]]*\]\s*$", "", lhs).strip()
            # 去掉 bitfield `: N`
            lhs = re.sub(r"\s*:\s*\d+\s*$", "", lhs).strip()
            # 去掉修饰符
            lhs = re.sub(r"\b(?:mutable|static|inline|constexpr|const|volatile|thread_local)\b", "", lhs).strip()
            if not lhs:
                continue
            mm = re.match(r"^(.*\S)\s+([A-Za-z_]\w*)$", lhs)
            if not mm:
                continue
            raw_type = mm.group(1).strip()
            member_name = mm.group(2).strip()
            if raw_type and member_name:
                fields[member_name] = raw_type
        pos = end_idx


def _parse_trait_member_hashes(code: str, rel: str, out_hashes: list[tuple[str, str, str]]) -> None:
    """解析 `struct custom_hash_trait<Owner> { ... hasher.hash(obj.<m1>, obj.<m2>, ...); ... }`。"""
    trait_re = re.compile(
        r"(?<!friend\s)\bstruct\s+custom_hash_trait<\s*(?:::)?\s*((?:[A-Za-z_]\w*::)*[A-Za-z_]\w*)\s*>\s*\{"
    )
    hash_call_open_re = re.compile(r"\b[A-Za-z_]\w*\.hash\s*\(")
    member_arg_re = re.compile(r"^\s*(?:[&*]\s*)?[A-Za-z_]\w*(?:\.|->)([A-Za-z_]\w*)\b")
    pos = 0
    n = len(code)
    while pos < n:
        m = trait_re.search(code, pos)
        if not m:
            break
        owner_full = m.group(1)
        owner_short = owner_full.split("::")[-1]
        brace_idx = m.end() - 1
        body, end_idx = _extract_balanced(code, brace_idx, "{", "}")
        if body:
            for hm in hash_call_open_re.finditer(body):
                paren_idx = hm.end() - 1
                args_str, _ = _extract_balanced(body, paren_idx, "(", ")")
                if not args_str:
                    continue
                for arg in _split_top_level(args_str, ","):
                    mm = member_arg_re.match(arg)
                    if mm:
                        out_hashes.append((owner_short, mm.group(1), rel))
        pos = end_idx


def _normalize_type_expr(raw: str) -> str:
    s = raw.strip()
    s = re.sub(r"\b(?:const|volatile|mutable|struct|class|typename)\b", "", s)
    s = s.replace("&", "").strip()
    s = re.sub(r"\s+", " ", s).strip()
    return s


def _expand_type_expr(
    raw_expr: str,
    rel: str,
    type_aliases: dict[str, str],
    macro_obj_aliases: dict[str, str],
    struct_fields: dict[str, dict[str, str]],
    manifest: set[str],
    traits_short: set[str],
    builtin_keys: set[str],
    keys: dict[str, set[str]],
    qualified_names: dict[str, str],
    expanded_structs: set[str],
) -> None:
    queue: deque[tuple[str, set[str]]] = deque()
    queue.append((raw_expr, set()))

    while queue:
        expr, seen_aliases = queue.popleft()
        cleaned = _normalize_type_expr(expr)
        if not cleaned or "*" in cleaned:
            continue
        if re.match(r"^\d+[uUlL]*$", cleaned):
            continue
        # 带模板参数：`Outer<A, B>`
        lt_idx = cleaned.find("<")
        if lt_idx != -1 and cleaned.endswith(">"):
            outer_full = cleaned[:lt_idx].strip().lstrip(":")
            outer_short = outer_full.split("::")[-1]
            inner_str = cleaned[lt_idx + 1:-1].strip()
            args = _split_top_level(inner_str, ",")
            if outer_full in STD_TYPE_TRAIT_META or outer_short in {"remove_cvref_t", "remove_cv_t", "decay_t"}:
                continue
            if outer_short in SMART_POINTERS:
                continue
            if outer_short in CONTAINER_WRAPPERS:
                if outer_short in {"unordered_map", "unordered_set", "map", "set"} and len(args) >= 3:
                    # 显式传入自定义 Hasher 时不走运行时分派链
                    if any(re.search(r"\b[A-Za-z_]\w*(Hash|Equal|Hasher)\b", a) for a in args[2:]):
                        continue
                for arg in args:
                    # 跳过 allocator / 数值常量 / 自定义 hasher 模板参数
                    if re.match(r"^\d+[uUlL]*$", arg.strip()):
                        continue
                    if "allocator" in arg.lower():
                        continue
                    queue.append((arg, seen_aliases))
                continue
            if outer_short in VALUE_HASH_WRAPPERS:
                if args:
                    queue.append((args[0], seen_aliases))
                continue
            if outer_short == "Flags" or outer_full.endswith("::Flags"):
                continue
            # 其他模板类型：剥去模板参数检查主体
            cleaned = outer_full

        full = cleaned.lstrip(":")
        if not re.match(r"^(?:[A-Za-z_]\w*::)*[A-Za-z_]\w*$", full):
            continue
        if full in STD_TYPE_TRAIT_META:
            continue
        if full in STD_BUILTIN_KEYS:
            builtin_keys.add(full)
            keys.setdefault(full, set()).add(rel)
            continue
        short = full.split("::")[-1]
        if short in TEMPLATE_PARAMS or short in STD_BUILTIN_KEYS:
            continue
        if short in SCALARS or full in KNOWN_THIRD_PARTY_ENUMS or short in KNOWN_THIRD_PARTY_ENUMS:
            continue

        # 宏别名转发
        if short in macro_obj_aliases and short not in seen_aliases and short not in traits_short and short not in manifest:
            queue.append((macro_obj_aliases[short], seen_aliases | {short}))
            continue

        # `using` / `typedef` 转发别名（若别名本身无直接特化/清单项，继续追查目标类型）
        if short in type_aliases and short not in seen_aliases and short not in traits_short and short not in manifest:
            rhs = type_aliases[short]
            if ALIAS_SOURCE_HINT.search(rhs):
                # 像 `using Foo = HashObj<Bar>;` —— 仍把 RHS 展开进去检查 Bar
                queue.append((rhs, seen_aliases | {short}))
                continue
            if _is_scalar_alias_rhs(rhs):
                continue
            queue.append((rhs, seen_aliases | {short}))
            continue

        keys.setdefault(short, set()).add(rel)
        if "::" in full and short not in qualified_names:
            qualified_names[short] = full

        # 若该类型进生成清单（CodeGen 会对每个成员调 hasher.hash），展开其成员声明检查容器元素与嵌套成员
        if short in manifest and short not in expanded_structs and short in struct_fields:
            expanded_structs.add(short)
            for member_type in struct_fields[short].values():
                queue.append((member_type, set()))


def scan_repo(
    repo_root: Path = REPO,
    manifest_file: Path = MANIFEST_FILE,
    exceptions_file: Path = EXCEPTIONS_FILE,
) -> tuple[int, list[tuple[str, str, int]], list[str], list[str], dict[str, set[str]], dict[str, str], int, int]:
    manifest = manifest_type_names(manifest_file)
    if not manifest:
        return 2, [], [], [], {}, {}, 0, 0

    files = source_files(repo_root)
    if not files:
        return 2, [], [], [], {}, {}, len(manifest), 0

    traits: set[str] = set()
    scalar_aliases: set[str] = set()
    type_aliases: dict[str, str] = {}
    macro_hash_wrappers: set[str] = set()
    macro_obj_aliases: dict[str, str] = {}
    enum_names: set[str] = set()
    struct_fields: dict[str, dict[str, str]] = {}
    trait_member_hashes: list[tuple[str, str, str]] = []
    direct_seeds: list[tuple[str, str]] = []
    file_codes: list[tuple[str, str]] = []

    # Pass 1：剥离全部注释，采集符号表、手写特化、宏与别名、结构体字段与成员哈希调用
    for path in files:
        try:
            raw = path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        rel = str(path.relative_to(repo_root)).replace("\\", "/")
        code = strip_comments(raw)
        file_codes.append((rel, code))

        for m in TRAIT_STRUCT_RE.finditer(code):
            traits.add(m.group(1).split("::")[-1])
        for m in HASH_BY_BYTES_RE.finditer(code):
            traits.add(m.group(1).split("::")[-1])
        for m in ENUM_DECL_RE.finditer(code):
            enum_names.add(m.group(1))

        for line in code.splitlines():
            mm = MACRO_FUNC_HASH_RE.match(line)
            if mm:
                macro_hash_wrappers.add(mm.group(1))
                continue
            mo = MACRO_OBJ_ALIAS_RE.match(line)
            if mo:
                mname, mrhs = mo.group(1), mo.group(2).strip()
                if mname != mrhs and not re.match(r"^\d+", mrhs):
                    macro_obj_aliases[mname] = mrhs

        for m in ALIAS_USING_RE.finditer(code):
            aname, rhs = m.group(1), m.group(2).strip()
            type_aliases[aname] = rhs
            if ALIAS_SOURCE_HINT.search(rhs) or _is_scalar_alias_rhs(rhs):
                scalar_aliases.add(aname)
        for m in ALIAS_TYPEDEF_RE.finditer(code):
            rhs, aname = m.group(1).strip(), m.group(2).strip()
            if aname and rhs and "(" not in rhs:
                type_aliases[aname] = rhs
                if ALIAS_SOURCE_HINT.search(rhs) or _is_scalar_alias_rhs(rhs):
                    scalar_aliases.add(aname)

        _parse_struct_fields(code, struct_fields)
        _parse_trait_member_hashes(code, rel, trait_member_hashes)

        for m in DIRECT_WRAPPER_RE.finditer(code):
            wrapper = m.group(1)
            lt_idx = m.end() - 1
            inner, _ = _extract_balanced(code, lt_idx, "<", ">")
            if not inner:
                continue
            targs = _split_top_level(inner, ",")
            if not targs:
                continue
            key_expr = targs[0].strip()
            if not key_expr or "*" in key_expr:
                continue
            if wrapper in {"unordered_map", "shared_dic", "HashDictionary"}:
                if len(targs) >= 3 and any(re.search(r"\b[A-Za-z_]\w*(Hash|Equal|Hasher)\b", a) for a in targs[2:]):
                    continue
            elif wrapper == "unordered_set":
                if len(targs) >= 2 and any(re.search(r"\b[A-Za-z_]\w*(Hash|Equal|Hasher)\b", a) for a in targs[1:]):
                    continue
            direct_seeds.append((key_expr, rel))

    # 识别经单参宏间接声明的 `MACRO_WRAPPER(TargetType)`
    if macro_hash_wrappers:
        wrap_re = re.compile(
            r"\b(?:" + "|".join(re.escape(w) for w in sorted(macro_hash_wrappers)) +
            r")\(\s*(?:::)?\s*((?:[A-Za-z_]\w*::)*[A-Za-z_]\w*)\s*\)"
        )
        for _, code in file_codes:
            for line in code.splitlines():
                if line.lstrip().startswith("#"):
                    continue
                for m in wrap_re.finditer(line):
                    traits.add(m.group(1).split("::")[-1])

    # Pass 2：可达哈希键闭包展开（直接键 + 成员哈希 + 清单结构体的容器/嵌套成员）
    builtin_keys: set[str] = set()
    keys: dict[str, set[str]] = {}
    qualified_names: dict[str, str] = {}
    expanded_structs: set[str] = set()

    for full, rel in direct_seeds:
        _expand_type_expr(
            full, rel, type_aliases, macro_obj_aliases, struct_fields,
            manifest, traits, builtin_keys, keys, qualified_names, expanded_structs,
        )

    for owner_short, member_name, rel in trait_member_hashes:
        fields = struct_fields.get(owner_short)
        if not fields or member_name not in fields:
            continue
        _expand_type_expr(
            fields[member_name], rel, type_aliases, macro_obj_aliases, struct_fields,
            manifest, traits, builtin_keys, keys, qualified_names, expanded_structs,
        )

    # 同时展开 `CODEGEN_ANNOTATED` 类型本身声明里的容器/嵌套成员
    for mtype in sorted(manifest):
        if mtype in struct_fields and mtype not in expanded_structs:
            expanded_structs.add(mtype)
            for member_type in struct_fields[mtype].values():
                _expand_type_expr(
                    member_type, "build.py:CODEGEN_ANNOTATED", type_aliases, macro_obj_aliases,
                    struct_fields, manifest, traits, builtin_keys, keys, qualified_names, expanded_structs,
                )

    exceptions = load_exceptions(exceptions_file)

    rows = []
    unknown = []
    excepted = []
    for name in sorted(keys):
        display = qualified_names.get(name, name)
        if name in builtin_keys:
            source = "内置档"
        elif name in manifest:
            source = "生成物"
        elif name in traits:
            source = "手写声明"
        elif name in scalar_aliases:
            source = "内置档"
        elif name in SCALARS or name in enum_names or display in KNOWN_THIRD_PARTY_ENUMS or re.match(r"^[A-Z][A-Z0-9_]+$", name):
            source = "内置档"
        elif name.endswith("Flags") or name.endswith("FlagBits"):
            # Vulkan-Hpp 的 flag 类型由 `VulkanIncludes.h` 里的 `custom_hash_trait<vk::Flags<BitType>>` 泛化特化覆盖。
            source = "内置档"
        elif name in SMART_POINTERS or name in THIRD_PARTY_HANDLES:
            source = "内置档"
        elif name in exceptions or display in exceptions:
            source = "例外"
            excepted.append(name)
        else:
            source = "无"
            unknown.append(display)
        rows.append((display, source, len(keys[name])))
    return (1 if unknown else 0), rows, unknown, excepted, keys, exceptions, len(manifest), len(files)


def run_self_test() -> int:
    """用隔离临时仓库验证正例通过且全部新增负控（直接、容器元素、成员哈希、别名/宏与块注释）必非零拒绝。"""
    import tempfile

    with tempfile.TemporaryDirectory(prefix="hash-sources-selftest-") as tmp:
        root = Path(tmp)
        manifest = root / "build.py"
        manifest.write_text('CODEGEN_ANNOTATED = [\n    ("A.h", "KnownType", "Mod"),\n]\n', encoding="utf-8")
        exc_file = root / "exceptions.txt"
        exc_file.write_text("# empty\n", encoding="utf-8")
        inc = root / "VulkanIncludes.h"
        inc.write_text(
            "// 普通类型提及 vk::PushConstantRange 不得被误当声明\n"
            "CA_HASH_BY_BYTES(::vk::PushConstantRange)\n"
            "#define MY_BYTES_HASH(T) CA_HASH_BY_BYTES(T)\n"
            "MY_BYTES_HASH(MacroHashedType)\n",
            encoding="utf-8",
        )
        src = root / "PipelineLayout.h"
        src.write_text(
            "using CustomScalarId = std::uint64_t;\n"
            "using PushConstAlias = vk::PushConstantRange;\n"
            "struct PipelineLayoutCache {\n"
            "    castl::vector<vk::PushConstantRange> pushConstantRanges;\n"
            "    castl::vector<MacroHashedType> macroItems;\n"
            "};\n"
            "namespace cacore::codegen {\n"
            "template<> struct custom_hash_trait<PipelineLayoutCache> {\n"
            "    static void hash(PipelineLayoutCache const& obj, auto& hasher) {\n"
            "        hasher.hash(obj.pushConstantRanges);\n"
            "        hasher.hash(obj.macroItems);\n"
            "    }\n"
            "};\n"
            "}\n"
            "std::unordered_map<std::thread::id, int> a;\n"
            "std::unordered_map<CustomScalarId, int> b;\n"
            "std::unordered_set<VkImage> c;\n"
            "auto h1 = cacore::hash<std::remove_cvref_t<decltype(a)>>{};\n"
            "HashObj<KnownType> d;\n"
            "HashObj<PushConstAlias> e;\n",
            encoding="utf-8",
        )

        # 1. 干净样本必须返回 0
        rc, _, unknown, _, _, _, _, _ = scan_repo(root, manifest, exc_file)
        if rc != 0 or unknown:
            print(f"[self-test] FAIL clean sample: rc={rc} unknown={unknown}")
            return 1

        # 2. 负控 A：直接未知结构体
        src_orig = src.read_text(encoding="utf-8")
        src.write_text(src_orig + "HashObj<MyUnknownStruct> bad;\n", encoding="utf-8")
        rc, _, unknown, _, _, _, _, _ = scan_repo(root, manifest, exc_file)
        if rc != 1 or "MyUnknownStruct" not in unknown:
            print(f"[self-test] FAIL unknown struct negative control: rc={rc} unknown={unknown}")
            return 1
        src.write_text(src_orig, encoding="utf-8")

        # 3. 负控 B：行注释掉 CA_HASH_BY_BYTES(::vk::PushConstantRange) 经 hasher.hash(obj.pushConstantRanges) -> castl::vector<vk::PushConstantRange> 必点名
        inc_orig = inc.read_text(encoding="utf-8")
        inc.write_text(inc_orig.replace("CA_HASH_BY_BYTES(::vk::PushConstantRange)", "// CA_HASH_BY_BYTES(::vk::PushConstantRange)"), encoding="utf-8")
        rc, _, unknown, _, _, _, _, _ = scan_repo(root, manifest, exc_file)
        if rc != 1 or not any("PushConstantRange" in u for u in unknown):
            print(f"[self-test] FAIL line-commented CA_HASH_BY_BYTES negative control: rc={rc} unknown={unknown}")
            return 1

        # 4. 负控 C：块注释 /* CA_HASH_BY_BYTES(::vk::PushConstantRange) */ 同样必须拒绝
        inc.write_text(inc_orig.replace("CA_HASH_BY_BYTES(::vk::PushConstantRange)", "/* CA_HASH_BY_BYTES(::vk::PushConstantRange) */"), encoding="utf-8")
        rc, _, unknown, _, _, _, _, _ = scan_repo(root, manifest, exc_file)
        if rc != 1 or not any("PushConstantRange" in u for u in unknown):
            print(f"[self-test] FAIL block-commented CA_HASH_BY_BYTES negative control: rc={rc} unknown={unknown}")
            return 1
        inc.write_text(inc_orig, encoding="utf-8")

        # 5. 负控 D：using 别名转发到无来源结构体
        src.write_text(src_orig + "using HiddenAlias = UnregisteredAliasTarget;\nHashObj<HiddenAlias> badAlias;\n", encoding="utf-8")
        rc, _, unknown, _, _, _, _, _ = scan_repo(root, manifest, exc_file)
        if rc != 1 or "UnregisteredAliasTarget" not in unknown:
            print(f"[self-test] FAIL alias indirection negative control: rc={rc} unknown={unknown}")
            return 1
        src.write_text(src_orig, encoding="utf-8")

        # 6. 负控 E：CODEGEN_ANNOTATED 结构体成员包含 castl::vector<UnregisteredElem>
        src.write_text(src_orig + "struct KnownType { castl::vector<UnregisteredElem> items; };\n", encoding="utf-8")
        rc, _, unknown, _, _, _, _, _ = scan_repo(root, manifest, exc_file)
        if rc != 1 or "UnregisteredElem" not in unknown:
            print(f"[self-test] FAIL container element negative control: rc={rc} unknown={unknown}")
            return 1

        # 7. 负控 F：变量名含 Hash / .GetHash() 不得绕过模板实参扫描
        src.write_text(
            src_orig + "HashObj<UnhashedVarSuffixA> cachedHash;\n"
            "std::unordered_map<UnhashedVarSuffixB, int> lookupHash;\n",
            encoding="utf-8",
        )
        rc, _, unknown, _, _, _, _, _ = scan_repo(root, manifest, exc_file)
        if rc != 1 or "UnhashedVarSuffixA" not in unknown or "UnhashedVarSuffixB" not in unknown:
            print(f"[self-test] FAIL variable suffix negative control: rc={rc} unknown={unknown}")
            return 1

        # 8. 负控 G：字符串字面量里的 CA_HASH_BY_BYTES(...) 不得被当成真实声明
        src.write_text(
            src_orig + 'const char* doc = "CA_HASH_BY_BYTES(StringLitUnhashed)";\n'
            "HashObj<StringLitUnhashed> strBad;\n",
            encoding="utf-8",
        )
        rc, _, unknown, _, _, _, _, _ = scan_repo(root, manifest, exc_file)
        if rc != 1 or "StringLitUnhashed" not in unknown:
            print(f"[self-test] FAIL string literal trait negative control: rc={rc} unknown={unknown}")
            return 1

        # 9. 负控 H：直接容器键 HashObj<castl::vector<DirectElemUnhashed>> 与多参 hasher.hash(obj.a, obj.b)
        src.write_text(
            src_orig + "HashObj<castl::vector<DirectElemUnhashed>> vecKey;\n"
            "struct MultiArgOwner { KnownType a; MultiArgSecondUnhashed b; };\n"
            "namespace cacore::codegen { template<> struct custom_hash_trait<MultiArgOwner> {\n"
            "  static void hash(MultiArgOwner const& obj, auto& hasher) { hasher.hash(obj.a, obj.b); }\n"
            "}; }\n",
            encoding="utf-8",
        )
        rc, _, unknown, _, _, _, _, _ = scan_repo(root, manifest, exc_file)
        if rc != 1 or "DirectElemUnhashed" not in unknown or "MultiArgSecondUnhashed" not in unknown:
            print(f"[self-test] FAIL direct container / multi-arg negative control: rc={rc} unknown={unknown}")
            return 1

    print("[self-test] PASS (clean=0, unknown_struct=1, line_comment=1, block_comment=1, alias=1, container_elem=1, var_suffix=1, str_lit=1, direct_vec_multi_arg=1)")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="哈希键类型的算法来源盘点")
    parser.add_argument("--list-all", action="store_true", help="把每个键类型与它的来源都列出来")
    parser.add_argument("--self-test", action="store_true", help="运行正反例自测并退出")
    args = parser.parse_args()

    if args.self_test:
        return run_self_test()

    rc, rows, unknown, excepted, keys, exceptions, manifest_count, file_count = scan_repo()
    if rc == 2:
        if not manifest_count:
            print(f"找不到接入清单（{MANIFEST_FILE}）—— 判据自身失效，不当成通过")
        else:
            print("扫不到任何源码文件 —— 判据自身失效，不当成通过")
        return 2

    print(f"扫描 {file_count} 个文件、命中 {len(unknown)} 个来源不明的键类型")
    if args.list_all:
        for name, source, count in rows:
            print(f"  {source:<8} {name:<44} {count} 处")
    elif unknown:
        for name in unknown:
            short = name.split("::")[-1]
            where = ", ".join(sorted(keys.get(short, set()))[:3])
            print(f"  来源不明: {name}（出现在 {where}）")
    if excepted:
        print(f"例外 {len(excepted)} 个（{EXCEPTIONS_FILE.name}，逐条列出）：")
        for name in excepted:
            where = ", ".join(sorted(keys.get(name, set()))[:3])
            print(f"  {name}：{exceptions[name]}（出现在 {where}）")
    print(f"清单 {manifest_count} 个类型；键类型共 {len(rows)} 个")
    return rc


if __name__ == "__main__":
    sys.exit(main())
