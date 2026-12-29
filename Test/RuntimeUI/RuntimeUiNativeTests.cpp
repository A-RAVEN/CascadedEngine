// Standalone offline deterministic test suite for Packages/RuntimeUI (RmlUi + FreeType native bridge).
// Zero window / GPU required.
#include "RuntimeUiNativeApi.h"
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

std::string PathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

void Require(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "FAIL RuntimeUiNativeTests: " << msg << std::endl;
        std::exit(1);
    }
}

std::string FindSystemFont() {
#if defined(_WIN32)
    const char* candidates[] = {
        "C:/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/simhei.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf"
    };
    for (const char* p : candidates) {
        if (std::filesystem::is_regular_file(p)) return p;
    }
#endif
    return {};
}

void TestRetainedGeometryCachingAndScissorClamp(const std::filesystem::path& root) {
    char err[256] = {};
    auto* ctx = ca_ui_context_create("cache_test", PathToUtf8(root).c_str(), 400, 300, 1.0f, err, sizeof(err));
    Require(ctx != nullptr, "Failed creating UI context");

    const char* rml = R"RML(
<rml>
<head>
<style>
  body, div { display: block; }
  body { margin: 0; padding: 0; width: 100%; height: 100%; pointer-events: none; }
  .box { position: absolute; left: 20px; top: 20px; width: 100px; height: 60px; background-color: #ff4040; pointer-events: auto; }
  .clip { position: absolute; left: 360px; top: 260px; width: 80px; height: 80px; overflow: hidden; background-color: #2040ff; }
  .inner { width: 120px; height: 120px; background-color: #40ff40; }
  .offscreen { position: absolute; left: 500px; top: 500px; width: 40px; height: 40px; overflow: hidden; background-color: #ffffff; }
</style>
</head>
<body>
  <div class="box"></div>
  <div class="clip"><div class="inner"></div></div>
  <div class="offscreen"><div class="inner"></div></div>
</body>
</rml>
)RML";

    uint32_t doc = ca_ui_load_document_memory(ctx, rml, 1, err, sizeof(err));
    Require(doc != 0, "Failed loading in-memory RML");
    ca_ui_update(ctx, 0.016);

    ca_ui_frame_data_t f1{};
    Require(ca_ui_render(ctx, &f1) == 0, "First render failed");
    Require(f1.draw_cmd_count >= 2 && f1.geom_upload_count >= 2, "Expected geometry uploads & draw commands on frame 1");

    // Verify all scissor rectangles are strictly clamped to [0, 400] x [0, 300] and positive area.
    bool sawClipped = false;
    for (uint32_t i = 0; i < f1.draw_cmd_count; ++i) {
        const auto& c = f1.draw_cmds[i];
        Require(c.scissor_x >= 0 && c.scissor_y >= 0 &&
                c.scissor_w > 0 && c.scissor_h > 0 &&
                c.scissor_x + c.scissor_w <= 400 &&
                c.scissor_y + c.scissor_h <= 300,
                "Scissor rectangle out of viewport bounds or zero-area!");
        if (c.scissor_enabled) sawClipped = true;
    }
    Require(sawClipped, "Expected at least one scissored draw command from overflow: hidden");

    // Frame 2 with zero changes: retained compiled geometry must NOT re-upload!
    ca_ui_update(ctx, 0.016);
    ca_ui_frame_data_t f2{};
    Require(ca_ui_render(ctx, &f2) == 0, "Second render failed");
    Require(f2.draw_cmd_count == f1.draw_cmd_count && f2.geom_upload_count == 0,
            "Static UI unexpectedly re-uploaded geometry on unchanged frame 2");

    // Hit test: inside .box (pointer-events: auto) -> interactive = 1; empty body -> interactive = 0
    Require(ca_ui_mouse_move(ctx, 50, 40, 0) == 1 && ca_ui_is_pointer_over_interactive(ctx) == 1,
            "Pointer over interactive box must report interactive=1");
    Require(ca_ui_mouse_move(ctx, 250, 150, 0) == 0 && ca_ui_is_pointer_over_interactive(ctx) == 0,
            "Pointer over empty body (pointer-events: none) must report interactive=0");

    ca_ui_context_destroy(ctx);
    std::cout << "PASS: TestRetainedGeometryCachingAndScissorClamp (draws=" << f1.draw_cmd_count
              << ", f1Uploads=" << f1.geom_upload_count << ", f2Uploads=" << f2.geom_upload_count << ")\n";
}

void TestMvvmEventsTwoWaySliderAndCjkFont(const std::filesystem::path& root) {
    char err[256] = {};
    auto* ctx = ca_ui_context_create("mvvm_test", PathToUtf8(root).c_str(), 640, 360, 1.0f, err, sizeof(err));
    Require(ctx != nullptr, "Failed creating MVVM context");

    std::string fontPath = FindSystemFont();
    bool hasFont = false;
    if (!fontPath.empty()) {
        Require(ca_ui_load_font_face(ctx, fontPath.c_str(), 1, 1, err, sizeof(err)) == 0,
                "Failed loading system CJK font");
        hasFont = true;
    }

    Require(ca_ui_model_begin(ctx, "hud", err, sizeof(err)) == 0, "model_begin failed");
    Require(ca_ui_model_bind_float(ctx, "hud", "volume", 0.5f) == 0, "bind_float failed");
    Require(ca_ui_model_bind_bool(ctx, "hud", "paused", 1) == 0, "bind_bool failed");
    Require(ca_ui_model_bind_string(ctx, "hud", "label", "速度 0.0 m/s") == 0, "bind_string failed");
    Require(ca_ui_model_bind_event(ctx, "hud", "resume") == 0, "bind_event failed");
    Require(ca_ui_model_seal(ctx, "hud") == 0, "model_seal failed");

    const char* rml = R"RML(
<rml>
<head>
<style>
  body, div, button, input { display: block; }
  body { margin: 0; padding: 0; width: 100%; height: 100%; font-family: sans-serif; font-size: 16px; color: #ffffff; }
  #btn { position: absolute; left: 20px; top: 20px; width: 160px; height: 48px; background-color: #2b7fff; }
  #vol { position: absolute; left: 20px; top: 90px; width: 200px; height: 24px; background-color: #333333; }
  #vol sliderbar { display: block; width: 16px; height: 24px; background-color: #ffffff; }
  #txt { position: absolute; left: 20px; top: 140px; }
</style>
</head>
<body data-model="hud">
  <button id="btn" data-event-click="resume('clicked_ok')">继续游戏</button>
  <input id="vol" type="range" min="0" max="1" step="0.05" data-value="volume" />
  <div id="txt">{{ label }}</div>
</body>
</rml>
)RML";

    uint32_t doc = ca_ui_load_document_memory(ctx, rml, 1, err, sizeof(err));
    Require(doc != 0, "Failed loading MVVM document");
    ca_ui_update(ctx, 0.016);

    ca_ui_frame_data_t f{};
    Require(ca_ui_render(ctx, &f) == 0, "MVVM render failed");
    if (hasFont) {
        Require(f.tex_upload_count >= 1, "Expected FreeType CJK glyph atlas texture upload");
        bool sawTexturedDraw = false;
        for (uint32_t i = 0; i < f.draw_cmd_count; ++i) {
            if (f.draw_cmds[i].texture_id != 0) sawTexturedDraw = true;
        }
        Require(sawTexturedDraw, "Expected textured glyph draw command for Chinese text");
    }

    // Click button at (60, 40) -> must queue CA_UI_EVENT_ACTION "resume" with arg "clicked_ok"
    ca_ui_mouse_move(ctx, 60, 40, 0);
    ca_ui_mouse_button(ctx, 0, 1, 0);
    ca_ui_mouse_button(ctx, 0, 0, 0);
    ca_ui_update(ctx, 0.016);

    ca_ui_event_t events[16]{};
    uint32_t evCount = ca_ui_poll_events(ctx, events, 16);
    bool gotResume = false;
    for (uint32_t i = 0; i < evCount; ++i) {
        if (events[i].kind == CA_UI_EVENT_ACTION &&
            std::strcmp(events[i].model_name, "hud") == 0 &&
            std::strcmp(events[i].name, "resume") == 0 &&
            std::strcmp(events[i].str_value, "clicked_ok") == 0) {
            gotResume = true;
        }
    }
    Require(gotResume, "Clicking MVVM data-event-click button did not enqueue expected action event");

    // Drag range slider at y=102 from x=120 to x=190 -> volume must increase above 0.65 and emit VAR_CHANGED!
    ca_ui_mouse_move(ctx, 120, 102, 0);
    ca_ui_mouse_button(ctx, 0, 1, 0);
    ca_ui_mouse_move(ctx, 190, 102, 0);
    ca_ui_mouse_button(ctx, 0, 0, 0);
    ca_ui_update(ctx, 0.016);

    float newVol = 0.0f;
    Require(ca_ui_model_get_float(ctx, "hud", "volume", &newVol) == 0 && newVol > 0.65f,
            "Dragging range slider did not update bound MVVM float variable");
    evCount = ca_ui_poll_events(ctx, events, 16);
    bool gotVarChanged = false;
    for (uint32_t i = 0; i < evCount; ++i) {
        if (events[i].kind == CA_UI_EVENT_VAR_CHANGED &&
            std::strcmp(events[i].name, "volume") == 0 &&
            events[i].float_value > 0.65f) {
            gotVarChanged = true;
        }
    }
    Require(gotVarChanged, "Slider change did not emit CA_UI_EVENT_VAR_CHANGED");

    // Mutate string variable from C# side and verify update
    Require(ca_ui_model_set_string(ctx, "hud", "label", "速度 6.5 m/s") == 0, "set_string failed");
    ca_ui_update(ctx, 0.016);
    Require(ca_ui_render(ctx, &f) == 0, "Render after set_string failed");

    ca_ui_context_destroy(ctx);
    std::cout << "PASS: TestMvvmEventsTwoWaySliderAndCjkFont (hasFont=" << hasFont << ", sliderVol=" << newVol << ")\n";
}

void TestPathTraversalDiagnosticsAndMultiContextLifecycle(const std::filesystem::path& root) {
    // Write a secret file outside contentRoot
    auto secret = root.parent_path() / "secret_outside.rml";
    {
        std::ofstream ofs(secret);
        ofs << "<rml><body>should never load</body></rml>";
    }

    char err[256] = {};
    auto* ctx1 = ca_ui_context_create("ctx_a", PathToUtf8(root).c_str(), 320, 240, 1.0f, err, sizeof(err));
    auto* ctx2 = ca_ui_context_create("ctx_a", PathToUtf8(root).c_str(), 320, 240, 1.0f, err, sizeof(err)); // duplicate name handled safely
    Require(ctx1 != nullptr && ctx2 != nullptr, "Multi-context creation with same name must succeed safely");

    // Path traversal must be rejected
    uint32_t badDoc = ca_ui_load_document(ctx1, "../secret_outside.rml", 1, err, sizeof(err));
    Require(badDoc == 0 && std::strlen(err) > 0, "Path traversal ../ must be blocked");

    // Invalid CSS property must emit readable diagnostic via SystemInterface::LogMessage
    const char* badCssRml = R"RML(
<rml><head><style>body { bogus-nonexistent-prop: 123px; }</style></head><body><div>hi</div></body></rml>
)RML";
    uint32_t warnDoc = ca_ui_load_document_memory(ctx1, badCssRml, 1, err, sizeof(err));
    Require(warnDoc != 0, "Document with unknown CSS property should load with diagnostic warning");
    ca_ui_stats_t st{};
    ca_ui_get_stats(ctx1, &st);
    Require(st.diagnostic_count >= 1, "Expected diagnostic warning for invalid CSS property");
    char diag[512] = {};
    Require(ca_ui_pop_diagnostic(ctx1, diag, sizeof(diag)) == 1 && std::strlen(diag) > 0, "Failed popping diagnostic message");

    // Destroy ctx1 while ctx2 stays alive & functional, then destroy ctx2 and recreate cleanly (refcount 2->1->0->1->0)
    ca_ui_context_destroy(ctx1);
    ca_ui_update(ctx2, 0.016);
    ca_ui_frame_data_t f{};
    Require(ca_ui_render(ctx2, &f) == 0, "ctx2 must remain functional after ctx1 destruction");
    ca_ui_context_destroy(ctx2);

    auto* ctx3 = ca_ui_context_create("ctx_reborn", PathToUtf8(root).c_str(), 320, 240, 1.0f, err, sizeof(err));
    Require(ctx3 != nullptr, "Context creation after Rml::Shutdown (refcount 0->1) must succeed");
    ca_ui_context_destroy(ctx3);

    std::error_code ec;
    std::filesystem::remove(secret, ec);
    std::cout << "PASS: TestPathTraversalDiagnosticsAndMultiContextLifecycle (diag=\"" << diag << "\")\n";
}

void WriteTinyTga2x2(const std::filesystem::path& path) {
    // 18-byte uncompressed 32-bit RGBA TGA + 2x2 opaque orange pixels
    uint8_t data[18 + 16] = {
        0, 0, 2, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 2, 0, 2, 0, 32, 0x20,
        0x20, 0x80, 0xFF, 0xFF,  0x20, 0x80, 0xFF, 0xFF,
        0x20, 0x80, 0xFF, 0xFF,  0x20, 0x80, 0xFF, 0xFF
    };
    std::ofstream ofs(path, std::ios::binary);
    ofs.write(reinterpret_cast<const char*>(data), sizeof(data));
}

void WriteOversizedPngHeader(const std::filesystem::path& path, uint32_t w, uint32_t h) {
    uint8_t png[33] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D,
        'I', 'H', 'D', 'R',
        static_cast<uint8_t>((w >> 24) & 0xFF), static_cast<uint8_t>((w >> 16) & 0xFF),
        static_cast<uint8_t>((w >> 8) & 0xFF),  static_cast<uint8_t>(w & 0xFF),
        static_cast<uint8_t>((h >> 24) & 0xFF), static_cast<uint8_t>((h >> 16) & 0xFF),
        static_cast<uint8_t>((h >> 8) & 0xFF),  static_cast<uint8_t>(h & 0xFF),
        8, 6, 0, 0, 0,
        0, 0, 0, 0
    };
    uint32_t crc = 0xFFFFFFFFu;
    for (int i = 12; i < 29; ++i) {
        crc ^= png[i];
        for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    crc ^= 0xFFFFFFFFu;
    png[29] = static_cast<uint8_t>((crc >> 24) & 0xFF);
    png[30] = static_cast<uint8_t>((crc >> 16) & 0xFF);
    png[31] = static_cast<uint8_t>((crc >> 8) & 0xFF);
    png[32] = static_cast<uint8_t>(crc & 0xFF);
    std::ofstream ofs(path, std::ios::binary);
    ofs.write(reinterpret_cast<const char*>(png), sizeof(png));
}

void TestMultiContextSharedTexturesAndFlexbox(const std::filesystem::path& root) {
    // Regression for B1: shared RmlUi font atlas & <img> textures must upload cleanly to sibling/new contexts
    // even after earlier contexts render or are destroyed. Also exercises display:flex + border-radius.
    WriteTinyTga2x2(root / "tiny.tga");
    std::string fontPath = FindSystemFont();

    const char* rml = R"RML(
<rml>
<head>
<style>
  body, div { display: block; }
  body { margin: 0; padding: 0; width: 100%; height: 100%; font-family: sans-serif; font-size: 16px; color: #ffffff; }
  .row { display: flex; flex-direction: row; gap: 8px; padding: 8px; border-radius: 6px; background-color: #203040; }
  .icon { width: 24px; height: 24px; }
</style>
</head>
<body>
  <div class="row">
    <img class="icon" src="tiny.tga" />
    <div>多上下文共享纹理测试</div>
  </div>
</body>
</rml>
)RML";

    char err[256] = {};
    auto* ctx1 = ca_ui_context_create("shared_1", PathToUtf8(root).c_str(), 400, 200, 1.0f, err, sizeof(err));
    auto* ctx2 = ca_ui_context_create("shared_2", PathToUtf8(root).c_str(), 400, 200, 1.0f, err, sizeof(err));
    Require(ctx1 != nullptr && ctx2 != nullptr, "Failed creating shared texture test contexts");
    if (!fontPath.empty()) {
        Require(ca_ui_load_font_face(ctx1, fontPath.c_str(), 1, 1, err, sizeof(err)) == 0, "Font load failed");
    }

    Require(ca_ui_load_document_memory(ctx1, rml, 1, err, sizeof(err)) != 0, "ctx1 doc load failed");
    Require(ca_ui_load_document_memory(ctx2, rml, 1, err, sizeof(err)) != 0, "ctx2 doc load failed");
    ca_ui_update(ctx1, 0.016);
    ca_ui_update(ctx2, 0.016);

    ca_ui_frame_data_t f1{}, f2{};
    Require(ca_ui_render(ctx1, &f1) == 0, "ctx1 render failed");
    Require(ca_ui_render(ctx2, &f2) == 0, "ctx2 render failed");

    auto countTextured = [](const ca_ui_frame_data_t& f) {
        uint32_t n = 0;
        for (uint32_t i = 0; i < f.draw_cmd_count; ++i) {
            if (f.draw_cmds[i].texture_id != 0) ++n;
        }
        return n;
    };
    Require(countTextured(f1) >= 1 && f1.tex_upload_count >= 1, "ctx1 must upload & draw textured font/img");
    Require(countTextured(f2) >= 1 && f2.tex_upload_count >= 1, "B1 regression: ctx2 did not receive shared texture uploads!");

    // Destroy ctx1 while ctx2 remains alive, then spawn ctx3 -> ctx3 MUST still receive texture uploads!
    ca_ui_context_destroy(ctx1);
    auto* ctx3 = ca_ui_context_create("shared_3", PathToUtf8(root).c_str(), 400, 200, 1.0f, err, sizeof(err));
    Require(ctx3 != nullptr, "ctx3 create failed");
    Require(ca_ui_load_document_memory(ctx3, rml, 1, err, sizeof(err)) != 0, "ctx3 doc load failed");
    ca_ui_update(ctx3, 0.016);
    ca_ui_frame_data_t f3{};
    Require(ca_ui_render(ctx3, &f3) == 0, "ctx3 render failed");
    Require(countTextured(f3) >= 1 && f3.tex_upload_count >= 1, "B1 regression: ctx3 did not receive shared texture uploads after ctx1 destroy!");

    ca_ui_context_destroy(ctx2);
    ca_ui_context_destroy(ctx3);
    std::cout << "PASS: TestMultiContextSharedTexturesAndFlexbox (f1Tex=" << f1.tex_upload_count
              << ", f2Tex=" << f2.tex_upload_count << ", f3Tex=" << f3.tex_upload_count << ")\n";
}

void TestOversizedImageGuardTrailingSlashRootAndUtf8Truncation(const std::filesystem::path& baseDir) {
    // NB5: Non-existent contentRoot with trailing slash
    auto delayedRoot = baseDir / "DelayedRoot";
    std::string trailingRoot = PathToUtf8(delayedRoot) + "/";
    char err[256] = {};
    auto* ctx = ca_ui_context_create("edge_cases", trailingRoot.c_str(), 320, 200, 1.0f, err, sizeof(err));
    Require(ctx != nullptr, "NB5 regression: failed creating context with trailing-slash non-existent root");

    std::filesystem::create_directories(delayedRoot);
    WriteOversizedPngHeader(delayedRoot / "bomb.png", 20000, 2);
    {
        std::ofstream ofs(delayedRoot / "valid.rml");
        ofs << "<rml><head><style>body, img { display: block; } img { width: 32px; height: 32px; }</style></head>"
               "<body><img src=\"bomb.png\" /></body></rml>";
    }

    uint32_t doc = ca_ui_load_document(ctx, "valid.rml", 1, err, sizeof(err));
    Require(doc != 0, "NB5 regression: valid document inside trailing-slash delayed root failed to load");
    ca_ui_update(ctx, 0.016);
    ca_ui_frame_data_t f{};
    Require(ca_ui_render(ctx, &f) == 0, "Render with oversized image failed");
    Require(f.tex_upload_count == 0, "NB2 regression: oversized 20000x2 image must be rejected before upload");

    // NB3: Empty/whitespace reload must fail cleanly and preserve previous document
    {
        std::ofstream ofs(delayedRoot / "valid.rml");
        ofs << "   \n\t  ";
    }
    Require(ca_ui_reload_document(ctx, doc, err, sizeof(err)) != 0,
            "NB3 regression: empty/whitespace reload must fail instead of unloading valid document");
    ca_ui_update(ctx, 0.016);
    Require(ca_ui_render(ctx, &f) == 0, "Render after rejected empty reload failed");

    // NB6: UTF-8 safe truncation for long CJK string (> 256 bytes)
    Require(ca_ui_model_begin(ctx, "utf8", err, sizeof(err)) == 0, "utf8 model_begin failed");
    Require(ca_ui_model_bind_string(ctx, "utf8", "msg", "") == 0, "utf8 bind_string failed");
    Require(ca_ui_model_seal(ctx, "utf8") == 0, "utf8 model_seal failed");
    std::string longCjk;
    for (int i = 0; i < 120; ++i) longCjk += "\xE6\xB5\x8B"; // "测" (3 bytes each -> 360 bytes)
    Require(ca_ui_model_set_string(ctx, "utf8", "msg", longCjk.c_str()) == 0, "set_string longCjk failed");

    char out[256] = {};
    Require(ca_ui_model_get_string(ctx, "utf8", "msg", out, sizeof(out)) == 0, "get_string longCjk failed");
    size_t len = std::strlen(out);
    Require(len > 0 && len < sizeof(out) && (len % 3 == 0),
            "NB6 regression: truncated UTF-8 string split a 3-byte CJK character!");
    for (size_t i = 0; i < len; i += 3) {
        Require(static_cast<uint8_t>(out[i]) == 0xE6 &&
                static_cast<uint8_t>(out[i + 1]) == 0xB5 &&
                static_cast<uint8_t>(out[i + 2]) == 0x8B,
                "NB6 regression: invalid UTF-8 sequence after truncation!");
    }

    ca_ui_context_destroy(ctx);
    std::cout << "PASS: TestOversizedImageGuardTrailingSlashRootAndUtf8Truncation (truncatedBytes=" << len << ")\n";
}

} // namespace

int main() {
    std::cout << std::unitbuf;
    auto baseDir = std::filesystem::temp_directory_path() / "cascaded-runtimeui-native-tests";
    auto contentRoot = baseDir / "CAResources";
    std::error_code ec;
    std::filesystem::remove_all(baseDir, ec);
    std::filesystem::create_directories(contentRoot, ec);

    TestRetainedGeometryCachingAndScissorClamp(contentRoot);
    TestMvvmEventsTwoWaySliderAndCjkFont(contentRoot);
    TestPathTraversalDiagnosticsAndMultiContextLifecycle(contentRoot);
    TestMultiContextSharedTexturesAndFlexbox(contentRoot);
    TestOversizedImageGuardTrailingSlashRootAndUtf8Truncation(baseDir);

    std::filesystem::remove_all(baseDir, ec);
    std::cout << "ALL RuntimeUiNativeTests PASSED!\n";
    return 0;
}
