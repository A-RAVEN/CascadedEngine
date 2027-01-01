## Context

`docs/backlog.md` 顶部待办区（除外部上游 `WebView2Feedback#20` 外）和文末共残留 5 条独立工具链与测试器历史小账：
1. `Tools/CodeGen/check_hash_sources.py` 的正则只扫直接容器/包装写法，扫不到 `castl::vector<X>` 容器元素、`custom_hash_trait` 内的 `hasher.hash(obj.member)` 成员类型及宏/别名间接层；
2. `D3D12RenderBackend/private/GPUObjects/PipelineStatesObject.{h,cpp}` 是零调用点死代码，却占用了 `Tools/CodeGen/hash_source_exceptions.txt` 唯一的例外条目，并在编译期持续产生 MSVC `C4244` 告警；
3. `.claude/workflows/scripts/` 中有 15 个一次性历史 JS 脚本包含 22 处已归档不存在的 `openspec/changes/...` 悬空固定路径（另 `decompose-codegen-proposals.js` 的两个具体路径均存在，仅含 1 处失效提示 glob）；
4. `Test/GPUBackendTester/Main.cpp` 的 `WriteReadbackPNG` 在非 headless 模式不建 `test_output/` 目录且忽略 `stbi_write_png` 返回值导致静默丢图；
5. `Test/GPUBackendTester/Main.cpp` 的 `--report <path>` 以窄字符 `std::ofstream` 打开路径，遇到中文/UTF-8 路径静默不落盘。

本 change 与 `RENDER-02`（`Packages/Rendering` + `Scripting/Managed/Editor`）文件面 100% 正交，可完全并行落地。

## Goals / Non-Goals

**Goals:**
- 补齐 `check_hash_sources.py` 对容器元素、`hasher.hash(obj.member)` 成员类型与宏/别名间接层的静态扫描，并用真实负控验证（注释掉 `VulkanIncludes.h` 中 `CA_HASH_BY_BYTES(::vk::PushConstantRange)` 时脚本必返回 1 并点名 `vk::PushConstantRange`）；
- 移除零调用点死代码 `PipelineStatesObject.{h,cpp}`（将 `ColorAttachmentsBlendStates` `static_assert` 迁入活路径 `GPUPipelineInstance.cpp`），清空 `hash_source_exceptions.txt`（例外数 = 0），同步 `openspec/specs/pipeline-depth-clamp/spec.md`；
- 清理 `.claude/workflows/scripts/` 中全部 15 个含悬空固定 `openspec/changes/...` 引用的旧脚本，并修正 `decompose-codegen-proposals.js` 提示中的失效 glob，确保剩余脚本引用的每个 `openspec/changes/...` 路径均真实存在；
- 修复 `Test/GPUBackendTester/CMakeLists.txt` 与 `Main.cpp` 的 `WriteReadbackPNG` 目录创建与写盘失败显式报错，以及嵌入 `Editor/CascadedUtf8.manifest` 后的 `--report` UTF-8 宽路径落盘与失败诊断；
- 清账 `docs/backlog.md`，将上述条目归入 `# 已解决记录`。

**Non-Goals:**
- 不处理上游外部阻塞 `WebView2Feedback#20`；
- 不改任何公开引擎接口或 `Tools/CodeGen/interface-ids.lock` / `binding-methods.lock`；
- 不把 `check_hash_sources.py` 改造成依赖 libclang 编译数据库的重量级工具。

## Decisions

### D1. `Tools/CodeGen/check_hash_sources.py` 三类盲区静态扫描扩展
在不引入外部依赖的前提下，按两阶段轻量静态分析扩展 `scan_repo()`：
1. **符号表预采集（Pass 1）**：
   - 收集所有 `struct`/`class` 成员字段声明表 `struct_fields[OwnerName][memberName] = rawFieldType`（剥离 `const`/`volatile`/`mutable` 与行尾注释，记录如 `castl::vector<vk::PushConstantRange>`、`HashObj<Foo>`、`Bar` 等声明类型）；
   - 收集所有 `using Alias = Target;` 与 `typedef Target Alias;` 别名映射 `type_aliases[Alias] = Target`（区分标量别名、值包装别名与普通类型转发别名）；
   - 收集无参/单参 `#define` 宏对哈希包装/特化的间接展开（如 `#define MY_HASH_MAP(...) ...` 或 `#define REGISTER_HASH(T) CA_HASH_BY_BYTES(T)`，以及 `CA_HASH_BY_BYTES(Alias)` 经宏转发的声明）；
   - 收集所有 `custom_hash_trait<Owner>` 块内出现的 `hasher.hash(<expr>)`（或 `h.hash(<expr>)`）调用，解析 `obj.<member>` / `val.<member>` / `v.<member>` 的成员名，查表 `struct_fields[Owner][member]` 得到真实成员类型！
2. **可达哈希键闭包展开（Pass 2）**：
   - 从初始种子集合（直接命中的 `SOURCE_PATTERNS` + `CODEGEN_ANNOTATED` 类型 + `custom_hash_trait<Owner>` 所哈希的成员类型）做不动点 BFS 展开：
     - 若类型是容器写法（`castl::vector<X>`、`std::vector<X>`、`castl::array<X, N>`、`std::array<X, N>`、`castl::small_vector<X, N>`、`castl::deque<X>`、`std::span<X>`），解包出元素类型 `X` 加入待检集合（保留完整限定名如 `vk::PushConstantRange` 以便清晰点名！）；
     - 若类型是普通 `using`/`typedef` 转发别名 `Alias` 且未直接自带来源，沿 `type_aliases`（带防环 visited 集）展开到目标类型 `Target` 检查来源；
     - 若类型本身属于 `CODEGEN_ANNOTATED`（其生成特化会对每个成员调用 `hasher.hash`），同步展开其结构体成员声明里的容器元素与嵌套非标量成员类型！
   - 显式过滤：忽略指针类型、模板形参、标量/枚举、`STD_BUILTIN_KEYS`、`SMART_POINTERS`、`THIRD_PARTY_HANDLES`、带自定义 Hasher 的容器、及 `Includes.h` 中**非注释**的 `CA_HASH_BY_BYTES(...)` / `custom_hash_trait<...>` 声明。
   - **重要修正**：检查 `includes_header_text()` 匹配逻辑——旧逻辑用裸 `re.search(rf"\b{name}\b", includes)` 可能把 `*Includes.h` 里的普通类型提及（非 `CA_HASH_BY_BYTES` / `custom_hash_trait` 声明）误判为「内置档」！收紧为只认 `*Includes.h` 里的真实 `CA_HASH_BY_BYTES(...)` / `custom_hash_trait<...>` 声明或 `vk::Flags` 泛化特化，确保注释掉 `CA_HASH_BY_BYTES(::vk::PushConstantRange)` 时绝不会被别处提及 `PushConstantRange` 蒙混过关！
3. **自测与实测负控**：
   - 扩充 `--self-test` 覆盖：① `castl::vector<MyElem>` 元素无来源必报红；② `custom_hash_trait<Owner>` 内 `hasher.hash(obj.items)` 经成员声明追查到 `vk::PushConstantRange` 且注释 `CA_HASH_BY_BYTES` 后必报红点名 `vk::PushConstantRange`；③ `using MyAlias = UnregisteredType;` 别名转发必报红；④ 合法来源全绿返回 0。

### D2. 删除零调用点死代码 `PipelineStatesObject.{h,cpp}` 与清空例外清单
- 已通过全仓 `git grep` 确认 `PipelineStates`、`PipelineStateDesc`、`PipelineStatesDic` 在 `D3D12RenderBackend` 及全部测试中均**零调用点**（`D3D12RenderBackend/CMakeLists.txt` 使用 `file(GLOB_RECURSE ... CONFIGURE_DEPENDS)`，删除两个文件即可自动退出编译）。
- 为保证 `PipelineStatesObject.cpp` 顶部的编译期哈希特化护栏零削弱：
  - `CPipelineStateObject` 与 `RasterizerStates` 的 `static_assert` 已存在于活路径 `D3D12RenderBackend/private/GPUGraph/GPUPipelineInstance.cpp:17-20`；
  - 将 `ColorAttachmentsBlendStates` 的 `static_assert` 迁入 `GPUPipelineInstance.cpp` 并保留所有 `.codegen.h` 包含。
- 删除 `Tools/CodeGen/hash_source_exceptions.txt` 中的 `PipelineStateDesc` 条目（保留注释头说明，例外数 = 0）。
- 通过 `specs/pipeline-depth-clamp/spec.md` delta spec 更新主规范，将 `GPUPipelineInstance` 明确为 D3D12 唯一活管线构建路径。

### D3. 清理 `.claude/workflows/scripts/` 悬空历史脚本
- 实测 `.claude/workflows/scripts/` 共 24 个旧脚本，其中与 `docs/backlog.md` 一致的 **15 个**脚本包含 22 处指向已归档不存在的 `openspec/changes/<name>/...` 固定路径，且均无任何活脚本/测试/文档引用；第 16 个 `decompose-codegen-proposals.js` 引用的 2 个具体归档路径均存在，仅在提示文字中含 1 处失效 glob `openspec/changes/archive/0000-*/tasks.md`。
- 删除上述 15 个过期一次性脚本，保留其余 9 个干净脚本（含被 `docs/notes/001-csharp-scripting-framework.md:196` 提及的 `design-csharp-scripting-framework.js` 与修正/移除失效 glob 提示后的 `decompose-codegen-proposals.js`），确保全目录所有 `openspec/changes/...` 路径 100% 通过 `Test-Path`（0 悬空）。

### D4. `Test/GPUBackendTester` 写图与 UTF-8 `--report` 加固
- **`WriteReadbackPNG`**：
  - 既有 `createDirectoryIfNeeded(const char*)` 定义在 `Main.cpp:2461`（位于 `WriteReadbackPNG` 之后）且返回 `void`；改为在 `WriteReadbackPNG` 之前定义（或直接在 `WriteReadbackPNG` 内使用 `std::filesystem::create_directories("test_output", ec)` 并检查 `std::filesystem::is_directory("test_output")`），目录已存在视为成功，创建失败时立即向 `std::cerr` 报错并返回 `false`；
  - 接收 `int wrote = stbi_write_png(pngPath.c_str(), w, h, 4, px.data(), w * 4);`，当 `wrote == 0` 时向 `std::cerr` 输出 `[capture] <baseName>: stbi_write_png failed for <pngPath>` 并返回 `false`（不再静默递增 `ctx.captureWrites` 或宣称 `wrote ...`）；
  - 同步更新非 headless `--capture` 提示文案（去掉“依赖 test_output 目录已存在”的旧前提）。
- **`--report <path>` UTF-8 命令行入口与宽路径支持**：
  - 在 `Test/GPUBackendTester/CMakeLists.txt` 参照 `Player/CMakeLists.txt:10` 嵌入仓库既有 `Editor/CascadedUtf8.manifest`，确保 Windows 非 UTF-8 区域设置下 `main(int argc, char* argv[])` 收到的 `argv` 活动代码页即为 UTF-8；
  - 添加小工具 `Utf8ToPath(std::string_view utf8)`（Windows 下用 `MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ...)` 构造 `std::filesystem::path(wstring)`，无效 UTF-8 回退明确报错）；
  - 若 `reportFsPath.has_parent_path()`，自动调用 `std::filesystem::create_directories(parent, ec)`；
  - 用 `std::ofstream jsonFile(reportFsPath, std::ios::out | std::ios::trunc)` 打开，若 `!jsonFile.is_open()` 或最终 `!jsonFile.good()`，向 `std::cerr` 输出明确错误并使进程返回非零退出码（消除中文路径静默丢报告）。

## Risks / Trade-offs

- **风险 1：`check_hash_sources.py` 扩展扫描后命中之前未发现的真实源码缺口或误报** → 缓解：先在当前干净仓上跑 `--list-all` 逐条核查每个新发现项，若是真正的通用标准库/指针写法按通用规则补齐，若是真实缺来源类型补齐声明或报错，绝不把真问题塞进 `hash_source_exceptions.txt`！
- **风险 2：删除 `PipelineStatesObject.{h,cpp}` 后 `CMake` 缓存保留旧 `.obj` 列表** → 缓解：因 `CMakeLists.txt` 已使用 `GLOB_RECURSE ... CONFIGURE_DEPENDS`，`python build.py` 会自动重配 CMake；同时在 `RelWithDebInfo` 与 `Debug` 双配置实跑构建验证 0 编译/链接错误且 `C4244` 告警消失。

## Verification Plan

1. **哈希扫描器自检与真实负控**：
   - `python -B Tools/CodeGen/check_hash_sources.py --self-test` → 退出码 0；
   - `python -B Tools/CodeGen/check_hash_sources.py` → 命中 0 个来源不明、例外 0 个、退出码 0；
   - 真实负控实验（临时注释 `VulkanRenderBackendNew/private/Utils/VulkanIncludes.h` 中 `CA_HASH_BY_BYTES(::vk::PushConstantRange)` → 运行 `check_hash_sources.py` 确认非零退出并点名 `vk::PushConstantRange` → 恢复文件并复测归 0）。
2. **双配置构建与封装检查**：
   - `python build.py --config Debug` 与 `--config RelWithDebInfo` 均 `BUILD SUCCESSFUL`（验证删除 `PipelineStatesObject.{h,cpp}` 与 `GPUPipelineInstance.cpp` 新增 `static_assert` 编译通过）；
   - `python -B Tools/check_interface_encapsulation.py` 双配置 0 违例。
3. **悬空脚本核验**：
   - 扫描 `.claude/workflows/scripts/` 内全部 `openspec/changes/...` 路径逐一 `Test-Path`，断言 `missing == 0`。
4. **`GPUBackendTester` 写图与中文路径 `--report` 实测**：
   - 在不含既有 `test_output/` 的干净临时工作目录运行 `GPUBackendTester.exe --backend vulkan --test TestReadback --capture 0`（无 `--headless`，不破坏仓库已有 `test_output/` 产物）→ 确认自动创建 `test_output/` 且 PNG 真实写出，并构造只读/非法路径负控确认 `stbi_write_png` 失败时 stderr 显式报错且返回失败；
   - 运行 `GPUBackendTester.exe --backend vulkan --test TestReadback --headless 2 --report <temp>/中文报告目录/结果.json` → 确认 UTF-8 中文路径 JSON 真实落盘且合法可解析，以及不可写路径时 stderr 报错并返回非零；
   - Vulkan & D3D12 双后端 `quiet` 套件回归全绿。
