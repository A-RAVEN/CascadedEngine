#pragma once
#include "AudioNativeApi.h"
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace cascaded::audio {

constexpr uint32_t kCaauHeaderSize = 64;
constexpr uint32_t kCaauVersion = 1;
constexpr uint64_t kMaxCaauPayloadBytes = 512ULL * 1024ULL * 1024ULL;
constexpr char kCaauMagic[4] = { 'C', 'A', 'A', 'U' };

inline void WriteU16LE(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void WriteU32LE(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void WriteU64LE(uint8_t* p, uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
}

inline uint16_t ReadU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t ReadU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0])
         | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16)
         | (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t ReadU64LE(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (static_cast<uint64_t>(p[i]) << (i * 8));
    return v;
}

inline uint64_t Fnv1a64(const uint8_t* data, size_t size) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < size; ++i) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

inline void SerializeCaauHeader(const ca_audio_caau_header_t& h, uint8_t out[kCaauHeaderSize]) {
    std::memset(out, 0, kCaauHeaderSize);
    std::memcpy(out + 0, kCaauMagic, 4);
    WriteU32LE(out + 4, h.format_version);
    WriteU32LE(out + 8, h.sample_rate);
    WriteU16LE(out + 12, h.channels);
    out[14] = h.load_mode;
    out[15] = h.encoding;
    WriteU64LE(out + 16, h.total_frames);
    WriteU64LE(out + 24, h.loop_start_frame);
    WriteU64LE(out + 32, h.loop_end_frame);
    WriteU32LE(out + 40, h.payload_offset);
    WriteU64LE(out + 44, h.payload_bytes);
    WriteU64LE(out + 52, h.source_hash64);
    // bytes 60..63 reserved (0)
}

inline bool ParseAndValidateCaauHeader(
    const uint8_t* bytes,
    size_t file_size,
    ca_audio_caau_header_t& out,
    std::string& err) {
    if (bytes == nullptr || file_size < kCaauHeaderSize) {
        err = "CAAU file truncated: smaller than 64-byte header";
        return false;
    }
    if (std::memcmp(bytes, kCaauMagic, 4) != 0) {
        err = "Invalid CAAU magic header";
        return false;
    }
    out.format_version = ReadU32LE(bytes + 4);
    if (out.format_version != kCaauVersion) {
        err = "Unsupported CAAU formatVersion=" + std::to_string(out.format_version);
        return false;
    }
    out.sample_rate = ReadU32LE(bytes + 8);
    if (out.sample_rate < 8000 || out.sample_rate > 192000) {
        err = "Invalid CAAU sampleRate=" + std::to_string(out.sample_rate);
        return false;
    }
    out.channels = ReadU16LE(bytes + 12);
    if (out.channels != 1 && out.channels != 2) {
        err = "Unsupported CAAU channels=" + std::to_string(out.channels) + " (expected 1 or 2)";
        return false;
    }
    out.load_mode = bytes[14];
    if (out.load_mode != CA_AUDIO_LOAD_PRELOAD && out.load_mode != CA_AUDIO_LOAD_STREAM) {
        err = "Invalid CAAU loadMode=" + std::to_string(out.load_mode);
        return false;
    }
    out.encoding = bytes[15];
    if (out.encoding < CA_AUDIO_ENC_PCM_F32 || out.encoding > CA_AUDIO_ENC_FLAC) {
        err = "Invalid CAAU encoding=" + std::to_string(out.encoding);
        return false;
    }
    out.total_frames = ReadU64LE(bytes + 16);
    if (out.total_frames == 0) {
        err = "CAAU totalFrames cannot be zero";
        return false;
    }
    out.loop_start_frame = ReadU64LE(bytes + 24);
    out.loop_end_frame = ReadU64LE(bytes + 32);
    if (out.loop_start_frame >= out.total_frames) {
        err = "CAAU loopStartFrame out of range";
        return false;
    }
    if (out.loop_end_frame != 0 && (out.loop_end_frame <= out.loop_start_frame || out.loop_end_frame > out.total_frames)) {
        err = "CAAU loopEndFrame out of range";
        return false;
    }
    out.payload_offset = ReadU32LE(bytes + 40);
    out.payload_bytes = ReadU64LE(bytes + 44);
    out.source_hash64 = ReadU64LE(bytes + 52);
    if (out.payload_offset < kCaauHeaderSize ||
        out.payload_bytes == 0 ||
        out.payload_bytes > kMaxCaauPayloadBytes ||
        static_cast<uint64_t>(out.payload_offset) > file_size ||
        out.payload_bytes > file_size - out.payload_offset) {
        err = "CAAU payload range invalid or exceeds file size";
        return false;
    }
    if (out.load_mode == CA_AUDIO_LOAD_PRELOAD) {
        uint64_t sampleBytes = 0;
        if (out.encoding == CA_AUDIO_ENC_PCM_F32) {
            sampleBytes = sizeof(float);
        } else if (out.encoding == CA_AUDIO_ENC_PCM_I16) {
            sampleBytes = sizeof(int16_t);
        } else {
            err = "CAAU Preload requires PCM_F32 or PCM_I16 encoding";
            return false;
        }
        // Overflow-proof validation via exact division (channels is 1..2, sampleBytes is 2..4).
        const uint64_t bytesPerFrame = static_cast<uint64_t>(out.channels) * sampleBytes;
        if (out.payload_bytes % bytesPerFrame != 0 ||
            out.total_frames != (out.payload_bytes / bytesPerFrame)) {
            err = "CAAU Preload payload size mismatch";
            return false;
        }
    }
    return true;
}

} // namespace cascaded::audio
