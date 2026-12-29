#pragma once
#include <stdint.h>

#if defined(_WIN32)
  #if defined(CA_UI_STATIC)
    #define CA_UI_API
  #elif defined(CA_UI_EXPORTS)
    #define CA_UI_API __declspec(dllexport)
  #else
    #define CA_UI_API __declspec(dllimport)
  #endif
#else
  #define CA_UI_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ca_ui_context ca_ui_context_t;

typedef enum ca_ui_event_kind {
    CA_UI_EVENT_ACTION = 1,
    CA_UI_EVENT_VAR_CHANGED = 2
} ca_ui_event_kind_t;

typedef enum ca_ui_var_type {
    CA_UI_VAR_FLOAT = 1,
    CA_UI_VAR_INT = 2,
    CA_UI_VAR_BOOL = 3,
    CA_UI_VAR_STRING = 4
} ca_ui_var_type_t;

typedef enum ca_ui_key {
    CA_UI_KEY_UNKNOWN = 0,
    CA_UI_KEY_ESCAPE = 1,
    CA_UI_KEY_RETURN = 2,
    CA_UI_KEY_TAB = 3,
    CA_UI_KEY_BACKSPACE = 4,
    CA_UI_KEY_DELETE = 5,
    CA_UI_KEY_LEFT = 6,
    CA_UI_KEY_RIGHT = 7,
    CA_UI_KEY_UP = 8,
    CA_UI_KEY_DOWN = 9,
    CA_UI_KEY_HOME = 10,
    CA_UI_KEY_END = 11,
    CA_UI_KEY_SPACE = 12
} ca_ui_key_t;

typedef struct ca_ui_vertex {
    float x, y;
    float r, g, b, a; // Premultiplied RGBA in [0, 1]
    float u, v;
} ca_ui_vertex_t;

typedef struct ca_ui_draw_cmd {
    uint32_t geometry_id;
    uint32_t texture_id; // 0 = white 1x1 fallback
    float translate_x;
    float translate_y;
    int32_t has_transform;
    float transform[16]; // Column-major 4x4 matrix from RmlUi
    int32_t scissor_enabled;
    int32_t scissor_x;
    int32_t scissor_y;
    int32_t scissor_w;
    int32_t scissor_h;
} ca_ui_draw_cmd_t;

typedef struct ca_ui_geom_upload {
    uint32_t geometry_id;
    uint32_t vertex_count;
    uint32_t index_count;
    const ca_ui_vertex_t* vertices;
    const uint32_t* indices;
} ca_ui_geom_upload_t;

typedef struct ca_ui_tex_upload {
    uint32_t texture_id;
    uint32_t width;
    uint32_t height;
    const uint8_t* rgba8_premul; // width * height * 4 bytes
} ca_ui_tex_upload_t;

typedef struct ca_ui_frame_data {
    const ca_ui_draw_cmd_t* draw_cmds;
    uint32_t draw_cmd_count;
    const ca_ui_geom_upload_t* geom_uploads;
    uint32_t geom_upload_count;
    const uint32_t* geom_releases;
    uint32_t geom_release_count;
    const ca_ui_tex_upload_t* tex_uploads;
    uint32_t tex_upload_count;
    const uint32_t* tex_releases;
    uint32_t tex_release_count;
} ca_ui_frame_data_t;

typedef struct ca_ui_event {
    int32_t kind;      // ca_ui_event_kind_t
    int32_t var_type;  // ca_ui_var_type_t (for CA_UI_EVENT_VAR_CHANGED)
    float float_value;
    int32_t int_value;
    int32_t bool_value;
    char model_name[64];
    char name[64];      // event name or variable name
    char str_value[256]; // action argument or string var value
} ca_ui_event_t;

typedef struct ca_ui_stats {
    uint32_t live_geometries;
    uint32_t live_textures;
    uint32_t last_draw_count;
    uint32_t last_geom_upload_count;
    uint32_t last_tex_upload_count;
    uint32_t loaded_documents;
    uint32_t diagnostic_count;
    int32_t pointer_over_interactive;
} ca_ui_stats_t;

// Context lifecycle
CA_UI_API ca_ui_context_t* ca_ui_context_create(
    const char* name_utf8,
    const char* content_root_utf8,
    int32_t width,
    int32_t height,
    float dp_ratio,
    char* err_buf,
    int32_t err_cap);
CA_UI_API void ca_ui_context_destroy(ca_ui_context_t* ctx);

CA_UI_API void ca_ui_set_viewport(ca_ui_context_t* ctx, int32_t width, int32_t height, float dp_ratio);

// Fonts (content-root relative OR allow_external_path=1 for explicit OS font files)
CA_UI_API int32_t ca_ui_load_font_face(
    ca_ui_context_t* ctx,
    const char* path_utf8,
    int32_t fallback_face,
    int32_t allow_external_path,
    char* err_buf,
    int32_t err_cap);

// Documents
CA_UI_API uint32_t ca_ui_load_document(
    ca_ui_context_t* ctx,
    const char* rel_path_utf8,
    int32_t show_immediately,
    char* err_buf,
    int32_t err_cap);
CA_UI_API uint32_t ca_ui_load_document_memory(
    ca_ui_context_t* ctx,
    const char* rml_utf8,
    int32_t show_immediately,
    char* err_buf,
    int32_t err_cap);
CA_UI_API int32_t ca_ui_reload_document(
    ca_ui_context_t* ctx,
    uint32_t doc_id,
    char* err_buf,
    int32_t err_cap);
CA_UI_API void ca_ui_set_document_visible(ca_ui_context_t* ctx, uint32_t doc_id, int32_t visible);
CA_UI_API void ca_ui_unload_document(ca_ui_context_t* ctx, uint32_t doc_id);

// MVVM Data Models (declare vars/events -> seal -> load documents -> set/get/poll)
CA_UI_API int32_t ca_ui_model_begin(ca_ui_context_t* ctx, const char* model_name_utf8, char* err_buf, int32_t err_cap);
CA_UI_API int32_t ca_ui_model_bind_float(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, float initial_value);
CA_UI_API int32_t ca_ui_model_bind_int(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, int32_t initial_value);
CA_UI_API int32_t ca_ui_model_bind_bool(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, int32_t initial_value);
CA_UI_API int32_t ca_ui_model_bind_string(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, const char* initial_utf8);
CA_UI_API int32_t ca_ui_model_bind_event(ca_ui_context_t* ctx, const char* model_name_utf8, const char* event_name_utf8);
CA_UI_API int32_t ca_ui_model_seal(ca_ui_context_t* ctx, const char* model_name_utf8);

CA_UI_API int32_t ca_ui_model_set_float(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, float value);
CA_UI_API int32_t ca_ui_model_set_int(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, int32_t value);
CA_UI_API int32_t ca_ui_model_set_bool(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, int32_t value);
CA_UI_API int32_t ca_ui_model_set_string(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, const char* value_utf8);

CA_UI_API int32_t ca_ui_model_get_float(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, float* out_value);
CA_UI_API int32_t ca_ui_model_get_int(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, int32_t* out_value);
CA_UI_API int32_t ca_ui_model_get_bool(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, int32_t* out_value);
CA_UI_API int32_t ca_ui_model_get_string(ca_ui_context_t* ctx, const char* model_name_utf8, const char* var_name_utf8, char* out_buf, int32_t out_cap);

// Input injection (returns 1 if consumed by interactive UI, 0 otherwise)
CA_UI_API int32_t ca_ui_mouse_move(ca_ui_context_t* ctx, int32_t x, int32_t y, int32_t modifiers);
CA_UI_API int32_t ca_ui_mouse_leave(ca_ui_context_t* ctx);
CA_UI_API int32_t ca_ui_mouse_button(ca_ui_context_t* ctx, int32_t button_index, int32_t down, int32_t modifiers);
CA_UI_API int32_t ca_ui_mouse_wheel(ca_ui_context_t* ctx, float wheel_delta_y, int32_t modifiers);
CA_UI_API int32_t ca_ui_key(ca_ui_context_t* ctx, int32_t key, int32_t down, int32_t modifiers);
CA_UI_API int32_t ca_ui_text_input(ca_ui_context_t* ctx, uint32_t unicode_codepoint);

// Frame tick, render command extraction, event polling, diagnostics & stats
CA_UI_API void ca_ui_update(ca_ui_context_t* ctx, double delta_seconds);
CA_UI_API int32_t ca_ui_render(ca_ui_context_t* ctx, ca_ui_frame_data_t* out_frame);
CA_UI_API uint32_t ca_ui_poll_events(ca_ui_context_t* ctx, ca_ui_event_t* out_events, uint32_t max_events);
CA_UI_API int32_t ca_ui_is_pointer_over_interactive(ca_ui_context_t* ctx);
CA_UI_API void ca_ui_get_stats(ca_ui_context_t* ctx, ca_ui_stats_t* out_stats);
CA_UI_API uint32_t ca_ui_pop_diagnostic(ca_ui_context_t* ctx, char* out_buf, int32_t out_cap);

#ifdef __cplusplus
}
#endif
