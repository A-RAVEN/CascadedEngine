# ED-08 Verification Evidence (`add-asset-browser-image-thumbnails`)

- Date: 2026-12-30
- Scope: Sandboxed read-only `AssetThumbnails.cs` + thread-safe `GET`/`HEAD /api/thumb` in `EditorService.cs` + lazy `img.tile-thumb` with SVG fallback and `assets-changed` cache-busting in `EditorWeb/src/assets.ts` & `EditorWeb/assets.html`.

## Build & Binding Parity
- `python build.py --config RelWithDebInfo` (incl. `EditorWeb` `tsc --noEmit && vite build`): PASS (0 errors, `CA_BIND` fingerprint unchanged: `53 interfaces, 0 issues`)
- `python build.py --config Debug` (incl. `EditorWeb` `tsc --noEmit && vite build`): PASS (0 errors, `CA_BIND` fingerprint unchanged)
- `python Samples/PhysicsSandbox3D/build.py`: PASS (0 errors)

## Unit, Native, Encapsulation & Asset Checks
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj`: PASS (`AssetThumbnailTests`: `.png`/`.jpg`/`.bmp` pass-through, `+` query-param preservation via `TryExtractRawQueryParam`, 256×128 `CATX` `.tex` → exact `128×64` RGBA8 PNG + pixel verification, small 16×16 `.tex` non-upscale, ETag `304` + weak ETag + invalidation on file update, traversal/`/abs`/`C:/`/`.cs`/`.scene`/`obj/`/`.cascaded/`/corrupt `.tex` `422`/empty `422`/missing `404`/oversized `413`/Windows junction `403`, bounded 64-entry LRU eviction & `ClearCache()`)
- `GPUBackendTester.exe --backend vulkan --test TestEditorAssetBrowser --headless 8`: PASS
- `GPUBackendTester.exe --backend vulkan --test TestCefWebPanel --headless 8`: PASS (100% DOM/CDP oracle compatibility preserved)
- `python Tools/check_interface_encapsulation.py` (RelWithDebInfo & Debug): PASS (0 violations)
- `python Tools/check_assets.py` (`.`, `Samples/PhysicsSandbox3D`, `Samples/Mesh3D`): PASS (0 errors)
- `CoreTests.exe` (RelWithDebInfo & Debug): PASS

## Dual-Gate & Live HTTP Verification
- `python Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo`: PASS (10/10, including live HTTP `GET /api/thumb` 200 PNG, `If-None-Match` `304`, `HEAD` `200` with zero body, `GET /api/thumb` `CATX` `.tex` 200 PNG, `../EditorProject.json` 400/403, `Game/GameProject.cs` 415, `POST` 405; read-only SDK 0 writes)
- `python Tools/check_external_project.py --build-dir out/build/x64-debug`: PASS (10/10, same live HTTP `/api/thumb` checks)
- `python Tools/check_project_manager.py` (RelWithDebInfo & Debug quiet): PASS (`235 unique CJK chars covered`)
- `python Tools/check_editor_launcher.py` (RelWithDebInfo & Debug quiet): PASS
- `python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive`: PASS (Vulkan & D3D12 real desktop `SendInput` + GPU readback; `10_unity_asset_browser_maximized.png` visually inspected on both backends — crisp tiles, zero broken images, zero layout regressions)
