# Design — ED-08 (`add-asset-browser-image-thumbnails`)

## 1. Thumbnail Generator & Sandbox (`Scripting/Managed/Editor/AssetThumbnails.cs`)

- **Allowed extensions**:
  - Direct image pass-through (`CAResources/` or single root): `.png` (`image/png`), `.jpg`/`.jpeg` (`image/jpeg`), `.bmp` (`image/bmp`), max file size `16 * 1024 * 1024` bytes.
  - Engine binary texture (`CAAssets/` or single root): `.tex` (`CATX` RGBA8) decoded via `Texture2D.Parse(bytes, relPath)` → nearest/box downscale to max dimension `128px` (preserving aspect ratio) → standard RGBA8 PNG encoded with pure C# `System.IO.Compression.ZLibStream` + CRC32 (`image/png`).
- **Security & Path Confinement**:
  1. Reject null/empty/rooted paths, backslashes normalized to `/`, check every segment against `""`, `.`, `..`, invalid chars, and restricted segments (`obj`, `bin`, `.cascaded`, `CAAssets.shader-manifests`).
  2. Reject unsupported extensions immediately with HTTP `404` / `415` (never read `.cs`, `.scene`, `.json`, `.dll`, etc.!).
  3. Resolve target root via existing split-root ownership (`CAAssets/` for `.tex`, `CAResources/` for `.png`/`.jpg`/`.jpeg`/`.bmp`; fallback to single root when not split) and verify `Path.GetFullPath(candidate)` starts with `fullRoot + Path.DirectorySeparatorChar` and has NO `FileAttributes.ReparsePoint` on the file or any parent directory up to `fullRoot`.
  4. Verify file exists and `FileInfo.Length <= MaxSourceBytes`; corrupt `.tex` returns HTTP `422` cleanly without throwing out of the HTTP listener loop.
- **Caching & ETag**:
  - Compute weak ETag from `$"\"{relHash}-{ticks:x}-{len:x}\""`.
  - If request `If-None-Match` matches ETag → return `304 Not Modified` with zero body.
  - Bounded in-memory LRU cache (max `64` entries, skip caching entries `> 256 KiB`) keyed by `(fullPath, ticks, len)` so repeated renders and scrolling hit memory in microseconds; `ClearCache()` called on `EditorService.Shutdown()`.

## 2. `EditorService` HTTP Route Integration
- In `EditorService.cs` HTTP request dispatcher (before static `editor-web` file serving):
  - Match `string.Equals(request.Url?.AbsolutePath, "/api/thumb", StringComparison.OrdinalIgnoreCase)`.
  - Parse `path` query parameter (URL-decoded).
  - Resolve `(assetRoot, sourceRoot, splitRoots)` from active project roots; invoke `AssetThumbnails.TryServe(sourceRoot, assetRoot, splitRoots, relPath, ifNoneMatch)` → write status (`200` / `304` / `400` / `403` / `404` / `415` / `422`), `Content-Type`, `ETag`, `Cache-Control: no-cache`, and bytes.

## 3. `EditorWeb/src/assets.ts` & `EditorWeb/src/styles.css`
- Helper `isThumbnailPath(path: string): boolean` matching `.png`, `.jpg`, `.jpeg`, `.bmp`, `.tex` (case-insensitive).
- State `let thumbRevision = 1;` incremented on every `assets-changed` event and manual refresh click.
- Inside `createFileCard(entry)` (both grid and list modes):
  - Keep existing SVG icon element inside `.tile-icon`.
  - When `isThumbnailPath(entry.path)` is true, append `<img class="tile-thumb" loading="lazy" decoding="async" alt="" src="/api/thumb?path=${encodeURIComponent(entry.path)}&v=${thumbRevision}">`:
    - On `load`: add class `has-thumb` to `.tile-icon` (CSS hides the fallback SVG and displays the crisp `object-fit: contain` thumbnail with checkerboard dark backdrop for transparent PNGs).
    - On `error`: remove the `<img>` cleanly so the fallback SVG remains visible with zero broken-image glyphs.
- Preserve every existing `data-path`, `data-kind`, text content, click, double-click, drag, and context-menu behavior untouched.
