# Verification Evidence: `harden-build-and-codegen-hygiene` (B4)

Date: 2026-12-27

## 1. Red Baselines

1. `python -B Tools/CodeGen/check_hash_sources.py` before edits:
   - `exit 1`: reported 4 false positives (`MarkerId`, `VkImage`, `id` from `std::thread::id`, `remove_cvref_t` from `std::remove_cvref_t`).
2. Orphan binding file in `out/build/x64-relWithDebugInfo/codegen/bindings/IBindOrphan99.Bindings.cpp`:
   - `python -B Tools/CodeGen/check_bindings.py --product-dir out/build/x64-relWithDebugInfo/codegen/bindings` failed with `exit 1` (`绑定身份错误 .Bindings.cpp: interface mismatch ['IBindOrphan99']`).

## 2. Implementation Summary

- `build.py`:
  - Added `prune_orphan_binding_files(product_dir, expected_rel_paths)` and integrated orphan cleanup/logging into both cache-hit and regeneration paths of `_publish_package()` (only deleting stale `.h/.hpp/.cpp/.cs` files inside `codegen/bindings/`, preserving `.bindings.stamp.json` and active products).
  - Pre-seeded missing placeholders for all `CODEGEN_ANNOTATED` rows before parallel `codegen()` execution and added a deterministic single serial retry pass for exit-6 sibling `.codegen.h` intra-batch dependency failures.
- `Tools/CodeGen/check_hash_sources.py`:
  - Retained full qualified prefixes before stripping to classify `STD_BUILTIN_KEYS` (`std::thread::id`, etc.) and skip `STD_TYPE_TRAIT_META` (`std::remove_cvref_t`, etc.).
  - Added general scalar `using` alias detection (`_is_scalar_alias_rhs`) and explicit Vulkan C handle allowlist in `THIRD_PARTY_HANDLES` (strictly excluding `vk::*` C++ structs).
  - Refactored `scan_repo(...)` and added `--self-test` verifying clean repo (`0`), unknown custom struct (`1`), and commented-out `CA_HASH_BY_BYTES(::vk::PushConstantRange)` (`1`).

## 3. Verification Results

- `python -B Tools/CodeGen/check_hash_sources.py`: `exit 0` (`扫描 463 个文件、命中 0 个来源不明的键类型`; `PipelineStateDesc` exception explicitly listed).
- `python -B Tools/CodeGen/check_hash_sources.py --self-test`: `exit 0` (`[self-test] PASS (clean=0, unknown_struct=1, commented_hash_by_bytes=1)`).
- Isolated `build.prune_orphan_binding_files` unit check: `PRUNE_UNIT=PASS`.
- End-to-end orphan cleanup (`IBindOrphan99.Bindings.cpp` / `.cs` & `IBindOrphanCacheHit.Bindings.cpp`): all orphans deleted & logged (`[绑定清理]`), `check_bindings.py` passed (`0` mismatches), `BUILD SUCCESSFUL`.
- Cold-start `--codegen-all`: removed `out/build/x64-relWithDebugInfo/codegen/VulkanRenderBackendNew` and ran `python build.py --codegen-all --no-configure --offline-fetch --with-tracy`: `codegen: 重跑 80 条、跳过 0 条`, single-pass `BUILD SUCCESSFUL`.
- `out/build/x64-relWithDebugInfo/bin/CoreTests.exe`: `exit 0`.
- `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`: `PASS: 0 interface encapsulation violations`.
- `.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures`: `BUILD SUCCESSFUL`.
