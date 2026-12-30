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

## 2. `EditorService` HTTP Route Integration (Thread-Safe, Zero Native Calls on HTTP Thread)
- In `EditorService.cs` `HandleContext` (runs on background HTTP listener thread, BEFORE static `editor-web` serving):
  - Match `string.Equals(request.Url?.AbsolutePath, "/api/thumb", StringComparison.OrdinalIgnoreCase)`.
  - Reject non-`GET`/`HEAD` methods with `405 Method Not Allowed`.
  - Parse `path` directly from `request.Url.Query` using `Uri.UnescapeDataString` (never `request.QueryString`, which corrupts `+` into spaces).
  - Read thread-safe cached roots `(SourceRootCache, AssetRootCache)` populated by main thread (with pure-managed fallback to `CASCADED_EDITOR_PROJECT_ROOT`/`CASCADED_MOUNTED_PROJECT_ROOT` + `/CAResources` & `/CAAssets` if `list-assets` has not run yet) — **strictly zero native `IResourceRegistry` calls on the HTTP thread**!
  - Write response via a dedicated helper that sets `ETag`, `Cache-Control: no-cache`, `Content-Type`, and **omits writing to `OutputStream` on `304 Not Modified` and `HEAD`** (setting `ContentLength64` on `HEAD` to avoid `ProtocolViolationException`).

## 3. `EditorWeb/src/assets.ts` & `EditorWeb/assets.html`
- Helper `isThumbnailPath(path: string): boolean` matching `.png`, `.jpg`, `.jpeg`, `.bmp`, `.tex` (case-insensitive); also add `tex` to `iconSvgFor(entry)` so `.tex` falls back to `SVG_ICONS.image`.
- State `let thumbRevision = 1;` incremented on every `assets-changed` event and manual refresh click.
- Inside `renderFile(entry, fullPath)` (both grid and list modes):
  - Keep existing SVG icon element inside `.tile-icon` (styled `position: relative; overflow: hidden;`).
  - When `isThumbnailPath(entry.path)` is true, create `<img class="tile-thumb" loading="lazy" decoding="async" alt="">` with `img.draggable = false` (`pointer-events: none` in CSS so dragging `.png` cards to Inspector never triggers native browser image drag!).
  - Attach `onload` (adds `has-thumb` to `.tile-icon`, revealing `.tile-thumb` over the hidden fallback SVG) and `onerror` (removes `<img>` cleanly) **before** assigning `img.src = "/api/thumb?path=" + encodeURIComponent(entry.path) + "&v=" + thumbRevision`, and immediately check `if (img.complete && img.naturalWidth > 0)` for synchronous cache hits.
- Preserve every existing `data-path`, `data-kind`, text content, click, double-click, drag, and context-menu behavior untouched.
