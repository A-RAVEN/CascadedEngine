#pragma once
#include <stdint.h>

#if defined(_WIN32) && !defined(CA_AUDIO_STATIC)
#  if defined(CA_AUDIO_EXPORTS)
#    define CA_AUDIO_API __declspec(dllexport)
#  else
#    define CA_AUDIO_API __declspec(dllimport)
#  endif
#else
#  define CA_AUDIO_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ca_audio_engine ca_audio_engine_t;

typedef enum ca_audio_device_mode {
    CA_AUDIO_DEVICE_REAL = 0,
    CA_AUDIO_DEVICE_NULL = 1,
    CA_AUDIO_DEVICE_OFFLINE = 2
} ca_audio_device_mode_t;

typedef enum ca_audio_bus {
    CA_AUDIO_BUS_MASTER = 0,
    CA_AUDIO_BUS_BGM = 1,
    CA_AUDIO_BUS_SFX = 2,
    CA_AUDIO_BUS_UI = 3,
    CA_AUDIO_BUS_VOICE = 4,
    CA_AUDIO_BUS_REVERB_RETURN = 5,
    CA_AUDIO_BUS_COUNT = 6
} ca_audio_bus_t;

typedef enum ca_audio_filter_type {
    CA_AUDIO_FILTER_NONE = 0,
    CA_AUDIO_FILTER_LOWPASS = 1,
    CA_AUDIO_FILTER_HIGHPASS = 2
} ca_audio_filter_type_t;

typedef enum ca_audio_attenuation {
    CA_AUDIO_ATTEN_INVERSE = 0,
    CA_AUDIO_ATTEN_LOGARITHMIC = 1,
    CA_AUDIO_ATTEN_LINEAR = 2
} ca_audio_attenuation_t;

typedef enum ca_audio_load_mode {
    CA_AUDIO_LOAD_AUTO = -1,
    CA_AUDIO_LOAD_PRELOAD = 0,
    CA_AUDIO_LOAD_STREAM = 1
} ca_audio_load_mode_t;

typedef enum ca_audio_encoding {
    CA_AUDIO_ENC_PCM_F32 = 1,
    CA_AUDIO_ENC_PCM_I16 = 2,
    CA_AUDIO_ENC_WAV = 3,
    CA_AUDIO_ENC_OGG = 4,
    CA_AUDIO_ENC_MP3 = 5,
    CA_AUDIO_ENC_FLAC = 6
} ca_audio_encoding_t;

typedef struct ca_audio_config {
    uint32_t sample_rate;        // default 48000
    uint32_t max_voices;         // default 64 (1..128)
    uint32_t max_virtual_voices; // default 64 (0..128)
    int32_t device_mode;         // ca_audio_device_mode_t
    float ramp_ms;               // default 8.0f
} ca_audio_config_t;

typedef struct ca_audio_play_params {
    uint32_t clip_id;
    int32_t bus;                 // ca_audio_bus_t (1..4)
    float gain;                  // linear gain >= 0
    float pitch;                 // 0.1..4.0
    int32_t priority;            // higher wins voice stealing
    int32_t loop;                // 0/1
    int32_t spatial;             // 0 = 2D, 1 = 3D
    int32_t allow_virtualize;    // 0 = stop on steal/far, 1 = virtualize
    float pos_x;
    float pos_y;
    float pos_z;
    float min_distance;
    float max_distance;
    int32_t attenuation;         // ca_audio_attenuation_t
    float occlusion;             // 0.0 (open) .. 1.0 (occluded)
    float reverb_send;           // 0.0 .. 1.0
} ca_audio_play_params_t;

typedef struct ca_audio_listener {
    float pos_x, pos_y, pos_z;
    float fwd_x, fwd_y, fwd_z;
    float up_x, up_y, up_z;
} ca_audio_listener_t;

typedef struct ca_audio_caau_header {
    uint32_t format_version;
    uint32_t sample_rate;
    uint16_t channels;
    uint8_t load_mode;
    uint8_t encoding;
    uint64_t total_frames;
    uint64_t loop_start_frame;
    uint64_t loop_end_frame;
    uint32_t payload_offset;
    uint64_t payload_bytes;
    uint64_t source_hash64;
} ca_audio_caau_header_t;

typedef struct ca_audio_stats {
    uint32_t active_voices;
    uint32_t virtual_voices;
    uint64_t dropped_commands;
    uint64_t stream_underruns;
    uint64_t rendered_frames;
    int32_t actual_device_mode;
    float voice_bus_rms;
    float bgm_duck_gain;
} ca_audio_stats_t;

CA_AUDIO_API ca_audio_engine_t* ca_audio_engine_create(const ca_audio_config_t* config);
CA_AUDIO_API void ca_audio_engine_destroy(ca_audio_engine_t* engine);

// Dual-payload CAAU (.aud) importer & header inspection (non-RT thread).
CA_AUDIO_API int32_t ca_audio_import_to_caau(
    const char* src_path_utf8,
    const char* dst_path_utf8,
    int32_t load_mode,
    int32_t force_mono,
    uint32_t target_sample_rate,
    uint64_t loop_start_frame,
    uint64_t loop_end_frame,
    char* err_buf,
    int32_t err_cap);

CA_AUDIO_API int32_t ca_audio_read_caau_header(
    const char* caau_path_utf8,
    ca_audio_caau_header_t* out_header,
    char* err_buf,
    int32_t err_cap);

// Clip lifecycle (non-RT thread).
CA_AUDIO_API int32_t ca_audio_load_clip_caau(
    ca_audio_engine_t* engine,
    const char* caau_path_utf8,
    uint32_t* out_clip_id,
    char* err_buf,
    int32_t err_cap);

CA_AUDIO_API int32_t ca_audio_load_clip_pcm(
    ca_audio_engine_t* engine,
    const float* interleaved_pcm,
    uint64_t frame_count,
    uint32_t sample_rate,
    uint16_t channels,
    uint64_t loop_start_frame,
    uint64_t loop_end_frame,
    uint32_t* out_clip_id);

CA_AUDIO_API void ca_audio_unload_clip(ca_audio_engine_t* engine, uint32_t clip_id);

// Voice & mixer commands (lock-free SPSC from game thread).
CA_AUDIO_API uint32_t ca_audio_play(ca_audio_engine_t* engine, const ca_audio_play_params_t* params);
CA_AUDIO_API void ca_audio_stop_voice(ca_audio_engine_t* engine, uint32_t voice_handle);
CA_AUDIO_API void ca_audio_stop_all(ca_audio_engine_t* engine);
CA_AUDIO_API void ca_audio_set_paused(ca_audio_engine_t* engine, int32_t paused);
CA_AUDIO_API void ca_audio_set_voice_transform(
    ca_audio_engine_t* engine,
    uint32_t voice_handle,
    float pos_x, float pos_y, float pos_z,
    float occlusion);
CA_AUDIO_API void ca_audio_set_voice_gain_pitch(
    ca_audio_engine_t* engine,
    uint32_t voice_handle,
    float gain,
    float pitch);
CA_AUDIO_API void ca_audio_set_listener(ca_audio_engine_t* engine, const ca_audio_listener_t* listener);
CA_AUDIO_API void ca_audio_set_bus_params(
    ca_audio_engine_t* engine,
    int32_t bus,
    float gain,
    int32_t mute,
    int32_t solo,
    int32_t filter_type,
    float filter_cutoff_hz,
    float reverb_send);
CA_AUDIO_API void ca_audio_set_ducking(
    ca_audio_engine_t* engine,
    int32_t enabled,
    float threshold,
    float duck_gain,
    float attack_ms,
    float release_ms);

// Deterministic offline rendering & diagnostics.
CA_AUDIO_API void ca_audio_pump_streams(ca_audio_engine_t* engine);
CA_AUDIO_API int32_t ca_audio_render_offline(
    ca_audio_engine_t* engine,
    float* out_interleaved_stereo,
    uint32_t frame_count);
CA_AUDIO_API void ca_audio_get_stats(ca_audio_engine_t* engine, ca_audio_stats_t* out_stats);
CA_AUDIO_API int32_t ca_audio_get_voice_cursor(
    ca_audio_engine_t* engine,
    uint32_t voice_handle,
    double* out_cursor_frames,
    int32_t* out_is_virtual);

#ifdef __cplusplus
}
#endif
