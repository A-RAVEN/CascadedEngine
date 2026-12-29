#include "RuntimeUiNativeApi.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/DataModelHandle.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/SystemInterface.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cascaded::runtimeui {

namespace {

constexpr size_t kMaxDiagnostics = 128;
constexpr size_t kMaxPendingEvents = 256;
constexpr size_t kMaxFileBytes = 64ULL * 1024ULL * 1024ULL;
constexpr int kMaxTextureDim = 8192;

size_t ClampUtf8Prefix(const std::string& src, size_t maxBytes) {
    if (src.size() <= maxBytes) return src.size();
    size_t n = maxBytes;
    // Back off continuation bytes (10xxxxxx) so we never split a multi-byte UTF-8 codepoint.
    while (n > 0 && (static_cast<uint8_t>(src[n]) & 0xC0u) == 0x80u) {
        --n;
    }
    return n;
}

void CopyStr(char* dst, int32_t cap, const std::string& src) {
    if (!dst || cap <= 0) return;
    size_t n = ClampUtf8Prefix(src, static_cast<size_t>(cap - 1));
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

template <size_t N>
void CopyFixed(char (&dst)[N], const std::string& src) {
    size_t n = ClampUtf8Prefix(src, N - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

std::string PathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path NormalizeRootPath(const char* rawRoot) {
    if (!rawRoot || !rawRoot[0]) return {};
    std::string s(rawRoot);
    // Strip trailing slashes unless this is a bare drive root like "C:/" or "/".
    while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) {
        if (s.size() == 3 && s[1] == ':') break;
        s.pop_back();
    }
    std::error_code ec;
    std::filesystem::path canon = std::filesystem::weakly_canonical(std::filesystem::u8path(s), ec);
    return ec ? std::filesystem::u8path(s).lexically_normal() : canon;
}

bool IsPathInsideRoot(const std::filesystem::path& rootCanon, const std::filesystem::path& candidateCanon) {
    if (rootCanon.empty()) return false;
    auto rIt = rootCanon.begin();
    auto cIt = candidateCanon.begin();
    while (rIt != rootCanon.end()) {
        if (rIt->empty()) { ++rIt; continue; }
        while (cIt != candidateCanon.end() && cIt->empty()) ++cIt;
        if (cIt == candidateCanon.end()) return false;
#if defined(_WIN32)
        std::string a = PathToUtf8(*rIt);
        std::string b = PathToUtf8(*cIt);
        std::transform(a.begin(), a.end(), a.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        std::transform(b.begin(), b.end(), b.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (a != b) return false;
#else
        if (*rIt != *cIt) return false;
#endif
        ++rIt;
        ++cIt;
    }
    return true;
}

bool ResolveSafePath(
    const std::filesystem::path& contentRootCanon,
    const std::string& requestedPath,
    const std::filesystem::path& temporaryAllowedExternal,
    std::filesystem::path& outResolved,
    std::string& outErr) {
    if (requestedPath.empty() || requestedPath.find('\0') != std::string::npos) {
        outErr = "Empty or malformed UI resource path";
        return false;
    }
    std::filesystem::path req = std::filesystem::u8path(requestedPath);

    // Check explicit one-shot allowed external font path first.
    if (!temporaryAllowedExternal.empty()) {
        std::error_code ec;
        std::filesystem::path cand = std::filesystem::weakly_canonical(req, ec);
        if (!ec && cand == temporaryAllowedExternal) {
            outResolved = cand;
            return true;
        }
    }

    if (contentRootCanon.empty()) {
        outErr = "Content root is not configured for UI resource access: " + requestedPath;
        return false;
    }

    // Reject absolute or rooted paths unless they explicitly reside inside contentRootCanon.
    std::filesystem::path joined = req.is_absolute() ? req : (contentRootCanon / req);
    std::error_code ec;
    std::filesystem::path canon = std::filesystem::weakly_canonical(joined, ec);
    if (ec || !IsPathInsideRoot(contentRootCanon, canon)) {
        outErr = "Blocked UI path traversal outside content root: " + requestedPath;
        return false;
    }
    outResolved = canon;
    return true;
}

struct GeometryRecord {
    uint32_t id = 0;
    std::vector<ca_ui_vertex_t> vertices;
    std::vector<uint32_t> indices;
    bool needsUpload = true;
};

struct TextureRecord {
    uint32_t id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba8Premul;
    bool needsUpload = true;
};

struct DataVarSlot {
    std::string name;
    ca_ui_var_type_t type = CA_UI_VAR_FLOAT;
    float fVal = 0.0f;
    int32_t iVal = 0;
    bool bVal = false;
    std::string sVal;
};

struct DataModelRecord {
    std::string name;
    Rml::DataModelConstructor constructor;
    Rml::DataModelHandle handle;
    bool sealed = false;
    std::deque<DataVarSlot> vars;
    std::unordered_map<std::string, DataVarSlot*> byName;
};

struct DocRecord {
    uint32_t id = 0;
    std::string relPath; // empty if loaded from memory
    Rml::ElementDocument* doc = nullptr;
};

} // namespace

} // namespace cascaded::runtimeui

struct ca_ui_context {
    std::string name;
    std::filesystem::path contentRootCanon;
    std::filesystem::path tempAllowedExternal;
    int32_t viewportWidth = 1;
    int32_t viewportHeight = 1;
    float dpRatio = 1.0f;
    double elapsedSeconds = 0.0;

    Rml::Context* rmlContext = nullptr;

    uint32_t nextDocId = 1;
    std::unordered_map<uint32_t, cascaded::runtimeui::DocRecord> docs;

    // Retained GPU resource mirror owned by this context (textures are shared globally across RmlUi contexts).
    uint32_t nextGeomId = 1;
    std::unordered_map<uint32_t, std::unique_ptr<cascaded::runtimeui::GeometryRecord>> geometries;
    std::unordered_set<uint32_t> uploadedTextures;
    std::vector<uint32_t> frameNewTextures;
    std::vector<uint32_t> pendingGeomReleases;
    std::vector<uint32_t> pendingTexReleases;

    // Per-frame render state & exported command/upload slices
    bool scissorEnabled = false;
    int32_t scissorX = 0, scissorY = 0, scissorW = 0, scissorH = 0;
    bool hasTransform = false;
    float transformMat[16]{};

    std::vector<ca_ui_draw_cmd_t> frameDrawCmds;
    std::vector<ca_ui_geom_upload_t> frameGeomUploads;
    std::vector<uint32_t> frameGeomReleases;
    std::vector<ca_ui_tex_upload_t> frameTexUploads;
    std::vector<uint32_t> frameTexReleases;

    // MVVM data models & non-reentrant polled event queue
    std::unordered_map<std::string, std::unique_ptr<cascaded::runtimeui::DataModelRecord>> models;
    std::deque<ca_ui_event_t> eventQueue;

    // Diagnostics captured from Rml::SystemInterface::LogMessage & FileInterface
    std::deque<std::string> diagnostics;
    uint32_t totalDiagnostics = 0;
    uint32_t lastGeomUploadCount = 0;
    uint32_t lastTexUploadCount = 0;

    void PushDiagnostic(const std::string& msg) {
        ++totalDiagnostics;
        if (diagnostics.size() >= cascaded::runtimeui::kMaxDiagnostics) {
            diagnostics.pop_front();
        }
        diagnostics.push_back(msg);
    }

    void PushEvent(const ca_ui_event_t& ev) {
        if (eventQueue.size() >= cascaded::runtimeui::kMaxPendingEvents) {
            eventQueue.pop_front();
        }
        eventQueue.push_back(ev);
    }
};

namespace cascaded::runtimeui {

namespace {

std::mutex g_RmlMutex;
uint32_t g_RmlRefCount = 0;
thread_local ca_ui_context* g_ActiveCtx = nullptr;

struct ScopedActiveContext {
    ca_ui_context* prev = nullptr;
    explicit ScopedActiveContext(ca_ui_context* ctx) noexcept : prev(g_ActiveCtx) { g_ActiveCtx = ctx; }
    ~ScopedActiveContext() noexcept { g_ActiveCtx = prev; }
};

class CascadedRmlSystemInterface final : public Rml::SystemInterface {
public:
    double GetElapsedTime() override {
        return g_ActiveCtx ? g_ActiveCtx->elapsedSeconds : 0.0;
    }

    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override {
        if (g_ActiveCtx) {
            const char* level = "INFO";
            switch (type) {
                case Rml::Log::LT_ALWAYS: level = "ALWAYS"; break;
                case Rml::Log::LT_ERROR: level = "ERROR"; break;
                case Rml::Log::LT_ASSERT: level = "ASSERT"; break;
                case Rml::Log::LT_WARNING: level = "WARN"; break;
                case Rml::Log::LT_INFO: level = "INFO"; break;
                case Rml::Log::LT_DEBUG: level = "DEBUG"; break;
                default: break;
            }
            if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT || type == Rml::Log::LT_WARNING) {
                g_ActiveCtx->PushDiagnostic(std::string("[RmlUi ") + level + "] " + message);
            }
        }
        return true;
    }
};

struct OpenFileHandle {
    std::vector<uint8_t> bytes;
    size_t offset = 0;
};

class CascadedRmlFileInterface final : public Rml::FileInterface {
public:
    Rml::FileHandle Open(const Rml::String& path) override {
        if (!g_ActiveCtx) return 0;
        std::filesystem::path resolved;
        std::string err;
        if (!ResolveSafePath(g_ActiveCtx->contentRootCanon, path, g_ActiveCtx->tempAllowedExternal, resolved, err)) {
            g_ActiveCtx->PushDiagnostic("[FileInterface] " + err);
            return 0;
        }
        std::ifstream ifs(resolved, std::ios::binary | std::ios::ate);
        if (!ifs) {
            g_ActiveCtx->PushDiagnostic("[FileInterface] Failed opening UI resource: " + path);
            return 0;
        }
        auto sz = ifs.tellg();
        if (sz < 0 || static_cast<uint64_t>(sz) > kMaxFileBytes) {
            g_ActiveCtx->PushDiagnostic("[FileInterface] UI resource size invalid or exceeds limit: " + path);
            return 0;
        }
        auto handle = std::make_unique<OpenFileHandle>();
        handle->bytes.resize(static_cast<size_t>(sz));
        if (sz > 0) {
            ifs.seekg(0, std::ios::beg);
            if (!ifs.read(reinterpret_cast<char*>(handle->bytes.data()), sz)) {
                g_ActiveCtx->PushDiagnostic("[FileInterface] Failed reading UI resource: " + path);
                return 0;
            }
        }
        return reinterpret_cast<Rml::FileHandle>(handle.release());
    }

    void Close(Rml::FileHandle file) override {
        if (!file) return;
        delete reinterpret_cast<OpenFileHandle*>(file);
    }

    size_t Read(void* buffer, size_t size, Rml::FileHandle file) override {
        if (!file || !buffer || size == 0) return 0;
        auto* h = reinterpret_cast<OpenFileHandle*>(file);
        if (h->offset >= h->bytes.size()) return 0;
        size_t avail = h->bytes.size() - h->offset;
        size_t count = std::min(size, avail);
        std::memcpy(buffer, h->bytes.data() + h->offset, count);
        h->offset += count;
        return count;
    }

    bool Seek(Rml::FileHandle file, long offset, int origin) override {
        if (!file) return false;
        auto* h = reinterpret_cast<OpenFileHandle*>(file);
        int64_t base = 0;
        if (origin == SEEK_CUR) base = static_cast<int64_t>(h->offset);
        else if (origin == SEEK_END) base = static_cast<int64_t>(h->bytes.size());
        else if (origin != SEEK_SET) return false;
        int64_t target = base + static_cast<int64_t>(offset);
        if (target < 0 || target > static_cast<int64_t>(h->bytes.size())) return false;
        h->offset = static_cast<size_t>(target);
        return true;
    }

    size_t Tell(Rml::FileHandle file) override {
        if (!file) return 0;
        return reinterpret_cast<OpenFileHandle*>(file)->offset;
    }

    size_t Length(Rml::FileHandle file) override {
        if (!file) return 0;
        return reinterpret_cast<OpenFileHandle*>(file)->bytes.size();
    }
};

// Global texture store (shared across all Rml::Context instances because RmlUi's FontEngine & TextureDatabase are global)
// + live context registry for propagating ReleaseTexture cleanly.
uint64_t g_NextGlobalGeomHandle = 1;
uint32_t g_NextGlobalTexId = 1;

struct EncodedHandle {
    ca_ui_context* owner = nullptr;
    uint32_t localId = 0;
};
std::unordered_map<uint64_t, EncodedHandle> g_GeomHandles;
std::unordered_map<uint32_t, std::unique_ptr<TextureRecord>> g_GlobalTextures;
std::vector<ca_ui_context*> g_LiveContexts;

class CascadedRmlRenderInterface final : public Rml::RenderInterface {
public:
    Rml::CompiledGeometryHandle CompileGeometry(
        Rml::Span<const Rml::Vertex> vertices,
        Rml::Span<const int> indices) override {
        ca_ui_context* ctx = g_ActiveCtx;
        if (!ctx || vertices.empty() || indices.empty()) return 0;

        auto rec = std::make_unique<GeometryRecord>();
        rec->id = ctx->nextGeomId++;
        rec->vertices.resize(vertices.size());
        for (size_t i = 0; i < vertices.size(); ++i) {
            const auto& v = vertices[i];
            rec->vertices[i] = ca_ui_vertex_t{
                v.position.x, v.position.y,
                static_cast<float>(v.colour.red) / 255.0f,
                static_cast<float>(v.colour.green) / 255.0f,
                static_cast<float>(v.colour.blue) / 255.0f,
                static_cast<float>(v.colour.alpha) / 255.0f,
                v.tex_coord.x, v.tex_coord.y
            };
        }
        rec->indices.resize(indices.size());
        for (size_t i = 0; i < indices.size(); ++i) {
            rec->indices[i] = static_cast<uint32_t>(std::max(0, indices[i]));
        }
        rec->needsUpload = true;

        uint32_t localId = rec->id;
        ctx->geometries.emplace(localId, std::move(rec));

        uint64_t h = g_NextGlobalGeomHandle++;
        g_GeomHandles[h] = EncodedHandle{ctx, localId};
        return static_cast<Rml::CompiledGeometryHandle>(h);
    }

    void RenderGeometry(
        Rml::CompiledGeometryHandle geometry,
        Rml::Vector2f translation,
        Rml::TextureHandle texture) override {
        ca_ui_context* ctx = g_ActiveCtx;
        if (!ctx || geometry == 0) return;

        auto gIt = g_GeomHandles.find(static_cast<uint64_t>(geometry));
        if (gIt == g_GeomHandles.end() || gIt->second.owner != ctx) return;
        uint32_t localGeomId = gIt->second.localId;

        uint32_t texId = 0;
        if (texture != 0) {
            uint32_t candidateId = static_cast<uint32_t>(texture);
            if (g_GlobalTextures.find(candidateId) != g_GlobalTextures.end()) {
                texId = candidateId;
                if (ctx->uploadedTextures.find(texId) == ctx->uploadedTextures.end()) {
                    ctx->uploadedTextures.insert(texId);
                    ctx->frameNewTextures.push_back(texId);
                }
            }
        }

        // Strict scissor clamping to [0, viewportWidth] x [0, viewportHeight]; skip zero-area draws.
        int32_t sx = 0, sy = 0, sw = ctx->viewportWidth, sh = ctx->viewportHeight;
        if (ctx->scissorEnabled) {
            int32_t x0 = std::clamp(ctx->scissorX, 0, ctx->viewportWidth);
            int32_t y0 = std::clamp(ctx->scissorY, 0, ctx->viewportHeight);
            int32_t x1 = std::clamp(ctx->scissorX + ctx->scissorW, 0, ctx->viewportWidth);
            int32_t y1 = std::clamp(ctx->scissorY + ctx->scissorH, 0, ctx->viewportHeight);
            sx = x0;
            sy = y0;
            sw = x1 - x0;
            sh = y1 - y0;
        }
        if (sw <= 0 || sh <= 0) return;

        ca_ui_draw_cmd_t cmd{};
        cmd.geometry_id = localGeomId;
        cmd.texture_id = texId;
        cmd.translate_x = translation.x;
        cmd.translate_y = translation.y;
        cmd.has_transform = ctx->hasTransform ? 1 : 0;
        if (ctx->hasTransform) {
            std::memcpy(cmd.transform, ctx->transformMat, sizeof(cmd.transform));
        }
        cmd.scissor_enabled = ctx->scissorEnabled ? 1 : 0;
        cmd.scissor_x = sx;
        cmd.scissor_y = sy;
        cmd.scissor_w = sw;
        cmd.scissor_h = sh;
        ctx->frameDrawCmds.push_back(cmd);
    }

    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override {
        if (geometry == 0) return;
        auto it = g_GeomHandles.find(static_cast<uint64_t>(geometry));
        if (it == g_GeomHandles.end()) return;
        ca_ui_context* owner = it->second.owner;
        uint32_t localId = it->second.localId;
        g_GeomHandles.erase(it);
        if (owner) {
            owner->geometries.erase(localId);
            owner->pendingGeomReleases.push_back(localId);
        }
    }

    Rml::TextureHandle LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source) override {
        ca_ui_context* ctx = g_ActiveCtx;
        if (!ctx) return 0;

        std::filesystem::path resolved;
        std::string err;
        if (!ResolveSafePath(ctx->contentRootCanon, source, {}, resolved, err)) {
            ctx->PushDiagnostic("[RenderInterface] " + err);
            return 0;
        }

        std::ifstream ifs(resolved, std::ios::binary | std::ios::ate);
        if (!ifs) {
            ctx->PushDiagnostic("[RenderInterface] Cannot open UI texture: " + source);
            return 0;
        }
        auto sz = ifs.tellg();
        if (sz <= 0 || static_cast<uint64_t>(sz) > kMaxFileBytes) {
            ctx->PushDiagnostic("[RenderInterface] UI texture empty or too large: " + source);
            return 0;
        }
        std::vector<uint8_t> raw(static_cast<size_t>(sz));
        ifs.seekg(0, std::ios::beg);
        if (!ifs.read(reinterpret_cast<char*>(raw.data()), sz)) return 0;

        int infoW = 0, infoH = 0, infoComp = 0;
        if (!stbi_info_from_memory(raw.data(), static_cast<int>(raw.size()), &infoW, &infoH, &infoComp) ||
            infoW <= 0 || infoH <= 0 || infoW > kMaxTextureDim || infoH > kMaxTextureDim ||
            static_cast<uint64_t>(infoW) * static_cast<uint64_t>(infoH) * 4ULL > kMaxFileBytes) {
            ctx->PushDiagnostic("[RenderInterface] UI texture invalid or exceeds dimension limit (max 8192x8192): " + source);
            return 0;
        }

        int w = 0, h = 0, comp = 0;
        stbi_uc* pixels = stbi_load_from_memory(raw.data(), static_cast<int>(raw.size()), &w, &h, &comp, 4);
        if (!pixels || w <= 0 || h <= 0 || w > kMaxTextureDim || h > kMaxTextureDim) {
            if (pixels) stbi_image_free(pixels);
            ctx->PushDiagnostic("[RenderInterface] Failed decoding UI texture: " + source);
            return 0;
        }

        auto rec = std::make_unique<TextureRecord>();
        uint32_t texId = g_NextGlobalTexId++;
        if (texId == 0) texId = g_NextGlobalTexId++;
        rec->id = texId;
        rec->width = static_cast<uint32_t>(w);
        rec->height = static_cast<uint32_t>(h);
        size_t byteCount = static_cast<size_t>(w) * static_cast<size_t>(h) * 4;
        rec->rgba8Premul.resize(byteCount);
        // Premultiply straight-alpha image pixels to match RmlUi 6.x premultiplied pipeline.
        for (size_t i = 0; i < byteCount; i += 4) {
            uint32_t a = pixels[i + 3];
            rec->rgba8Premul[i + 0] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[i + 0]) * a + 127u) / 255u);
            rec->rgba8Premul[i + 1] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[i + 1]) * a + 127u) / 255u);
            rec->rgba8Premul[i + 2] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[i + 2]) * a + 127u) / 255u);
            rec->rgba8Premul[i + 3] = static_cast<uint8_t>(a);
        }
        stbi_image_free(pixels);

        texture_dimensions.x = w;
        texture_dimensions.y = h;
        g_GlobalTextures.emplace(texId, std::move(rec));
        return static_cast<Rml::TextureHandle>(texId);
    }

    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i source_dimensions) override {
        if (source_dimensions.x <= 0 || source_dimensions.y <= 0 ||
            source_dimensions.x > kMaxTextureDim || source_dimensions.y > kMaxTextureDim) return 0;
        uint64_t expected64 = static_cast<uint64_t>(source_dimensions.x) * static_cast<uint64_t>(source_dimensions.y) * 4ULL;
        if (expected64 > kMaxFileBytes || source.size() < expected64) return 0;
        size_t expected = static_cast<size_t>(expected64);

        auto rec = std::make_unique<TextureRecord>();
        uint32_t texId = g_NextGlobalTexId++;
        if (texId == 0) texId = g_NextGlobalTexId++;
        rec->id = texId;
        rec->width = static_cast<uint32_t>(source_dimensions.x);
        rec->height = static_cast<uint32_t>(source_dimensions.y);
        rec->rgba8Premul.assign(source.data(), source.data() + expected);
        g_GlobalTextures.emplace(texId, std::move(rec));
        return static_cast<Rml::TextureHandle>(texId);
    }

    void ReleaseTexture(Rml::TextureHandle texture) override {
        if (texture == 0) return;
        uint32_t texId = static_cast<uint32_t>(texture);
        g_GlobalTextures.erase(texId);
        for (ca_ui_context* liveCtx : g_LiveContexts) {
            if (liveCtx && liveCtx->uploadedTextures.erase(texId) > 0) {
                liveCtx->pendingTexReleases.push_back(texId);
            }
        }
    }

    void EnableScissorRegion(bool enable) override {
        if (g_ActiveCtx) g_ActiveCtx->scissorEnabled = enable;
    }

    void SetScissorRegion(Rml::Rectanglei region) override {
        if (!g_ActiveCtx) return;
        g_ActiveCtx->scissorX = region.Left();
        g_ActiveCtx->scissorY = region.Top();
        g_ActiveCtx->scissorW = region.Width();
        g_ActiveCtx->scissorH = region.Height();
    }

    void SetTransform(const Rml::Matrix4f* transform) override {
        if (!g_ActiveCtx) return;
        if (transform) {
            g_ActiveCtx->hasTransform = true;
            std::memcpy(g_ActiveCtx->transformMat, transform->data(), sizeof(g_ActiveCtx->transformMat));
        } else {
            g_ActiveCtx->hasTransform = false;
        }
    }
};

std::unique_ptr<CascadedRmlSystemInterface> g_SysIface;
std::unique_ptr<CascadedRmlFileInterface> g_FileIface;
std::unique_ptr<CascadedRmlRenderInterface> g_RenderIface;
std::deque<std::vector<Rml::byte>> g_RetainedFontBytes;
bool g_SansAliasLoaded = false;

bool AcquireRmlLocked(std::string& err) {
    if (g_RmlRefCount == 0) {
        g_SysIface = std::make_unique<CascadedRmlSystemInterface>();
        g_FileIface = std::make_unique<CascadedRmlFileInterface>();
        g_RenderIface = std::make_unique<CascadedRmlRenderInterface>();
        Rml::SetSystemInterface(g_SysIface.get());
        Rml::SetFileInterface(g_FileIface.get());
        Rml::SetRenderInterface(g_RenderIface.get());
        if (!Rml::Initialise()) {
            Rml::SetRenderInterface(nullptr);
            Rml::SetFileInterface(nullptr);
            Rml::SetSystemInterface(nullptr);
            g_RenderIface.reset();
            g_FileIface.reset();
            g_SysIface.reset();
            err = "Rml::Initialise() failed";
            return false;
        }
    }
    ++g_RmlRefCount;
    return true;
}

void ReleaseRmlLocked() {
    if (g_RmlRefCount == 0) return;
    --g_RmlRefCount;
    if (g_RmlRefCount == 0) {
        Rml::Shutdown();
        Rml::SetRenderInterface(nullptr);
        Rml::SetFileInterface(nullptr);
        Rml::SetSystemInterface(nullptr);
        g_GeomHandles.clear();
        g_GlobalTextures.clear();
        g_LiveContexts.clear();
        g_RenderIface.reset();
        g_FileIface.reset();
        g_SysIface.reset();
        g_RetainedFontBytes.clear();
        g_SansAliasLoaded = false;
    }
}

Rml::Input::KeyIdentifier MapKey(int32_t key) {
    switch (key) {
        case CA_UI_KEY_ESCAPE: return Rml::Input::KI_ESCAPE;
        case CA_UI_KEY_RETURN: return Rml::Input::KI_RETURN;
        case CA_UI_KEY_TAB: return Rml::Input::KI_TAB;
        case CA_UI_KEY_BACKSPACE: return Rml::Input::KI_BACK;
        case CA_UI_KEY_DELETE: return Rml::Input::KI_DELETE;
        case CA_UI_KEY_LEFT: return Rml::Input::KI_LEFT;
        case CA_UI_KEY_RIGHT: return Rml::Input::KI_RIGHT;
        case CA_UI_KEY_UP: return Rml::Input::KI_UP;
        case CA_UI_KEY_DOWN: return Rml::Input::KI_DOWN;
        case CA_UI_KEY_HOME: return Rml::Input::KI_HOME;
        case CA_UI_KEY_END: return Rml::Input::KI_END;
        case CA_UI_KEY_SPACE: return Rml::Input::KI_SPACE;
        default: return Rml::Input::KI_UNKNOWN;
    }
}

bool IsHoverElementInteractive(Rml::Context* rmlCtx) {
    if (!rmlCtx) return false;
    Rml::Element* hover = rmlCtx->GetHoverElement();
    if (!hover) return false;
    const Rml::String& tag = hover->GetTagName();
    if (tag == "body" || tag == "#root") return false;
    return true;
}

} // namespace

} // namespace cascaded::runtimeui

extern "C" {

CA_UI_API ca_ui_context_t* ca_ui_context_create(
    const char* name_utf8,
    const char* content_root_utf8,
    int32_t width,
    int32_t height,
    float dp_ratio,
    char* err_buf,
    int32_t err_cap) {
    using namespace cascaded::runtimeui;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        std::string initErr;
        if (!AcquireRmlLocked(initErr)) {
            CopyStr(err_buf, err_cap, initErr);
            return nullptr;
        }
        struct RmlRefGuard {
            bool active = true;
            ~RmlRefGuard() { if (active) ReleaseRmlLocked(); }
        } refGuard;

        auto ctx = std::make_unique<ca_ui_context>();
        ctx->name = (name_utf8 && name_utf8[0]) ? name_utf8 : ("ca_ui_" + std::to_string(g_NextGlobalGeomHandle++));
        ctx->contentRootCanon = NormalizeRootPath(content_root_utf8);
        ctx->viewportWidth = std::max(1, width);
        ctx->viewportHeight = std::max(1, height);
        ctx->dpRatio = (std::isfinite(dp_ratio) && dp_ratio >= 0.25f && dp_ratio <= 8.0f) ? dp_ratio : 1.0f;

        ScopedActiveContext guard(ctx.get());
        // Ensure unique context name in RmlUi if caller reuses same name across instances.
        std::string uniqueName = ctx->name;
        for (int suffix = 1; Rml::GetContext(uniqueName) != nullptr; ++suffix) {
            uniqueName = ctx->name + "#" + std::to_string(suffix);
        }
        ctx->name = uniqueName;
        ctx->rmlContext = Rml::CreateContext(ctx->name, Rml::Vector2i(ctx->viewportWidth, ctx->viewportHeight));
        if (!ctx->rmlContext) {
            CopyStr(err_buf, err_cap, "Rml::CreateContext failed");
            return nullptr;
        }
        ctx->rmlContext->SetDensityIndependentPixelRatio(ctx->dpRatio);
        ca_ui_context* raw = ctx.release();
        g_LiveContexts.push_back(raw);
        refGuard.active = false;
        return raw;
    } catch (const std::exception& ex) {
        CopyStr(err_buf, err_cap, std::string("Exception creating UI context: ") + ex.what());
        return nullptr;
    } catch (...) {
        CopyStr(err_buf, err_cap, "Unknown exception creating UI context");
        return nullptr;
    }
}

CA_UI_API void ca_ui_context_destroy(ca_ui_context_t* ctx) {
    using namespace cascaded::runtimeui;
    if (!ctx) return;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        {
            ScopedActiveContext guard(ctx);
            for (auto& [id, rec] : ctx->docs) {
                if (rec.doc) rec.doc->Close();
            }
            ctx->docs.clear();
            if (ctx->rmlContext) {
                ctx->rmlContext->Update();
                Rml::RemoveContext(ctx->name);
                ctx->rmlContext = nullptr;
            }
            // Detach per-context geometry handles; keep shared global textures alive for sibling contexts.
            for (auto it = g_GeomHandles.begin(); it != g_GeomHandles.end(); ) {
                if (it->second.owner == ctx) it = g_GeomHandles.erase(it);
                else ++it;
            }
            g_LiveContexts.erase(std::remove(g_LiveContexts.begin(), g_LiveContexts.end(), ctx), g_LiveContexts.end());
        }
        delete ctx;
        ReleaseRmlLocked();
    } catch (...) {}
}

CA_UI_API void ca_ui_set_viewport(ca_ui_context_t* ctx, int32_t width, int32_t height, float dp_ratio) {
    using namespace cascaded::runtimeui;
    if (!ctx) return;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        int32_t w = std::max(1, width);
        int32_t h = std::max(1, height);
        float dp = (std::isfinite(dp_ratio) && dp_ratio >= 0.25f && dp_ratio <= 8.0f) ? dp_ratio : ctx->dpRatio;
        if (w != ctx->viewportWidth || h != ctx->viewportHeight) {
            ctx->viewportWidth = w;
            ctx->viewportHeight = h;
            if (ctx->rmlContext) ctx->rmlContext->SetDimensions(Rml::Vector2i(w, h));
        }
        if (std::fabs(dp - ctx->dpRatio) > 1e-4f) {
            ctx->dpRatio = dp;
            if (ctx->rmlContext) ctx->rmlContext->SetDensityIndependentPixelRatio(dp);
        }
    } catch (...) {}
}

CA_UI_API int32_t ca_ui_load_font_face(
    ca_ui_context_t* ctx,
    const char* path_utf8,
    int32_t fallback_face,
    int32_t allow_external_path,
    char* err_buf,
    int32_t err_cap) {
    using namespace cascaded::runtimeui;
    if (!ctx || !path_utf8 || !path_utf8[0]) {
        CopyStr(err_buf, err_cap, "Invalid arguments to ca_ui_load_font_face");
        return 1;
    }
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        ctx->tempAllowedExternal.clear();
        std::string loadArg = path_utf8;
        if (allow_external_path != 0) {
            std::filesystem::path p = std::filesystem::u8path(path_utf8);
            std::string ext = PathToUtf8(p.extension());
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext != ".ttf" && ext != ".otf" && ext != ".ttc") {
                CopyStr(err_buf, err_cap, "External font must have .ttf/.otf/.ttc extension");
                return 2;
            }
            std::error_code ec;
            std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
            if (ec || !std::filesystem::is_regular_file(canon, ec)) {
                CopyStr(err_buf, err_cap, std::string("External font file not found: ") + path_utf8);
                return 3;
            }
            ctx->tempAllowedExternal = canon;
            loadArg = PathToUtf8(canon);
        }
        bool ok = Rml::LoadFontFace(loadArg, fallback_face != 0);
        if (ok && fallback_face != 0 && !g_SansAliasLoaded) {
            // Alias first fallback font once to generic "sans-serif" so RCSS can use `font-family: sans-serif;` portably.
            std::filesystem::path resolvedFont;
            std::string resolveErr;
            if (ResolveSafePath(ctx->contentRootCanon, loadArg, ctx->tempAllowedExternal, resolvedFont, resolveErr)) {
                std::ifstream ffs(resolvedFont, std::ios::binary | std::ios::ate);
                if (ffs) {
                    auto fsz = ffs.tellg();
                    if (fsz > 0 && static_cast<uint64_t>(fsz) <= kMaxFileBytes) {
                        std::vector<Rml::byte> fbytes(static_cast<size_t>(fsz));
                        ffs.seekg(0, std::ios::beg);
                        if (ffs.read(reinterpret_cast<char*>(fbytes.data()), fsz)) {
                            g_RetainedFontBytes.push_back(std::move(fbytes));
                            const auto& kept = g_RetainedFontBytes.back();
                            if (Rml::LoadFontFace(
                                Rml::Span<const Rml::byte>(kept.data(), kept.size()),
                                "sans-serif",
                                Rml::Style::FontStyle::Normal,
                                Rml::Style::FontWeight::Normal,
                                true)) {
                                g_SansAliasLoaded = true;
                            }
                        }
                    }
                }
            }
        }
        ctx->tempAllowedExternal.clear();
        if (!ok) {
            CopyStr(err_buf, err_cap, std::string("Rml::LoadFontFace failed: ") + path_utf8);
            return 4;
        }
        return 0;
    } catch (const std::exception& ex) {
        if (ctx) ctx->tempAllowedExternal.clear();
        CopyStr(err_buf, err_cap, std::string("Exception loading font: ") + ex.what());
        return 5;
    } catch (...) {
        if (ctx) ctx->tempAllowedExternal.clear();
        CopyStr(err_buf, err_cap, "Unknown exception loading font");
        return 5;
    }
}

CA_UI_API uint32_t ca_ui_load_document(
    ca_ui_context_t* ctx,
    const char* rel_path_utf8,
    int32_t show_immediately,
    char* err_buf,
    int32_t err_cap) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext || !rel_path_utf8 || !rel_path_utf8[0]) {
        CopyStr(err_buf, err_cap, "Invalid arguments to ca_ui_load_document");
        return 0;
    }
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        std::filesystem::path resolved;
        std::string pathErr;
        if (!ResolveSafePath(ctx->contentRootCanon, rel_path_utf8, {}, resolved, pathErr)) {
            CopyStr(err_buf, err_cap, pathErr);
            ctx->PushDiagnostic("[LoadDocument] " + pathErr);
            return 0;
        }
        Rml::ElementDocument* doc = ctx->rmlContext->LoadDocument(rel_path_utf8);
        if (!doc) {
            CopyStr(err_buf, err_cap, std::string("Failed loading RML document: ") + rel_path_utf8);
            return 0;
        }
        if (show_immediately != 0) doc->Show();
        uint32_t id = ctx->nextDocId++;
        ctx->docs[id] = DocRecord{id, rel_path_utf8, doc};
        return id;
    } catch (const std::exception& ex) {
        CopyStr(err_buf, err_cap, std::string("Exception loading RML document: ") + ex.what());
        return 0;
    } catch (...) {
        CopyStr(err_buf, err_cap, "Unknown exception loading RML document");
        return 0;
    }
}

CA_UI_API uint32_t ca_ui_load_document_memory(
    ca_ui_context_t* ctx,
    const char* rml_utf8,
    int32_t show_immediately,
    char* err_buf,
    int32_t err_cap) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext || !rml_utf8 || !rml_utf8[0]) {
        CopyStr(err_buf, err_cap, "Invalid arguments to ca_ui_load_document_memory");
        return 0;
    }
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        Rml::ElementDocument* doc = ctx->rmlContext->LoadDocumentFromMemory(rml_utf8);
        if (!doc) {
            CopyStr(err_buf, err_cap, "Failed parsing in-memory RML document");
            return 0;
        }
        if (show_immediately != 0) doc->Show();
        uint32_t id = ctx->nextDocId++;
        ctx->docs[id] = DocRecord{id, {}, doc};
        return id;
    } catch (const std::exception& ex) {
        CopyStr(err_buf, err_cap, std::string("Exception loading in-memory RML: ") + ex.what());
        return 0;
    } catch (...) {
        CopyStr(err_buf, err_cap, "Unknown exception loading in-memory RML");
        return 0;
    }
}

CA_UI_API int32_t ca_ui_reload_document(
    ca_ui_context_t* ctx,
    uint32_t doc_id,
    char* err_buf,
    int32_t err_cap) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext || doc_id == 0) {
        CopyStr(err_buf, err_cap, "Invalid arguments to ca_ui_reload_document");
        return 1;
    }
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        auto it = ctx->docs.find(doc_id);
        if (it == ctx->docs.end() || it->second.relPath.empty()) {
            CopyStr(err_buf, err_cap, "Document not found or not file-backed");
            return 2;
        }
        bool wasVisible = it->second.doc ? it->second.doc->IsVisible() : true;
        // Reject reloading an empty or whitespace-only RML file so the previous valid document stays intact.
        std::filesystem::path resolvedDoc;
        std::string pathErr;
        if (!ResolveSafePath(ctx->contentRootCanon, it->second.relPath, {}, resolvedDoc, pathErr)) {
            CopyStr(err_buf, err_cap, pathErr);
            ctx->PushDiagnostic("[ReloadDocument] " + pathErr);
            return 3;
        }
        {
            std::ifstream checkIfs(resolvedDoc, std::ios::binary);
            std::string body((std::istreambuf_iterator<char>(checkIfs)), std::istreambuf_iterator<char>());
            bool hasNonWs = std::any_of(body.begin(), body.end(), [](unsigned char c) { return !std::isspace(c); });
            if (!hasNonWs) {
                CopyStr(err_buf, err_cap, "Refused reloading empty RML document (keeping previous document): " + it->second.relPath);
                ctx->PushDiagnostic("[ReloadDocument] Refused empty RML file: " + it->second.relPath);
                return 3;
            }
        }
        Rml::Factory::ClearStyleSheetCache();
        Rml::Factory::ClearTemplateCache();
        Rml::ElementDocument* fresh = ctx->rmlContext->LoadDocument(it->second.relPath);
        if (!fresh) {
            CopyStr(err_buf, err_cap, "Failed reloading RML document: " + it->second.relPath);
            return 3;
        }
        if (it->second.doc) it->second.doc->Close();
        it->second.doc = fresh;
        if (wasVisible) fresh->Show();
        return 0;
    } catch (const std::exception& ex) {
        CopyStr(err_buf, err_cap, std::string("Exception reloading document: ") + ex.what());
        return 4;
    } catch (...) {
        CopyStr(err_buf, err_cap, "Unknown exception reloading document");
        return 4;
    }
}

CA_UI_API void ca_ui_set_document_visible(ca_ui_context_t* ctx, uint32_t doc_id, int32_t visible) {
    using namespace cascaded::runtimeui;
    if (!ctx || doc_id == 0) return;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        auto it = ctx->docs.find(doc_id);
        if (it == ctx->docs.end() || !it->second.doc) return;
        if (visible != 0) it->second.doc->Show();
        else it->second.doc->Hide();
    } catch (...) {}
}

CA_UI_API void ca_ui_unload_document(ca_ui_context_t* ctx, uint32_t doc_id) {
    using namespace cascaded::runtimeui;
    if (!ctx || doc_id == 0) return;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        auto it = ctx->docs.find(doc_id);
        if (it == ctx->docs.end()) return;
        if (it->second.doc) it->second.doc->Close();
        ctx->docs.erase(it);
    } catch (...) {}
}

CA_UI_API int32_t ca_ui_model_begin(ca_ui_context_t* ctx, const char* model_name_utf8, char* err_buf, int32_t err_cap) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext || !model_name_utf8 || !model_name_utf8[0]) {
        CopyStr(err_buf, err_cap, "Invalid arguments to ca_ui_model_begin");
        return 1;
    }
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        std::string mname(model_name_utf8);
        if (ctx->models.find(mname) != ctx->models.end()) {
            CopyStr(err_buf, err_cap, "Duplicate data model: " + mname);
            return 2;
        }
        Rml::DataModelConstructor ctor = ctx->rmlContext->CreateDataModel(mname);
        if (!ctor) {
            CopyStr(err_buf, err_cap, "Rml::Context::CreateDataModel failed: " + mname);
            return 3;
        }
        auto rec = std::make_unique<DataModelRecord>();
        rec->name = mname;
        rec->constructor = ctor;
        rec->handle = ctor.GetModelHandle();
        ctx->models.emplace(mname, std::move(rec));
        return 0;
    } catch (const std::exception& ex) {
        CopyStr(err_buf, err_cap, std::string("Exception creating data model: ") + ex.what());
        return 4;
    } catch (...) {
        CopyStr(err_buf, err_cap, "Unknown exception creating data model");
        return 4;
    }
}

static int32_t BindVarInternal(
    ca_ui_context_t* ctx,
    const char* model_name,
    const char* var_name,
    ca_ui_var_type_t type,
    float fVal,
    int32_t iVal,
    bool bVal,
    const char* sVal) {
    using namespace cascaded::runtimeui;
    if (!ctx || !model_name || !var_name || !model_name[0] || !var_name[0]) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        auto it = ctx->models.find(model_name);
        if (it == ctx->models.end() || it->second->sealed) return 2;
        auto& rec = *it->second;
        if (rec.byName.find(var_name) != rec.byName.end()) return 3;

        rec.vars.emplace_back();
        DataVarSlot* slot = &rec.vars.back();
        slot->name = var_name;
        slot->type = type;
        slot->fVal = fVal;
        slot->iVal = iVal;
        slot->bVal = bVal;
        slot->sVal = sVal ? sVal : "";
        rec.byName[slot->name] = slot;

        std::string mname = rec.name;
        std::string vname = slot->name;
        bool ok = rec.constructor.BindFunc(
            vname,
            [slot](Rml::Variant& out) {
                switch (slot->type) {
                    case CA_UI_VAR_FLOAT: out = slot->fVal; break;
                    case CA_UI_VAR_INT: out = slot->iVal; break;
                    case CA_UI_VAR_BOOL: out = slot->bVal; break;
                    case CA_UI_VAR_STRING: out = Rml::String(slot->sVal); break;
                }
            },
            [ctx, slot, mname, vname](const Rml::Variant& in) {
                ca_ui_event_t ev{};
                ev.kind = CA_UI_EVENT_VAR_CHANGED;
                ev.var_type = static_cast<int32_t>(slot->type);
                CopyFixed(ev.model_name, mname);
                CopyFixed(ev.name, vname);
                switch (slot->type) {
                    case CA_UI_VAR_FLOAT: {
                        float nv = in.Get<float>(slot->fVal);
                        if (!std::isfinite(nv)) nv = slot->fVal;
                        slot->fVal = nv;
                        ev.float_value = nv;
                        break;
                    }
                    case CA_UI_VAR_INT: {
                        int32_t nv = in.Get<int32_t>(slot->iVal);
                        slot->iVal = nv;
                        ev.int_value = nv;
                        break;
                    }
                    case CA_UI_VAR_BOOL: {
                        bool nv = in.Get<bool>(slot->bVal);
                        slot->bVal = nv;
                        ev.bool_value = nv ? 1 : 0;
                        break;
                    }
                    case CA_UI_VAR_STRING: {
                        Rml::String nv = in.Get<Rml::String>(slot->sVal);
                        slot->sVal = nv;
                        CopyFixed(ev.str_value, slot->sVal);
                        break;
                    }
                }
                ctx->PushEvent(ev);
            });
        if (!ok) {
            rec.byName.erase(slot->name);
            rec.vars.pop_back();
            return 4;
        }
        return 0;
    } catch (...) {
        return 5;
    }
}

CA_UI_API int32_t ca_ui_model_bind_float(ca_ui_context_t* ctx, const char* m, const char* v, float val) {
    return BindVarInternal(ctx, m, v, CA_UI_VAR_FLOAT, std::isfinite(val) ? val : 0.0f, 0, false, nullptr);
}
CA_UI_API int32_t ca_ui_model_bind_int(ca_ui_context_t* ctx, const char* m, const char* v, int32_t val) {
    return BindVarInternal(ctx, m, v, CA_UI_VAR_INT, 0.0f, val, false, nullptr);
}
CA_UI_API int32_t ca_ui_model_bind_bool(ca_ui_context_t* ctx, const char* m, const char* v, int32_t val) {
    return BindVarInternal(ctx, m, v, CA_UI_VAR_BOOL, 0.0f, 0, val != 0, nullptr);
}
CA_UI_API int32_t ca_ui_model_bind_string(ca_ui_context_t* ctx, const char* m, const char* v, const char* val) {
    return BindVarInternal(ctx, m, v, CA_UI_VAR_STRING, 0.0f, 0, false, val);
}

CA_UI_API int32_t ca_ui_model_bind_event(ca_ui_context_t* ctx, const char* model_name_utf8, const char* event_name_utf8) {
    using namespace cascaded::runtimeui;
    if (!ctx || !model_name_utf8 || !event_name_utf8 || !model_name_utf8[0] || !event_name_utf8[0]) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        auto it = ctx->models.find(model_name_utf8);
        if (it == ctx->models.end() || it->second->sealed) return 2;
        std::string mname = it->second->name;
        std::string ename(event_name_utf8);
        bool ok = it->second->constructor.BindEventCallback(
            ename,
            [ctx, mname, ename](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& args) {
                ca_ui_event_t ev{};
                ev.kind = CA_UI_EVENT_ACTION;
                CopyFixed(ev.model_name, mname);
                CopyFixed(ev.name, ename);
                if (!args.empty()) {
                    Rml::String s = args[0].Get<Rml::String>();
                    CopyFixed(ev.str_value, s);
                }
                ctx->PushEvent(ev);
            });
        return ok ? 0 : 3;
    } catch (...) {
        return 4;
    }
}

CA_UI_API int32_t ca_ui_model_seal(ca_ui_context_t* ctx, const char* model_name_utf8) {
    using namespace cascaded::runtimeui;
    if (!ctx || !model_name_utf8) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        auto it = ctx->models.find(model_name_utf8);
        if (it == ctx->models.end()) return 2;
        it->second->sealed = true;
        return 0;
    } catch (...) {
        return 3;
    }
}

CA_UI_API int32_t ca_ui_model_set_float(ca_ui_context_t* ctx, const char* m, const char* v, float val) {
    using namespace cascaded::runtimeui;
    if (!ctx || !m || !v || !std::isfinite(val)) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        auto mit = ctx->models.find(m);
        if (mit == ctx->models.end()) return 2;
        auto vit = mit->second->byName.find(v);
        if (vit == mit->second->byName.end() || vit->second->type != CA_UI_VAR_FLOAT) return 3;
        if (std::fabs(vit->second->fVal - val) > 1e-6f) {
            vit->second->fVal = val;
            mit->second->handle.DirtyVariable(v);
        }
        return 0;
    } catch (...) { return 4; }
}

CA_UI_API int32_t ca_ui_model_set_int(ca_ui_context_t* ctx, const char* m, const char* v, int32_t val) {
    using namespace cascaded::runtimeui;
    if (!ctx || !m || !v) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        auto mit = ctx->models.find(m);
        if (mit == ctx->models.end()) return 2;
        auto vit = mit->second->byName.find(v);
        if (vit == mit->second->byName.end() || vit->second->type != CA_UI_VAR_INT) return 3;
        if (vit->second->iVal != val) {
            vit->second->iVal = val;
            mit->second->handle.DirtyVariable(v);
        }
        return 0;
    } catch (...) { return 4; }
}

CA_UI_API int32_t ca_ui_model_set_bool(ca_ui_context_t* ctx, const char* m, const char* v, int32_t val) {
    using namespace cascaded::runtimeui;
    if (!ctx || !m || !v) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        auto mit = ctx->models.find(m);
        if (mit == ctx->models.end()) return 2;
        auto vit = mit->second->byName.find(v);
        if (vit == mit->second->byName.end() || vit->second->type != CA_UI_VAR_BOOL) return 3;
        bool nb = (val != 0);
        if (vit->second->bVal != nb) {
            vit->second->bVal = nb;
            mit->second->handle.DirtyVariable(v);
        }
        return 0;
    } catch (...) { return 4; }
}

CA_UI_API int32_t ca_ui_model_set_string(ca_ui_context_t* ctx, const char* m, const char* v, const char* val) {
    using namespace cascaded::runtimeui;
    if (!ctx || !m || !v) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        auto mit = ctx->models.find(m);
        if (mit == ctx->models.end()) return 2;
        auto vit = mit->second->byName.find(v);
        if (vit == mit->second->byName.end() || vit->second->type != CA_UI_VAR_STRING) return 3;
        std::string ns = val ? val : "";
        if (vit->second->sVal != ns) {
            vit->second->sVal = std::move(ns);
            mit->second->handle.DirtyVariable(v);
        }
        return 0;
    } catch (...) { return 4; }
}

CA_UI_API int32_t ca_ui_model_get_float(ca_ui_context_t* ctx, const char* m, const char* v, float* out_value) {
    using namespace cascaded::runtimeui;
    if (!ctx || !m || !v || !out_value) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        auto mit = ctx->models.find(m);
        if (mit == ctx->models.end()) return 2;
        auto vit = mit->second->byName.find(v);
        if (vit == mit->second->byName.end() || vit->second->type != CA_UI_VAR_FLOAT) return 3;
        *out_value = vit->second->fVal;
        return 0;
    } catch (...) { return 4; }
}

CA_UI_API int32_t ca_ui_model_get_int(ca_ui_context_t* ctx, const char* m, const char* v, int32_t* out_value) {
    using namespace cascaded::runtimeui;
    if (!ctx || !m || !v || !out_value) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        auto mit = ctx->models.find(m);
        if (mit == ctx->models.end()) return 2;
        auto vit = mit->second->byName.find(v);
        if (vit == mit->second->byName.end() || vit->second->type != CA_UI_VAR_INT) return 3;
        *out_value = vit->second->iVal;
        return 0;
    } catch (...) { return 4; }
}

CA_UI_API int32_t ca_ui_model_get_bool(ca_ui_context_t* ctx, const char* m, const char* v, int32_t* out_value) {
    using namespace cascaded::runtimeui;
    if (!ctx || !m || !v || !out_value) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        auto mit = ctx->models.find(m);
        if (mit == ctx->models.end()) return 2;
        auto vit = mit->second->byName.find(v);
        if (vit == mit->second->byName.end() || vit->second->type != CA_UI_VAR_BOOL) return 3;
        *out_value = vit->second->bVal ? 1 : 0;
        return 0;
    } catch (...) { return 4; }
}

CA_UI_API int32_t ca_ui_model_get_string(ca_ui_context_t* ctx, const char* m, const char* v, char* out_buf, int32_t out_cap) {
    using namespace cascaded::runtimeui;
    if (!ctx || !m || !v || !out_buf || out_cap <= 0) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        auto mit = ctx->models.find(m);
        if (mit == ctx->models.end()) return 2;
        auto vit = mit->second->byName.find(v);
        if (vit == mit->second->byName.end() || vit->second->type != CA_UI_VAR_STRING) return 3;
        CopyStr(out_buf, out_cap, vit->second->sVal);
        return 0;
    } catch (...) { return 4; }
}

CA_UI_API int32_t ca_ui_mouse_move(ca_ui_context_t* ctx, int32_t x, int32_t y, int32_t modifiers) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext) return 0;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        ctx->rmlContext->ProcessMouseMove(x, y, modifiers);
        return IsHoverElementInteractive(ctx->rmlContext) ? 1 : 0;
    } catch (...) { return 0; }
}

CA_UI_API int32_t ca_ui_mouse_leave(ca_ui_context_t* ctx) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext) return 0;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        ctx->rmlContext->ProcessMouseLeave();
        return 0;
    } catch (...) { return 0; }
}

CA_UI_API int32_t ca_ui_mouse_button(ca_ui_context_t* ctx, int32_t button_index, int32_t down, int32_t modifiers) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext) return 0;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        bool over = IsHoverElementInteractive(ctx->rmlContext);
        bool propagate = down != 0
            ? ctx->rmlContext->ProcessMouseButtonDown(button_index, modifiers)
            : ctx->rmlContext->ProcessMouseButtonUp(button_index, modifiers);
        return (!propagate || over) ? 1 : 0;
    } catch (...) { return 0; }
}

CA_UI_API int32_t ca_ui_mouse_wheel(ca_ui_context_t* ctx, float wheel_delta_y, int32_t modifiers) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext || !std::isfinite(wheel_delta_y)) return 0;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        bool over = IsHoverElementInteractive(ctx->rmlContext);
        bool propagate = ctx->rmlContext->ProcessMouseWheel(Rml::Vector2f(0.0f, -wheel_delta_y), modifiers);
        return (!propagate || over) ? 1 : 0;
    } catch (...) { return 0; }
}

CA_UI_API int32_t ca_ui_key(ca_ui_context_t* ctx, int32_t key, int32_t down, int32_t modifiers) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext) return 0;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        auto ki = MapKey(key);
        if (ki == Rml::Input::KI_UNKNOWN) return 0;
        bool propagate = down != 0
            ? ctx->rmlContext->ProcessKeyDown(ki, modifiers)
            : ctx->rmlContext->ProcessKeyUp(ki, modifiers);
        return propagate ? 0 : 1;
    } catch (...) { return 0; }
}

CA_UI_API int32_t ca_ui_text_input(ca_ui_context_t* ctx, uint32_t unicode_codepoint) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext || unicode_codepoint == 0) return 0;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        bool propagate = ctx->rmlContext->ProcessTextInput(static_cast<Rml::Character>(unicode_codepoint));
        return propagate ? 0 : 1;
    } catch (...) { return 0; }
}

CA_UI_API void ca_ui_update(ca_ui_context_t* ctx, double delta_seconds) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext) return;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);
        if (std::isfinite(delta_seconds) && delta_seconds > 0.0) {
            ctx->elapsedSeconds += std::min(delta_seconds, 0.25);
        }
        ctx->rmlContext->Update();
    } catch (...) {}
}

CA_UI_API int32_t ca_ui_render(ca_ui_context_t* ctx, ca_ui_frame_data_t* out_frame) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext || !out_frame) return 1;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        ScopedActiveContext guard(ctx);

        ctx->frameDrawCmds.clear();
        ctx->frameGeomUploads.clear();
        ctx->frameGeomReleases.clear();
        ctx->frameTexUploads.clear();
        ctx->frameTexReleases.clear();
        ctx->frameNewTextures.clear();
        ctx->scissorEnabled = false;
        ctx->hasTransform = false;

        ctx->rmlContext->Render();

        // Drain resource releases accumulated since previous render.
        ctx->frameGeomReleases.swap(ctx->pendingGeomReleases);
        ctx->frameTexReleases.swap(ctx->pendingTexReleases);

        // Export incremental uploads only for newly created / dirty geometries and per-context newly referenced global textures.
        for (auto& [id, rec] : ctx->geometries) {
            if (rec && rec->needsUpload && !rec->vertices.empty() && !rec->indices.empty()) {
                ctx->frameGeomUploads.push_back(ca_ui_geom_upload_t{
                    rec->id,
                    static_cast<uint32_t>(rec->vertices.size()),
                    static_cast<uint32_t>(rec->indices.size()),
                    rec->vertices.data(),
                    rec->indices.data()
                });
                rec->needsUpload = false;
            }
        }
        for (uint32_t texId : ctx->frameNewTextures) {
            auto tIt = g_GlobalTextures.find(texId);
            if (tIt != g_GlobalTextures.end() && tIt->second && !tIt->second->rgba8Premul.empty()) {
                ctx->frameTexUploads.push_back(ca_ui_tex_upload_t{
                    tIt->second->id,
                    tIt->second->width,
                    tIt->second->height,
                    tIt->second->rgba8Premul.data()
                });
            }
        }

        ctx->lastGeomUploadCount = static_cast<uint32_t>(ctx->frameGeomUploads.size());
        ctx->lastTexUploadCount = static_cast<uint32_t>(ctx->frameTexUploads.size());

        out_frame->draw_cmds = ctx->frameDrawCmds.empty() ? nullptr : ctx->frameDrawCmds.data();
        out_frame->draw_cmd_count = static_cast<uint32_t>(ctx->frameDrawCmds.size());
        out_frame->geom_uploads = ctx->frameGeomUploads.empty() ? nullptr : ctx->frameGeomUploads.data();
        out_frame->geom_upload_count = ctx->lastGeomUploadCount;
        out_frame->geom_releases = ctx->frameGeomReleases.empty() ? nullptr : ctx->frameGeomReleases.data();
        out_frame->geom_release_count = static_cast<uint32_t>(ctx->frameGeomReleases.size());
        out_frame->tex_uploads = ctx->frameTexUploads.empty() ? nullptr : ctx->frameTexUploads.data();
        out_frame->tex_upload_count = ctx->lastTexUploadCount;
        out_frame->tex_releases = ctx->frameTexReleases.empty() ? nullptr : ctx->frameTexReleases.data();
        out_frame->tex_release_count = static_cast<uint32_t>(ctx->frameTexReleases.size());
        return 0;
    } catch (...) {
        return 2;
    }
}

CA_UI_API uint32_t ca_ui_poll_events(ca_ui_context_t* ctx, ca_ui_event_t* out_events, uint32_t max_events) {
    using namespace cascaded::runtimeui;
    if (!ctx || !out_events || max_events == 0) return 0;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        uint32_t count = 0;
        while (count < max_events && !ctx->eventQueue.empty()) {
            out_events[count++] = ctx->eventQueue.front();
            ctx->eventQueue.pop_front();
        }
        return count;
    } catch (...) { return 0; }
}

CA_UI_API int32_t ca_ui_is_pointer_over_interactive(ca_ui_context_t* ctx) {
    using namespace cascaded::runtimeui;
    if (!ctx || !ctx->rmlContext) return 0;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        return IsHoverElementInteractive(ctx->rmlContext) ? 1 : 0;
    } catch (...) { return 0; }
}

CA_UI_API void ca_ui_get_stats(ca_ui_context_t* ctx, ca_ui_stats_t* out_stats) {
    using namespace cascaded::runtimeui;
    if (!ctx || !out_stats) return;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        out_stats->live_geometries = static_cast<uint32_t>(ctx->geometries.size());
        out_stats->live_textures = static_cast<uint32_t>(ctx->uploadedTextures.size());
        out_stats->last_draw_count = static_cast<uint32_t>(ctx->frameDrawCmds.size());
        out_stats->last_geom_upload_count = ctx->lastGeomUploadCount;
        out_stats->last_tex_upload_count = ctx->lastTexUploadCount;
        out_stats->loaded_documents = static_cast<uint32_t>(ctx->docs.size());
        out_stats->diagnostic_count = ctx->totalDiagnostics;
        out_stats->pointer_over_interactive = IsHoverElementInteractive(ctx->rmlContext) ? 1 : 0;
    } catch (...) {}
}

CA_UI_API uint32_t ca_ui_pop_diagnostic(ca_ui_context_t* ctx, char* out_buf, int32_t out_cap) {
    using namespace cascaded::runtimeui;
    if (!ctx || !out_buf || out_cap <= 0) return 0;
    try {
        std::lock_guard<std::mutex> lk(g_RmlMutex);
        if (ctx->diagnostics.empty()) return 0;
        CopyStr(out_buf, out_cap, ctx->diagnostics.front());
        ctx->diagnostics.pop_front();
        return 1;
    } catch (...) { return 0; }
}

} // extern "C"
